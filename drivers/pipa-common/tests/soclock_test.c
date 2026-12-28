/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* soclock_test.c -- host race test of drivers/pipa-common/pipa_soclock.h (x64, cl /O2 soclock_test.c).
 * L is modelled with the user-mode twin of the kernel object: a NAMED auto-reset event, initially signaled, opened
 * separately by each "driver" thread (CreateEventW = create-or-open, like IoCreateSynchronizationEvent).
 * H (TCSR mutex 3) is modelled as hardware does it: writing an id to a free word takes it, writing an id to a held word
 * is ignored, writing 0 frees it. A third thread plays a remote processor (ADSP/SLPI, id 3) that uses H only.
 * linux/windows.h gives the same calls on pthreads. Exit code = number of failures. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#define PSL_HOST 1
#include "../pipa_soclock.h"

static int g_fail;
#define CHECK(c, what) do { if (!(c)) { g_fail++; printf("FAIL %s (line %d)\n", what, __LINE__); } else printf("ok   %s\n", what); } while (0)

/* ---- H model ---- */
static volatile LONG g_tcsr;
static int g_deaf;                    /* 1 = writes do nothing (NOTAKE case) */
static psl_u32 m_rd(void *c) { (void)c; return (psl_u32)InterlockedCompareExchange(&g_tcsr, 0, 0); }
static void m_wr(void *c, psl_u32 v)
{
    (void)c;
    if (g_deaf) return;
    if (v == 0) InterlockedExchange(&g_tcsr, 0);
    else InterlockedCompareExchange(&g_tcsr, (LONG)v, 0);
}
static void m_nop(void *c) { (void)c; }
static void m_gap(void *c) { (void)c; SwitchToThread(); }
static const PSL_HWIO g_io = { NULL, m_rd, m_wr, m_nop, m_nop, m_gap, m_nop };

/* ---- L model ---- */
#define LNAME L"Local\\PipaSocIpcLockTest"
static HANDLE l_enter(DWORD ms)
{
    HANDLE h = CreateEventW(NULL, FALSE, TRUE, LNAME);
    if (!h) return NULL;
    if (WaitForSingleObject(h, ms) != WAIT_OBJECT_0) { CloseHandle(h); return NULL; }
    return h;
}
static void l_leave(HANDLE h) { SetEvent(h); CloseHandle(h); }

/* ---- shared "SMEM" / "QMP" state that must never be touched by two at once ---- */
static volatile LONG g_inside, g_overlap, g_apps_inside, g_cs_count[3];

static void crit(int who)
{
    volatile int k;
    if (InterlockedIncrement(&g_inside) != 1) InterlockedIncrement(&g_overlap);
    for (k = 0; k < 200; k++) { }
    if (who != 2 && (k & 7) == 0) SwitchToThread();
    InterlockedIncrement(&g_cs_count[who]);
    InterlockedDecrement(&g_inside);
}

#define ITER 20000
static volatile LONG g_stop_remote;
static volatile LONG g_errs;
/* The gap between two tries is ~1 ms in the driver and only a thread switch here, so all tries can pass while the scheduler has paused the
 * thread that holds the lock. BUSY is then the right answer: nothing was written, the caller does nothing. It is counted and must stay rare.
 * NOTAKE has a known false case, found by this test: the remote takes AND frees the word between our write (ignored) and our read-back, so we read 0
 * and say "writes do not act". The caller then does nothing, which is safe, but it does not try again. Counted, printed, and must stay rare too. */
static volatile LONG g_busy, g_notake;

static DWORD WINAPI apps_driver(LPVOID p)
{
    int who = (int)(INT_PTR)p, i;
    for (i = 0; i < ITER; i++) {
        PSL_HWSTAT st;
        HANDLE h = l_enter(10000);
        if (!h) { InterlockedIncrement(&g_errs); continue; }
        {
            psl_u32 q = psl_hw_take(&g_io, &st);
            if (q != PSL_OK) { InterlockedIncrement(q == PSL_BUSY ? &g_busy : q == PSL_NOTAKE ? &g_notake : &g_errs); l_leave(h); continue; }
        }
        crit(who);
        if (psl_hw_release(&g_io, &st) != PSL_OK) InterlockedIncrement(&g_errs);
        l_leave(h);
    }
    return 0;
}

