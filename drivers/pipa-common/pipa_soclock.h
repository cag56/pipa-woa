/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* pipa_soclock.h -- ONE lock scheme for every pipa driver that touches shared SoC IPC state (pipa-audio, pipa-sensors).
 * The same file (byte for byte) is in both drivers; tests/soclock_test.c is the host race test.
 *
 * Why two levels:
 *   The TCSR hardware mutex (hwspinlock) tells processors apart, not drivers: every APPS user writes the same id 1
 *   (qcom_hwspinlock.c:19). Two APPS drivers that both read 0, both write 1 and both read back 1 BOTH think they own it
 *   (test "naive" below shows it). Linux therefore wraps the hwspinlock in a local spinlock (hwspinlock_core.c). We do
 *   the same with a named kernel object shared by the two drivers.
 *
 *   L -- APPS-local: named synchronization event  \KernelObjects\PipaSocIpcLock
 *        IoCreateSynchronizationEvent() opens the event if it exists and creates it (state Signaled = free) if not; the
 *        object manager does create-or-open of one name atomically (OBJ_OPENIF), so two drivers that open the same name
 *        get the SAME KEVENT. Auto-reset: KeWaitForSingleObject returns to exactly one waiter and resets it (= taken),
 *        KeSetEvent frees it. \KernelObjects exists from phase 1 of kernel init (Mm memory-condition events live there),
 *        i.e. before any PnP driver, unlike \BaseNamedObjects which is created later by the session manager.
 *        Open, wait, work, set, close -- all in one call chain of one thread (same process, PASSIVE_LEVEL), so a handle
 *        never outlives its holder; while somebody holds the lock it also holds a handle, so the object cannot vanish.
 *        A wait has a timeout: no lock = the caller does nothing (no QMP, no SMEM, no SMMU) and reports.
 *   H -- SoC-wide (SMEM only): TCSR hardware mutex 3 (0x01F43000), the one Linux SMEM uses (qcom,smem hwlocks = <&tcsr_mutex 3>).
 *        Taken only while L is held. Scheme of our W1 (pipadsp 0.2, pipadsp_run.h DspW429Take/Release):
 *        read first -- not 0 = somebody holds it, write NOTHING, retry after ~1 ms; 0 -> write 1 -> read back:
 *        1 = taken, 0 = the write has no effect (stop for good), other = a remote processor won the race (retry).
 *        Held at DISPATCH_LEVEL for the few MMIO accesses of one SMEM allocation only.
 *        Release: read; only if 1 write 0 and read back (not 1 = released); twice 1 = STUCK; not 1 before = LOST (0 not written).
 *
 * What is under L in both drivers: every QMP (AOSS MSGRAM) transaction incl. the link/channel handshake, every SMEM
 * allocation (with H inside), and the APPS SMMU SMR/S2CR write of pipa-sensors. Nothing is nested: one L at a time.
 *
 * Pure core below needs no WDK (host build: -DPSL_HOST). Kernel glue at the end. */
#pragma once

typedef unsigned int psl_u32;

#define PSL_LOCK_FREE    0u
#define PSL_LOCK_APPS    1u            /* APPS id in TCSR mutex words */
#define PSL_HW_TRIES     1000u         /* ~1 s with 1 ms gaps, like Linux SMEM (1000 ms) */
#define PSL_LOCAL_MS     15000u        /* L wait: QMP worst case = 3 handshake waits + 2 box waits of 1 s each */

/* results */
#define PSL_OK           0u
#define PSL_BUSY         1u            /* H never free in PSL_HW_TRIES tries: nothing written */
#define PSL_NOTAKE       2u            /* wrote 1, read 0: writes to the mutex do not act -> stop, never retry */
#define PSL_IO           3u
#define PSL_LOST         4u            /* release: word was not 1 -> 0 NOT written (not our lock) */
#define PSL_STUCK        5u            /* release: 0 written twice, still 1 */
#define PSL_NOLOCAL      6u            /* L not taken (timeout, no object, wrong IRQL) */
#define PSL_RETRY        0x10u         /* internal: busy / race, try again */