/* remote processor: Linux-style hwspinlock, its own id 3, spins */
static DWORD WINAPI remote_proc(LPVOID p)
{
    (void)p;
    while (!g_stop_remote) {
        if (InterlockedCompareExchange(&g_tcsr, 3, 0) == 0) {
            crit(2);
            InterlockedExchange(&g_tcsr, 0);
        }
        SwitchToThread();
    }
    return 0;
}

/* ---- QMP model: AOP drains the box some time after a kick; a write to a non-empty box is an overwrite ---- */
static volatile LONG g_box_len, g_box_overwrite, g_box_kicks, g_box_taken, g_stop_aop;
static psl_u32 q_rd(void *c, psl_u32 off) { (void)c; return off == 0 ? (psl_u32)InterlockedCompareExchange(&g_box_len, 0, 0) : 0; }
static void q_wr(void *c, psl_u32 off, psl_u32 v)
{
    (void)c;
    if (InterlockedCompareExchange(&g_box_len, 0, 0) != 0) InterlockedIncrement(&g_box_overwrite);   /* text or length into a full box */
    if (off == 0) InterlockedExchange(&g_box_len, (LONG)v);
}
static void q_kick(void *c) { (void)c; InterlockedIncrement(&g_box_kicks); }
static void q_stall(void *c, psl_u32 us) { (void)c; (void)us; Sleep(0); }
static const PSL_QMPIO g_qio = { NULL, q_rd, q_wr, q_kick, q_stall };
static DWORD WINAPI aop(LPVOID p)
{
    (void)p;
    while (!g_stop_aop) {
        if (InterlockedCompareExchange(&g_box_len, 0, 0) != 0) { Sleep(0); InterlockedExchange(&g_box_len, 0); InterlockedIncrement(&g_box_taken); }
        SwitchToThread();
    }
    return 0;
}
#define QITER 3000
static volatile LONG g_qfail;
static DWORD WINAPI qmp_driver(LPVOID p)
{
    int i, locked = (int)(INT_PTR)p;
    for (i = 0; i < QITER; i++) {
        HANDLE h = locked ? l_enter(10000) : NULL;
        if (locked && !h) { InterlockedIncrement(&g_qfail); continue; }
        if (!psl_qmp_post(&g_qio, 0, "{class: image, res: load_state, name: x, val: on}")) InterlockedIncrement(&g_qfail);
        if (h) l_leave(h);
    }
    return 0;
}

static void run_pair(LPTHREAD_START_ROUTINE f, LPVOID a, LPVOID b, HANDLE extra)
{
    HANDLE t[2];
    t[0] = CreateThread(NULL, 0, f, a, 0, NULL);
    t[1] = CreateThread(NULL, 0, f, b, 0, NULL);
    WaitForMultipleObjects(2, t, TRUE, INFINITE);
    CloseHandle(t[0]); CloseHandle(t[1]);
    (void)extra;
}

int main(void)
{
    PSL_HWSTAT a, b;
    psl_u32 r;

    /* 1. why L is needed: two APPS takers interleaved on H alone both read back 1 */
    g_tcsr = 0;
    {
        psl_u32 ra = m_rd(0), rb = m_rd(0);         /* both see free */
        m_wr(0, 1); m_wr(0, 1);                     /* both write the APPS id */
        CHECK(ra == 0 && rb == 0 && m_rd(0) == 1 && m_rd(0) == 1, "naive: H alone gives TWO APPS owners (same id 1) -> L required");
        g_tcsr = 0;
    }

    /* 2. H single-thread paths */
    g_tcsr = 0; r = psl_hw_take(&g_io, &a);
    CHECK(r == PSL_OK && a.own && a.tries == 1 && g_tcsr == 1, "take free word: 1 try, own");
    r = psl_hw_release(&g_io, &a);
    CHECK(r == PSL_OK && g_tcsr == 0 && a.rel_pre == 1 && a.rel_after == 0, "release: 1 -> 0 with readback");

    g_tcsr = 3; r = psl_hw_take(&g_io, &a);
    CHECK(r == PSL_BUSY && a.nwr == 0 && a.tries == PSL_HW_TRIES && g_tcsr == 3, "remote holds: BUSY after all tries, NOTHING written");

    g_tcsr = 1; r = psl_hw_take(&g_io, &a);
    CHECK(r == PSL_BUSY && a.nwr == 0 && g_tcsr == 1, "stale APPS 1 in the word: BUSY, nothing written (not mistaken for ours)");

    g_tcsr = 0; g_deaf = 1; r = psl_hw_take(&g_io, &a); g_deaf = 0;
    CHECK(r == PSL_NOTAKE && a.tries == 1 && a.nwr == 1, "write ignored (read 0 after 1): NOTAKE at once, no retry");

    g_tcsr = 0; r = psl_hw_take(&g_io, &a); g_tcsr = 3;     /* somebody overwrote while we held it (impossible on HW, model only) */
    r = psl_hw_release(&g_io, &a);
    CHECK(r == PSL_LOST && g_tcsr == 3 && a.nwr == 1, "release when the word is not 1: LOST, 0 NOT written");

    g_tcsr = 0; r = psl_hw_take(&g_io, &a); g_deaf = 1;
    r = psl_hw_release(&g_io, &a); g_deaf = 0;
    CHECK(r == PSL_STUCK && a.nwr == 3, "0 does not act: STUCK after two writes");
    g_tcsr = 0;

    /* 3. L: second enter while held times out; after leave it is free again; a fresh name starts free */
    {
        HANDLE h1 = l_enter(100), h2;
        CHECK(h1 != NULL, "L: first enter on a new name succeeds (created signaled)");
        h2 = l_enter(200);
        CHECK(h2 == NULL, "L: second enter while held times out -> caller does nothing");
        l_leave(h1);
        h2 = l_enter(100);
        CHECK(h2 != NULL, "L: free again after leave");
        if (h2) l_leave(h2);
    }

    /* 4. race: two APPS drivers (L + H) and a remote processor (H only) */
    {
        HANDLE rem = CreateThread(NULL, 0, remote_proc, NULL, 0, NULL);
        g_inside = g_overlap = 0; g_errs = 0;
        run_pair(apps_driver, (LPVOID)0, (LPVOID)1, rem);
        g_stop_remote = 1; WaitForSingleObject(rem, INFINITE); CloseHandle(rem);
        printf("     cs: driverA=%ld driverB=%ld remote=%ld\n", g_cs_count[0], g_cs_count[1], g_cs_count[2]);
        CHECK(g_overlap == 0, "race: no two holders ever inside SMEM at once (2 APPS drivers + remote)");
        printf("     busy=%ld notake=%ld other=%ld\n", g_busy, g_notake, g_errs);
        CHECK(g_errs == 0, "race: no lost or stuck lock");
        CHECK(g_cs_count[0] + g_cs_count[1] + g_busy + g_notake == 2 * ITER && g_busy + g_notake < ITER / 100,
              "race: every attempt got L and H and released OK, or did nothing (BUSY, NOTAKE: rare)");
        CHECK(g_cs_count[2] > 0, "race: the remote processor got H too (no starvation)");
        CHECK(g_tcsr == 0, "race: word free at the end");
    }

    /* 5. QMP: two drivers post under L while the AOP drains: no overwrite, every message taken */
    {
        HANDLE ap = CreateThread(NULL, 0, aop, NULL, 0, NULL);
        g_box_overwrite = g_box_kicks = g_box_taken = 0; g_qfail = 0;
        run_pair(qmp_driver, (LPVOID)1, (LPVOID)1, ap);
        for (int i = 0; i < 1000 && g_box_taken != g_box_kicks; i++) Sleep(1);
        g_stop_aop = 1; WaitForSingleObject(ap, INFINITE); CloseHandle(ap);
        printf("     qmp: kicks=%ld taken=%ld overwrite=%ld fail=%ld\n", g_box_kicks, g_box_taken, g_box_overwrite, g_qfail);
        CHECK(g_box_overwrite == 0 && g_box_taken == g_box_kicks && g_box_kicks <= 2 * QITER && g_box_kicks + g_qfail >= 2 * QITER && g_qfail < QITER / 100,
              "qmp under L: 2 drivers x 3000 messages, no overwrite, every posted one taken, time-outs rare");
    }
    /* 6. AOP silent: post refuses to write into a full box */
    {
        g_box_len = 0x40; g_box_overwrite = 0;
        CHECK(!psl_qmp_post(&g_qio, 0, "x") && g_box_overwrite == 0, "qmp: full box never drained -> no write, FALSE");
        g_box_len = 0;
    }

    printf(g_fail ? "SOCLOCK TESTS: %d FAILED\n" : "SOCLOCK TESTS: ALL PASS\n", g_fail);
    return g_fail;
}