typedef struct {
    void   *ctx;
    psl_u32 (*rd)(void *ctx);                  /* the TCSR mutex 3 word */
    void    (*wr)(void *ctx, psl_u32 v);
    void    (*raise)(void *ctx);               /* -> DISPATCH_LEVEL (kernel), no-op on host */
    void    (*lower)(void *ctx);
    void    (*gap)(void *ctx);                 /* ~1 ms, at PASSIVE */
    void    (*bar)(void *ctx);                 /* dsb sy */
} PSL_HWIO;

typedef struct {
    psl_u32 tries;      /* attempts used */
    psl_u32 pre;        /* last value read before writing 1 */
    psl_u32 after;      /* last value read after writing 1 */
    psl_u32 rel_pre;    /* release: value read before writing 0 */
    psl_u32 rel_after;  /* release: value read after writing 0 */
    psl_u32 own;
    psl_u32 nwr;        /* writes to the mutex word */
} PSL_HWSTAT;

static psl_u32 psl_hw_take_once(const PSL_HWIO *io, PSL_HWSTAT *st)
{
    psl_u32 v = io->rd(io->ctx);
    st->pre = v;
    if (v != PSL_LOCK_FREE) return PSL_RETRY;          /* held: write nothing (W1 rule) */
    io->wr(io->ctx, PSL_LOCK_APPS);
    st->nwr++;
    v = io->rd(io->ctx);
    st->after = v;
    if (v == PSL_LOCK_APPS) { st->own = 1; io->bar(io->ctx); return PSL_OK; }
    if (v == PSL_LOCK_FREE) return PSL_NOTAKE;
    return PSL_RETRY;                                   /* a remote id: lost the race */
}

/* Take H. On PSL_OK the caller is at raised level and MUST call psl_hw_release(). On anything else the level is back. */
static psl_u32 psl_hw_take(const PSL_HWIO *io, PSL_HWSTAT *st)
{
    psl_u32 k, r;
    st->tries = 0; st->pre = st->after = st->rel_pre = st->rel_after = 0xFFFFFFFFu; st->own = 0; st->nwr = 0;
    for (k = 1; k <= PSL_HW_TRIES; k++) {
        st->tries = k;
        io->raise(io->ctx);
        r = psl_hw_take_once(io, st);
        if (r == PSL_OK) return PSL_OK;
        io->lower(io->ctx);
        if (r != PSL_RETRY) return r;
        if (k < PSL_HW_TRIES) io->gap(io->ctx);
    }
    return PSL_BUSY;
}

/* Give H back and lower the level. */
static psl_u32 psl_hw_release(const PSL_HWIO *io, PSL_HWSTAT *st)
{
    psl_u32 v, k, r = PSL_STUCK;
    io->bar(io->ctx);
    v = io->rd(io->ctx);
    st->rel_pre = v;
    if (!st->own || v != PSL_LOCK_APPS) r = PSL_LOST;
    else {
        for (k = 0; k < 2u; k++) {
            io->wr(io->ctx, PSL_LOCK_FREE);
            st->nwr++;
            v = io->rd(io->ctx);
            st->rel_after = v;
            if (v != PSL_LOCK_APPS) { st->own = 0; r = PSL_OK; break; }
        }
    }
    io->lower(io->ctx);
    return r;
}

/* ---- QMP message post (AOSS MSGRAM, APPS box) -- identical in both drivers, called only under L ----
 * Box layout (qcom_aoss.c): word 0 = length (0 = empty), then the text. Wait for empty, write text, write length, kick
 * the AOP doorbell, wait for empty again (AOP consumed it). */
#define PSL_QMP_MSG      0x40u         /* QMP_MESSAGE: 64 bytes of text */
typedef struct {
    void   *ctx;
    psl_u32 (*rd)(void *ctx, psl_u32 off);
    void    (*wr)(void *ctx, psl_u32 off, psl_u32 v);
    void    (*kick)(void *ctx);        /* IPCC send to AOP */
    void    (*stall_us)(void *ctx, psl_u32 us);
} PSL_QMPIO;

static int psl_qmp_wait(const PSL_QMPIO *io, psl_u32 off, psl_u32 val, psl_u32 ms)
{
    psl_u32 i;
    for (i = 0; i < ms * 10u; i++) {
        if (io->rd(io->ctx, off) == val) return 1;
        io->stall_us(io->ctx, 100u);
    }
    return io->rd(io->ctx, off) == val;
}

/* 1 = AOP took the message. box = byte offset of the APPS box in MSGRAM. */
static int psl_qmp_post(const PSL_QMPIO *io, psl_u32 box, const char *text)
{
    psl_u32 words[PSL_QMP_MSG / 4u], i, n = 0;
    if (!psl_qmp_wait(io, box, 0u, 1000u)) return 0;    /* never overwrite a message the AOP has not taken */
    for (i = 0; i < PSL_QMP_MSG / 4u; i++) words[i] = 0;
    while (text[n] && n < PSL_QMP_MSG - 1u) { ((char *)words)[n] = text[n]; n++; }
    for (i = 0; i < PSL_QMP_MSG / 4u; i++) io->wr(io->ctx, box + 4u + 4u * i, words[i]);
    io->wr(io->ctx, box, PSL_QMP_MSG);
    (void)io->rd(io->ctx, box);
    io->kick(io->ctx);
    return psl_qmp_wait(io, box, 0u, 1000u);
}

#ifndef PSL_HOST
/* ---- kernel glue: L ---- */
#define PSL_EVENT_NAME   L"\\KernelObjects\\PipaSocIpcLock"

typedef struct { PKEVENT ev; HANDLE h; int held; } PSL_LOCAL;

/* PASSIVE_LEVEL only. 1 = held (call psl_local_leave), 0 = not held (nothing to undo). */
static int psl_local_enter(PSL_LOCAL *l, ULONG ms)
{
    UNICODE_STRING n;
    LARGE_INTEGER t;
    NTSTATUS st;
    l->ev = NULL; l->h = NULL; l->held = 0;
    if (KeGetCurrentIrql() != PASSIVE_LEVEL) return 0;
    RtlInitUnicodeString(&n, PSL_EVENT_NAME);
    l->ev = IoCreateSynchronizationEvent(&n, &l->h);
    if (!l->ev) { l->h = NULL; return 0; }
    t.QuadPart = -(LONGLONG)ms * 10000LL;
    st = KeWaitForSingleObject(l->ev, Executive, KernelMode, FALSE, &t);
    if (st != STATUS_SUCCESS) { ZwClose(l->h); l->h = NULL; l->ev = NULL; return 0; }
    l->held = 1;
    return 1;
}

static void psl_local_leave(PSL_LOCAL *l)
{
    if (l->held) (void)KeSetEvent(l->ev, IO_NO_INCREMENT, FALSE);
    if (l->h) ZwClose(l->h);
    l->ev = NULL; l->h = NULL; l->held = 0;
}

/* H io over a mapped TCSR page */
typedef struct { volatile unsigned char *base; KIRQL old; } PSL_HWCTX;
static psl_u32 psl_k_rd(void *c) { return READ_REGISTER_ULONG((volatile ULONG *)((PSL_HWCTX *)c)->base); }
static void psl_k_wr(void *c, psl_u32 v) { WRITE_REGISTER_ULONG((volatile ULONG *)((PSL_HWCTX *)c)->base, v); __dsb(_ARM64_BARRIER_SY); }
static void psl_k_raise(void *c) { KeRaiseIrql(DISPATCH_LEVEL, &((PSL_HWCTX *)c)->old); }
static void psl_k_lower(void *c) { KeLowerIrql(((PSL_HWCTX *)c)->old); }
static void psl_k_gap(void *c) { LARGE_INTEGER iv; (void)c; iv.QuadPart = -10000LL; KeDelayExecutionThread(KernelMode, FALSE, &iv); }
static void psl_k_bar(void *c) { (void)c; __dsb(_ARM64_BARRIER_SY); }
static void psl_k_hwio(PSL_HWIO *io, PSL_HWCTX *cx, volatile void *tcsr)
{
    cx->base = (volatile unsigned char *)tcsr; cx->old = PASSIVE_LEVEL;
    io->ctx = cx; io->rd = psl_k_rd; io->wr = psl_k_wr; io->raise = psl_k_raise; io->lower = psl_k_lower;
    io->gap = psl_k_gap; io->bar = psl_k_bar;
}
#endif /* !PSL_HOST */
