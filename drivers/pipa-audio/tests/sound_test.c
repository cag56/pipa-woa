/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* sound_test.c -- host test of the REAL elish_sound.c (Linux: clang -fshort-wchar -Ifake). -DSRC="..." takes another version.
 * A small ADSP model carries out the commands in order, answers late or not at all, and really reads / writes the buffers:
 * memory freed while the ADSP still has it mapped is a failure. Threads are coroutines on a virtual clock.
 * Run without arguments: every scenario; with a number: that one; "trace N": the commands and registers of scenario N. */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <stdarg.h>
#include <ucontext.h>
#ifndef SRC
#define SRC "../src/elish_sound.c"
#endif
#define uint64_t elish_uint64_t      /* elish_hw.h names its own */
#include SRC
#undef uint64_t

static int g_bad, g_sc, g_trace, g_verbose;
static unsigned long long T;            /* virtual time, us */
static char g_logbuf[1 << 20]; static size_t g_loglen;
#define CHECK(c, ...) do { int ok_ = !!(c); if (!ok_) g_bad++; if (!g_trace) { printf("%s %d ", ok_ ? "ok  " : "FAIL", g_sc); printf(__VA_ARGS__); printf("\n"); } } while (0)
#define TR(...) do { if (g_trace) printf(__VA_ARGS__); } while (0)
static int logged(const char *s) { return strstr(g_logbuf, s) != NULL; }

/* ---- coroutines ---- */
struct co { int kind; ucontext_t c; char *stk; unsigned long long wake; int done, used; void (*fn)(void *); void *arg; int refs; };
#define NCO 40
static struct co co[NCO]; static struct co *cur = &co[0]; static unsigned long long g_tick = 1000;
void *PsThreadType_obj; POBJECT_TYPE *PsThreadType = &PsThreadType_obj;
static void adsp_run(void);
static void sched(void)
{
    struct co *b = NULL, *me = cur; int i, k = (int)(cur - co);
    for (i = 1; i <= NCO; i++) { struct co *x = &co[(k + i) % NCO]; if (x->used && !x->done && (!b || x->wake < b->wake)) b = x; }
    if (b->wake > T) T = b->wake;
    adsp_run();
    cur = b;
    if (b != me) swapcontext(&me->c, &b->c);
}
static void co_sleep(unsigned long long us) { cur->wake = T + us; sched(); }
static void entry(void) { cur->fn(cur->arg); cur->done = 1; for (;;) sched(); }
NTSTATUS PsCreateSystemThread(HANDLE *h, ULONG a, void *o, HANDLE p, void *c, void (*fn)(PVOID), PVOID arg)
{
    int i; (void)a; (void)o; (void)p; (void)c;
    for (i = 1; i < NCO && co[i].used; i++) ;
    if (i == NCO) { printf("no coroutine left\n"); exit(3); }
    memset(&co[i], 0, sizeof(co[i])); co[i].kind = 3; co[i].used = 1; co[i].fn = fn; co[i].arg = arg; co[i].wake = T; co[i].stk = malloc(1 << 17);
    getcontext(&co[i].c); co[i].c.uc_stack.ss_sp = co[i].stk; co[i].c.uc_stack.ss_size = 1 << 17; co[i].c.uc_link = NULL; makecontext(&co[i].c, entry, 0);
    *h = &co[i]; return 0;
}
NTSTATUS PsTerminateSystemThread(NTSTATUS s) { (void)s; cur->done = 1; for (;;) sched(); }
PETHREAD PsGetCurrentThread(void) { return cur; }
LONG KeSetPriorityThread(PETHREAD t, LONG p) { (void)t; (void)p; return 0; }
NTSTATUS ObReferenceObjectByHandle(HANDLE h, ULONG a, void *t, int m, PVOID *o, void *i) { (void)a; (void)t; (void)m; (void)i; ((CO *)h)->refs++; *o = h; return 0; }
void ObDereferenceObject(void *o) { ((CO *)o)->refs--; }
NTSTATUS ZwWaitForSingleObject(HANDLE h, BOOLEAN a, PLARGE_INTEGER t) { return KeWaitForSingleObject(h, 0, 0, a, t); }
NTSTATUS KeWaitForSingleObject(void *o, int r, int m, BOOLEAN a, PLARGE_INTEGER to)
{
    unsigned long long end = to ? T + (unsigned long long)(-to->QuadPart) / 10 : ~0ull; int kind = *(int *)o; (void)r; (void)m; (void)a;
    for (;;) {
        if (kind == 1) { KMUTEX *x = o; if (!x->count || x->owner == cur) { x->owner = cur; x->count++; return 0; } }
        else if (kind == 2) { KEVENT *e = o; if (e->set) { if (e->autoreset) e->set = 0; return 0; } }
        else if (((CO *)o)->done) return 0;
        if (T >= end) return STATUS_TIMEOUT;
        co_sleep(100);
    }
}
void KeInitializeMutex(KMUTEX *m, ULONG l) { (void)l; m->kind = 1; m->count = 0; m->owner = NULL; }
LONG KeReleaseMutex(KMUTEX *m, BOOLEAN w) { (void)w; if (m->owner != cur || !m->count) { CHECK(0, "mutex released by somebody else"); return 0; } m->count--; return 0; }
void KeInitializeEvent(KEVENT *e, int t, BOOLEAN s) { e->kind = 2; e->autoreset = t; e->set = s; }
LONG KeSetEvent(KEVENT *e, int i, BOOLEAN w) { (void)i; (void)w; e->set = 1; return 0; }
void KeClearEvent(KEVENT *e) { e->set = 0; }
PKEVENT IoCreateSynchronizationEvent(PUNICODE_STRING n, HANDLE *h) { static KEVENT e = { 2, 1, 1 }; (void)n; *h = &e; return &e; }
void KeInitializeSpinLock(KSPIN_LOCK *l) { *l = 0; }
void KeAcquireSpinLock(KSPIN_LOCK *l, KIRQL *o) { (void)l; *o = 0; }
void KeReleaseSpinLock(KSPIN_LOCK *l, KIRQL o) { (void)l; (void)o; }
void KeStallExecutionProcessor(ULONG us) { T += us; }
NTSTATUS KeDelayExecutionThread(int m, BOOLEAN a, PLARGE_INTEGER t) { unsigned long long us = (unsigned long long)(-t->QuadPart) / 10; (void)m; (void)a; co_sleep(us < g_tick ? g_tick : us); return 0; }
ULONGLONG KeQueryInterruptTime(void) { return T * 10; }
void KeQuerySystemTime(PLARGE_INTEGER t) { t->QuadPart = (LONGLONG)(T * 10); }
LARGE_INTEGER KeQueryPerformanceCounter(PLARGE_INTEGER f) { LARGE_INTEGER c; if (f) f->QuadPart = 10000000; c.QuadPart = (LONGLONG)(T * 10); return c; }

/* ---- log, registry ---- */
void elish_log(const char *f, ...)
{
    char b[600]; va_list ap; int n;
    va_start(ap, f); n = vsnprintf(b, sizeof(b), f, ap); va_end(ap);
    if (n > 0 && g_loglen + (size_t)n + 1 < sizeof(g_logbuf)) { memcpy(g_logbuf + g_loglen, b, (size_t)n + 1); g_loglen += (size_t)n; }
    if (g_verbose) printf("  %9.3f %s", (double)T / 1e6, b);
}
void elish_logq_bind(ULONG s, BOOLEAN on) { (void)s; (void)on; }
void elish_logq_flush(void) { }
static struct { const char *n; u32 v; } g_reg[8]; static int g_nreg;
static void reg(const char *n, u32 v) { g_reg[g_nreg].n = n; g_reg[g_nreg++].v = v; }
static int same(PUNICODE_STRING u, const char *s) { SIZE_T i = 0; for (; s[i]; i++) if (i >= u->Length / 2u || u->Buffer[i] != (WCHAR)s[i]) return 0; return i == u->Length / 2u; }
NTSTATUS ZwOpenKey(HANDLE *h, ACCESS_MASK a, OBJECT_ATTRIBUTES *o) { (void)a; if (same(o->name, "Parameters\\Volatile")) return STATUS_OBJECT_NAME_NOT_FOUND; *h = &g_reg; return 0; }
NTSTATUS ZwCreateKey(HANDLE *h, ACCESS_MASK a, OBJECT_ATTRIBUTES *o, ULONG t, PUNICODE_STRING c, ULONG opt, PULONG d) { (void)a; (void)o; (void)t; (void)c; (void)opt; *h = &g_reg; *d = REG_CREATED_NEW_KEY; return 0; }
NTSTATUS ZwQueryValueKey(HANDLE h, PUNICODE_STRING n, int c, PVOID b, ULONG l, PULONG g)
{
    KEY_VALUE_PARTIAL_INFORMATION *k = b; int i; (void)h; (void)c; (void)l;
    for (i = 0; i < g_nreg; i++) if (same(n, g_reg[i].n)) { k->Type = REG_DWORD; k->DataLength = 4; memcpy(k->Data, &g_reg[i].v, 4); *g = 16; return 0; }
    return STATUS_OBJECT_NAME_NOT_FOUND;
}
NTSTATUS ZwSetValueKey(HANDLE h, PUNICODE_STRING n, ULONG t, ULONG ty, PVOID d, ULONG l) { (void)h; (void)t; (void)ty; (void)l; if (same(n, "ColdStartUsed")) reg("ColdStartUsed", *(u32 *)d); return 0; }
NTSTATUS ZwQueryKey(HANDLE h, int c, PVOID b, ULONG l, PULONG g) { (void)h; (void)c; (void)b; (void)l; (void)g; return STATUS_UNSUCCESSFUL; }
NTSTATUS ZwDeleteKey(HANDLE h) { (void)h; return 0; }
NTSTATUS ZwClose(HANDLE h) { (void)h; return 0; }
NTSTATUS ZwOpenFile(HANDLE *h, ULONG a, OBJECT_ATTRIBUTES *o, IO_STATUS_BLOCK *i, ULONG s, ULONG f) { (void)h; (void)a; (void)o; (void)i; (void)s; (void)f; return STATUS_OBJECT_NAME_NOT_FOUND; }

/* ---- registers: plain memory per mapped block; swr2 answers its command FIFO ---- */
static struct { unsigned long long pa; SIZE_T sz; u8 *m; int maps; } io[16];
static u8 g_swreg[0x4000]; static u32 g_swrd; static int g_swhave;
PVOID MmMapIoSpace(PHYSICAL_ADDRESS pa, SIZE_T sz, int c)
{
    int i; (void)c;
    for (i = 0; i < 16 && io[i].m && io[i].pa != (unsigned long long)pa.QuadPart; i++) ;
    if (!io[i].m) {
        io[i].pa = (unsigned long long)pa.QuadPart; io[i].sz = sz; io[i].m = calloc(1, sz);
        if (pa.QuadPart == SMMU_PHYS) { u32 *r = (u32 *)io[i].m; r[8] = 32; r[9] = 16; r[0x200] = 0x80000000u | AUDIO_STREAM_SID; r[0x300] = 12; }
        if (pa.QuadPart == (LONGLONG)TXMACRO_PHYS) { ((u32 *)io[i].m)[0] = 1; ((u32 *)io[i].m)[2] = 1; }
    }
    io[i].maps++;
    return io[i].m;
}
void MmUnmapIoSpace(PVOID v, SIZE_T sz) { int i; (void)sz; for (i = 0; i < 16; i++) if (io[i].m == v) io[i].maps--; }
static int region(volatile ULONG *p, u32 *off)
{
    int i;
    for (i = 0; i < 16; i++) if (io[i].m && (u8 *)p >= io[i].m && (u8 *)p < io[i].m + io[i].sz) { *off = (u32)((u8 *)p - io[i].m); if (io[i].maps < 1) CHECK(0, "register access after unmap"); return i; }
    CHECK(0, "register access outside"); exit(3);
}
ULONG READ_REGISTER_ULONG(volatile ULONG *p)
{
    u32 o; int i = region(p, &o);
    if (io[i].pa == SWR2_PHYS) {
        if (o == SWRM_CMD_FIFO_STATUS) return g_swhave ? 1u << 16 : 0;
        if (o == SWRM_CMD_FIFO_RD_FIFO) { g_swhave = 0; return g_swrd; }
    }
    return *p;
}
void WRITE_REGISTER_ULONG(volatile ULONG *p, ULONG v)
{
    u32 o; int i = region(p, &o);
    TR("W %llx+%x=%x\n", io[i].pa, o, v);
    if (io[i].pa == SWR2_PHYS && o == SWRM_CMD_FIFO_WR_CMD) {
        u32 r = v & 0xffffu; g_swreg[r & 0x3fff] = (u8)(v >> 24);
        if (r == 0x60) g_swreg[SCP_STAT] &= 0xBF; else if (r == 0x70) g_swreg[SCP_STAT] |= 0x40;
    } else if (io[i].pa == SWR2_PHYS && o == SWRM_CMD_FIFO_RD_CMD) { g_swrd = (((v >> 16) & 0xfu) << 8) | g_swreg[v & 0x3fff]; g_swhave = 1; }
    else *p = v;
}

/* ---- DMA memory: the ADSP address is 0x80000000 + 64 KiB per buffer ---- */
static struct { u8 *m; SIZE_T sz; int live; } mem[64]; static int g_nmem;
PVOID MmAllocateContiguousMemorySpecifyCache(SIZE_T n, PHYSICAL_ADDRESS a, PHYSICAL_ADDRESS b, PHYSICAL_ADDRESS c, int t)
{ (void)a; (void)b; (void)c; (void)t; if (g_nmem == 64) exit(3); mem[g_nmem].m = aligned_alloc(4096, n); mem[g_nmem].sz = n; mem[g_nmem].live = 1; return mem[g_nmem++].m; }
PHYSICAL_ADDRESS MmGetPhysicalAddress(PVOID v) { PHYSICAL_ADDRESS p; int i; for (i = 0; mem[i].m != v; i++) ; p.QuadPart = 0x80000000LL + i * 0x10000LL; return p; }
static int live_bufs(void) { int i, n = 0; for (i = 0; i < g_nmem; i++) n += mem[i].live; return n; }

/* ---- the ADSP ---- */
static struct { int up, fatal; struct { int used, buf; } map[256]; int copp[64], rd_open, rd_run, wr_open, tx_on, rx_on; } A;
static int adsp_ncopp(void) { int i, n = 0; for (i = 0; i < 64; i++) n += A.copp[i]; return n; }
static int adsp_maps(void) { int i, n = 0; for (i = 0; i < 256; i++) n += A.map[i].used; return n; }
void MmFreeContiguousMemorySpecifyCache(PVOID v, SIZE_T n, int t)
{
    int i, k; (void)n; (void)t;
    for (i = 0; i < g_nmem; i++) if (mem[i].m == v && mem[i].live) {
        mem[i].live = 0;
        for (k = 0; k < 256; k++) if (A.up && A.map[k].used && A.map[k].buf == i) CHECK(0, "buffer freed while the ADSP has it mapped");
        return;
    }
    CHECK(0, "free of an unknown buffer");
}
typedef struct { unsigned long long at; u8 svc; u16 port; u32 op, tok, len; u8 pay[256]; } CMD;
static CMD q[512]; static int q0, q1;                     /* commands on their way */
static CMD ib[2048]; static int i0, i1;                   /* answers, handed over by a pump */
static CMD rd[64]; static int r0, r1; static unsigned long long rd_next, wr_next; static CMD wq[64]; static int w0, w1;
static unsigned long long g_freeze0, g_freeze1;           /* the ADSP does nothing in [0, 1) */
static struct { u32 op; int skip; unsigned long long us; int fired; } slow[4];   /* this command (after skip others) freezes the ADSP for us, then it is carried out */
static struct { u32 op; int left; } refuse, nosend;       /* answered with an error, not carried out / does not go out before the deadline */
static u32 g_wait_tok; static int g_have; static ELISH_APR_ANSWER g_ans;
static ELISH_APR_EVENT_FN g_ev; static int g_nointent;     /* 1 = takes no command at all; n > 1: the next n - 1 commands */
static u32 n_cmd, n_write, n_retired, n_flag; static int g_watch_ticks, g_stopped;
static void answer(const CMD *c, u32 op, const u32 *w, u32 n) { CMD *a = &ib[i1++ % 2048]; memset(a, 0, sizeof(*a)); a->svc = c->svc; a->port = c->port; a->op = op; a->tok = c->tok; a->len = 4 * n; memcpy(a->pay, w, 4 * n); }
static void basic(const CMD *c, u32 st) { u32 w[2] = { c->op, st }; answer(c, APR_BASIC_RSP, w, 2); }
static int buf_of(u32 lo) { int i = (int)((lo - 0x80000000u) >> 16); return i >= 0 && i < g_nmem ? i : -1; }
static void execute(const CMD *c)
{
    const u32 *w = (const u32 *)c->pay; u16 p0 = *(const u16 *)c->pay; u32 a[6] = { 0 }; int i;
    if (refuse.left > 0 && refuse.op == c->op) { refuse.left--; basic(c, 1); return; }
    switch (c->op) {
    case ASM_CMD_MAP: for (i = 1; i < 256 && A.map[i].used; i++) ; A.map[i].used = 1; A.map[i].buf = buf_of(w[2]); a[0] = (u32)i; answer(c, ASM_RSP_MAP, a, 1); return;
    case ASM_CMD_UNMAP: if (w[0] < 256 && A.map[w[0]].used) { A.map[w[0]].used = 0; basic(c, 0); } else basic(c, 2); return;
    case ADM_CMD_OPEN_V5: for (i = 1; i < 64 && A.copp[i]; i++) ; A.copp[i] = 1; a[1] = (u32)i; answer(c, ADM_RSP_OPEN_V5, a, 2); return;
    case ADM_CMD_CLOSE_V5: if (c->port < 64 && A.copp[c->port]) { A.copp[c->port] = 0; basic(c, 0); } else basic(c, 2); return;
    case AFE_CMD_START: { int *on = p0 == AFE_PORT_TX_CDC_DMA3 ? &A.tx_on : &A.rx_on; if (*on) { basic(c, 9); return; } *on = 1; basic(c, 0); return; }
    case AFE_CMD_STOP: { int *on = p0 == AFE_PORT_TX_CDC_DMA3 ? &A.tx_on : &A.rx_on; if (!*on) { basic(c, 9); return; } *on = 0; basic(c, 0); return; }
    case ASM_CMD_OPEN_RD_V3: if (A.rd_open) { basic(c, 9); return; } A.rd_open = 1; basic(c, 0); return;
    case ASM_CMD_OPEN_WR_V3: A.wr_open = 1; basic(c, 0); return;
    case ASM_CMD_RUN_V2: if (c->port == STREAM_PORT_CAP) { A.rd_run = A.rd_open; basic(c, A.rd_open ? 0 : 2); } else basic(c, 0); return;
    case ASM_CMD_CLOSE: if (c->port == STREAM_PORT_CAP) { basic(c, A.rd_open ? 0 : 2); A.rd_open = A.rd_run = 0; r0 = r1; } else { A.wr_open = 0; w0 = w1; basic(c, 0); } return;
    case ASM_CMD_READ_V2: if (!A.rd_open) { basic(c, 2); return; } if (r0 == r1) rd_next = T + 20000; rd[r1++ % 64] = *c; return;
    case ASM_CMD_WRITE_V2: n_write++; if (w0 == w1) wr_next = T + 10000; wq[w1++ % 64] = *c; return;
    case ASM_CMD_SESSTIME_V3: a[1] = (u32)T; answer(c, ASM_RSP_SESSTIME_V3, a, 3); return;
    default: basic(c, 0); return;
    }
}
static int mapped_live(const CMD *c, u32 n)
{
    const u32 *w = (const u32 *)c->pay; int b = buf_of(w[0]);
    if (w[2] >= 256 || !A.map[w[2]].used || A.map[w[2]].buf != b || b < 0) return 0;
    if (!mem[b].live || (w[0] & 0xffffu) + n > mem[b].sz) { CHECK(0, "the ADSP uses freed memory"); return 0; }
    return 1;
}
static void adsp_run(void)
{
    if (!A.up || A.fatal) return;
    for (;;) {
        if (T >= g_freeze0 && T < g_freeze1) return;
        if (q0 != q1 && q[q0 % 512].at <= T) {
            CMD c = q[q0 % 512]; int i, held = 0;
            for (i = 0; i < 4; i++) if (slow[i].op == c.op && !slow[i].fired && slow[i].us) {
                if (slow[i].skip > 0) { slow[i].skip--; continue; }
                slow[i].fired = 1; g_freeze0 = T; g_freeze1 = T + slow[i].us; held = 1; break;
            }
            if (held) return;
            q0++; execute(&c); continue;
        }
        if (A.rd_run && A.tx_on && r0 != r1 && rd_next <= T) {
            CMD c = rd[r0++ % 64]; const u32 *w = (const u32 *)c.pay; u32 a[6] = { 0, w[0], w[1], w[2], 3840, 0 };
            if (mapped_live(&c, 3840)) memset(mem[buf_of(w[0])].m + (w[0] & 0xffffu), 0x11, 3840);
            answer(&c, ASM_EVT_RD_DONE_V2, a, 6); rd_next = T + 20000; continue;
        }
        if (w0 != w1 && wr_next <= T) {
            CMD c = wq[w0++ % 64]; const u32 *w = (const u32 *)c.pay; u32 a[4] = { w[0], w[1], w[2], 0 };
            (void)mapped_live(&c, PERIOD_BYTES); n_retired++; answer(&c, ASM_EVT_WR_DONE_V2, a, 4); wr_next += 10000; if (wr_next < T) wr_next = T + 10000; continue;
        }
        return;
    }
}
void elish_adsp_pump(void)
{
    if (g_stopped) CHECK(0, "GLINK pumped after the ADSP was stopped and SMEM unmapped");
    adsp_run();
    while (i0 != i1) {
        CMD a = ib[i0++ % 2048];
        if (g_wait_tok && a.tok == g_wait_tok) { g_ans.opcode = a.op; g_ans.token = a.tok; g_ans.length = a.len; memset(g_ans.words, 0, sizeof(g_ans.words)); memcpy(g_ans.words, a.pay, a.len); g_have = 1; }
        else if (g_ev) g_ev(a.svc, a.port, a.op, a.tok, (const u32 *)a.pay, a.len);
    }
}
static int g_apr_busy;
BOOLEAN elish_adsp_apr_dl(u8 svc, u16 port, u32 tok, u32 op, const void *pay, u32 len, u32 ms, ELISH_APR_ANSWER *ans, u64 dl)
{
    static u32 next = 1; CMD *c; u32 w; BOOLEAN ok = FALSE;
    if (!A.up) return FALSE;
    if (ms) while (g_apr_busy) { if (dl && T >= dl) return FALSE; co_sleep(1000); }
    if (ms) g_apr_busy = 1;
    if (ms && !tok) tok = next++;
    if (nosend.left > 0 && nosend.op == op) { nosend.left--; while (T < dl) co_sleep(1000); if (ms) g_apr_busy = 0; return FALSE; }
    for (w = 0; g_nointent; w++) { if (w >= 5000 || (dl && T >= dl)) { if (ms) g_apr_busy = 0; if (g_nointent > 1) g_nointent = g_nointent == 2 ? 0 : g_nointent - 1; return FALSE; } co_sleep(1000); }
    c = &q[q1++ % 512]; memset(c, 0, sizeof(*c)); c->at = T + 300; c->svc = svc; c->port = port; c->op = op; c->tok = tok; c->len = len; memcpy(c->pay, pay ? pay : "", pay ? len : 0); n_cmd++;
    if (g_trace) { u32 h = 0; for (w = 0; w < len; w++) h = h * 31 + ((const u8 *)pay)[w]; printf("C %llu svc=%u port=%x op=%x len=%u pay=%x\n", T, svc, port, op, len, h); }
    if (!ms) return TRUE;
    g_wait_tok = tok; g_have = 0;
    for (w = 0; w < ms && !ok; w++) {
        elish_adsp_pump();
        if (g_have) { if (ans) *ans = g_ans; ok = TRUE; break; }
        if (dl && T >= dl) break;
        co_sleep(1000);
    }
    g_wait_tok = 0; g_apr_busy = 0;
    if (!ok) elish_log("adsp: apr fail svc=%u op=0x%x\n", svc, op);
    return ok;
}
BOOLEAN elish_adsp_apr(u8 s, u16 p, u32 t, u32 o, const void *pay, u32 l, u32 ms, ELISH_APR_ANSWER *a) { return elish_adsp_apr_dl(s, p, t, o, pay, l, ms, a, 0); }
BOOLEAN elish_adsp_start(void) { memset(&A, 0, sizeof(A)); A.up = 1; return TRUE; }
void elish_adsp_stop(void) { A.up = 0; g_stopped = 1; }
void elish_adsp_set_events(ELISH_APR_EVENT_FN f) { g_ev = f; }
BOOLEAN elish_adsp_dead(void) { return !A.up || A.fatal; }
static int g_slowtick;                                  /* the next look takes 1 s (a blocked write of the log file) */
void elish_adsp_watch_tick(u32 s) { (void)s; g_watch_ticks++; if (g_slowtick) { g_slowtick = 0; co_sleep(1000000); } elish_adsp_pump(); }

/* ---- amps ---- */
static int amp_on, amp_fail, amp_sick, amp_stops;
BOOLEAN elish_speaker_prepare(void) { return TRUE; }
BOOLEAN elish_speaker_start(void) { if (amp_fail) return FALSE; amp_on = 1; return TRUE; }
BOOLEAN elish_speaker_volume(u32 a, u32 s) { (void)s; TR("V %u\n", a); return TRUE; }
BOOLEAN elish_speaker_healthy(void) { return !amp_sick; }
void elish_speaker_stop(void) { amp_on = 0; amp_stops++; }
void elish_speaker_shutdown(void) { amp_on = 0; }
void elish_speaker_quiesce(void) { }
void elish_speaker_config(u32 a, u32 b) { (void)a; (void)b; }
void elish_speaker_dump(const char *t, u32 s, BOOLEAN f) { (void)t; (void)s; (void)f; }
BOOLEAN elish_amppoll_start(u32 a, u32 b) { (void)a; (void)b; return TRUE; }
void elish_amppoll_stop(void) { }

/* ---- helpers ---- */
static u8 ring[16384], cring[16384];
static void ms(u32 n) { co_sleep(1000ull * n); }
static void boot(void)
{
    g_svc_path.Length = 2; g_svc_path.Buffer = g_svc_buf;
    CHECK(elish_sound_open_async(), "open");
    ms(8000);
    CHECK(g_hw_open, "sound hardware ready");
}
/* the codec part of MicStage 4 is not repeated here: state as after "mic: M4 armed" */
static void arm_mic(void)
{
    g_mic_stage = 4; g_mic_codec_ok = TRUE; g_mic_txm_on = TRUE; g_mic_clk_mclk = g_mic_clk_npl = TRUE;
    g_mic_held_macro = g_mic_held_dcodec = TRUE; g_mic_h_macro = 5; g_mic_h_dcodec = 6; g_mic_ready = TRUE;
}
static const int me1 = 1, me2 = 2;
static BOOLEAN rec_start(void) { return elish_sound_start_capture(&me1, cring, sizeof(cring)); }
static void rec_stop(void) { elish_sound_stop_capture(&me1); elish_sound_reset_capture(&me1); }
/* one whole recording that must work: data arrive, nothing is left in the ADSP */
static void good_rec(const char *what)
{
    BOOLEAN ok; memset(cring, 0, sizeof(cring));
    ok = rec_start(); ms(400);
    CHECK(ok && cring[100] == 0x11 && g_cap_st.ok >= 15, "%s: the recording gets data (start %d, %u blocks)", what, ok, g_cap_st.ok);
    rec_stop(); ms(50);
    CHECK(!A.rd_open && !A.tx_on && adsp_ncopp() == 1 && adsp_maps() == 1 && live_bufs() == 1, "%s: nothing left behind (session %d, port %d, copp %d, maps %d, buffers %d)",
          what, A.rd_open, A.tx_on, adsp_ncopp(), adsp_maps(), live_bufs());
}
static void slow_cmd(u32 op, int skip, unsigned long long us) { int i; for (i = 0; slow[i].us; i++) ; slow[i].op = op; slow[i].skip = skip; slow[i].us = us; }

/* ---- scenarios ---- */
static void s_play(void)
{
    LONG64 p; u32 w;
    boot(); CHECK(elish_sound_start_playback(ring, sizeof(ring)), "play"); elish_sound_set_volume(-20 * 65536, FALSE); ms(3000); p = g_play_pos; w = n_retired;
    CHECK(p >= 192 * 2950 && p <= 192 * 3080 && w >= 295, "3 s of sound: position %lld bytes, %u periods played", p, w);
    CHECK(!logged("answers no write"), "no false stall");
    elish_sound_stop_playback(); ms(200);
    CHECK(elish_sound_start_playback(ring, sizeof(ring)), "play again"); ms(500); CHECK(g_play_pos >= 192 * 450, "second stream runs"); elish_sound_stop_playback();
    elish_sound_close();
}
static void s_rec(void) { int i; boot(); arm_mic(); for (i = 0; i < 5; i++) good_rec("normal"); CHECK(g_m4_fails == 0, "no failure counted"); elish_sound_start_playback(ring, sizeof(ring)); good_rec("with music"); elish_sound_stop_playback(); elish_sound_close(); CHECK(live_bufs() == 0, "all buffers freed"); }
static void s_slowclose(u32 op, unsigned long long us, const char *n)
{
    boot(); arm_mic(); good_rec("before"); rec_start(); ms(300); slow_cmd(op, 0, us); rec_stop(); ms(6000); good_rec(n); good_rec(n); elish_sound_close(); CHECK(live_bufs() == 0, "all buffers freed");
}
static void s_slowopen(u32 op, unsigned long long us, const char *n)
{
    BOOLEAN r; boot(); arm_mic(); good_rec("before"); slow_cmd(op, 0, us); r = rec_start(); CHECK(!r, "%s: this start fails", n); if (r) rec_stop(); ms(6000); r = rec_start(); if (r) { ms(100); rec_stop(); } ms(6000); good_rec(n); good_rec(n);
    elish_sound_close(); CHECK(live_bufs() == 0, "all buffers freed");
}
static void s_impatient(void)       /* a program that asks again and again while the ADSP sleeps for 20 s */
{
    int i; u32 c; boot(); arm_mic(); rec_start(); ms(300); g_freeze0 = T; g_freeze1 = T + 20000000; rec_stop(); c = n_cmd;
    for (i = 0; T + 2000000 < g_freeze1; i++) { CHECK(!rec_start(), "no recording while the ADSP is silent"); ms(300); }
    CHECK(i > 20, "%d starts were asked for", i);
    CHECK(n_cmd - c <= 6, "at most one command per 5 s to the silent ADSP (%u)", n_cmd - c);
    ms(8000); good_rec("after the pause"); elish_sound_close();
}
static void s_unmaprefused(void)
{
    u32 c; int i; boot(); arm_mic(); rec_start(); ms(300); refuse.op = ASM_CMD_UNMAP; refuse.left = 1000; rec_stop();
    CHECK(live_bufs() == 2, "refused unmap: the buffer is kept"); c = n_cmd;
    for (i = 0; i < 20; i++) { CHECK(!rec_start(), "no recording on a buffer the ADSP did not give back"); ms(400); }
    CHECK(n_cmd == c, "a refused unmap is not repeated (%u)", n_cmd - c);
    CHECK(live_bufs() == 2, "still kept"); elish_sound_close(); CHECK(live_bufs() == 0, "freed after the ADSP stopped");
}
static void s_closeowed(void) { boot(); arm_mic(); rec_start(); ms(300); g_freeze0 = T; g_freeze1 = T + 600000000ull; rec_stop(); CHECK(live_bufs() == 2, "buffer kept"); elish_sound_close(); CHECK(live_bufs() == 0, "freed after the ADSP stopped"); }
static void s_adspdies(void)
{
    u32 c; int i; boot(); arm_mic(); rec_start(); ms(300); A.fatal = 1; rec_stop(); c = n_cmd;
    for (i = 0; i < 5; i++) { CHECK(!rec_start(), "no recording with a dead ADSP"); ms(6000); }
    CHECK(n_cmd == c && live_bufs() == 2, "nothing is sent to a dead ADSP, the buffer is kept (%u, %d)", n_cmd - c, live_bufs()); elish_sound_close();
}
static void stop_quick(const char *n) { unsigned long long t = T; elish_sound_stop_playback(); CHECK(T - t < 1500000, "%s: the stop takes %llu ms", n, (T - t) / 1000); }
static void s_playsilent(void)
{
    LONG64 p; u32 c; boot(); elish_sound_start_playback(ring, sizeof(ring)); ms(1000); g_freeze0 = T; g_freeze1 = ~0ull; p = g_play_pos; ms(2500); c = n_cmd; ms(7500);
    CHECK(g_play_pos - p > 192 * 7000 && g_play_pos - p < 192 * 10100, "silent ADSP: 10 s later the position is %lld ms on", (g_play_pos - p) / 192);
    CHECK(n_cmd - c == 0, "no command to a silent ADSP (%u)", n_cmd - c); stop_quick("silent ADSP");
}
static void s_playback_returns(void)
{
    LONG64 p; u32 w; boot(); elish_sound_start_playback(ring, sizeof(ring)); ms(1000); g_freeze0 = T; g_freeze1 = T + 5000000; ms(5000); ms(500); p = g_play_pos; w = n_retired; ms(3000);
    CHECK(n_retired - w >= 295, "the sound comes back after 5 s (%u periods in 3 s)", n_retired - w);
    CHECK(g_play_pos - p >= 192 * 2950 && g_play_pos - p <= 192 * 3080, "and the position runs at the normal speed (%lld ms in 3 s)", (g_play_pos - p) / 192); stop_quick("came back");
}
static void s_ampfail(void)
{
    LONG64 p; u32 w; boot(); amp_fail = 1; w = n_write; CHECK(elish_sound_start_playback(ring, sizeof(ring)), "play"); ms(100); p = g_play_pos; ms(5000);
    CHECK(g_play_pos - p >= 192 * 4900 && g_play_pos - p <= 192 * 5100, "amps did not start: the position runs (%lld ms in 5 s)", (g_play_pos - p) / 192);
    CHECK(n_write == w, "and nothing is queued"); stop_quick("amps off"); amp_fail = 0; w = n_retired; elish_sound_start_playback(ring, sizeof(ring)); ms(1000); CHECK(n_retired - w > 90, "the next stream has sound"); stop_quick("after"); elish_sound_close();
}
static void s_ampsick(void)
{
    LONG64 p; boot(); elish_sound_start_playback(ring, sizeof(ring)); ms(1500); amp_sick = 1; ms(2000); CHECK(amp_stops == 1 && !amp_on, "no amp has a clock: amps switched off once"); p = g_play_pos; ms(3000);
    CHECK(g_play_pos - p >= 192 * 2900 && g_play_pos - p <= 192 * 3100, "and the position runs (%lld ms in 3 s)", (g_play_pos - p) / 192); stop_quick("amps lost their clock"); elish_sound_close();
}
static void s_nointent(void) { LONG64 p; boot(); elish_sound_start_playback(ring, sizeof(ring)); ms(1000); g_nointent = 1; p = g_play_pos; ms(6000); CHECK(g_play_pos - p > 192 * 2500 && g_play_pos - p < 192 * 6200, "ADSP takes no command: position %lld ms in 6 s", (g_play_pos - p) / 192); stop_quick("takes no command"); }
static void s_lostsend(void)      /* three commands in a row do not go out within 200 ms, then all is well */
{
    u32 w; LONG64 p; boot(); elish_sound_start_playback(ring, sizeof(ring)); ms(1000); g_nointent = 4; ms(3000); w = n_retired; p = g_play_pos; ms(2000);
    CHECK(n_retired - w >= 195 && w1 - w0 >= (int)PERIODS - 1, "after refused sends every slot is in use again (%u periods, %d queued)", n_retired - w, w1 - w0);
    CHECK(g_play_pos - p <= 192 * 2080, "the position does not run ahead (%lld ms in 2 s)", (g_play_pos - p) / 192); stop_quick("lost send"); elish_sound_close();
}
static void s_sleep(void)         /* the tablet sleeps for an hour in the middle of a stream */
{
    u32 w; boot(); elish_sound_start_playback(ring, sizeof(ring)); ms(1000); { int i; T += 3600000000ull; for (i = 0; i < NCO; i++) if (co[i].used && !co[i].done) co[i].wake += 3600000000ull; g_freeze0 = T; g_freeze1 = T + 100000; } ms(1000); w = n_retired; ms(2000);
    CHECK(!logged("answers no write"), "an hour of sleep is no silent ADSP"); CHECK(n_retired - w >= 195, "the sound goes on"); elish_sound_stop_playback(); elish_sound_close();
}
static void s_watch(void)
{
    int n; boot(); n = g_watch_ticks; ms(2000); n = g_watch_ticks - n; CHECK(n >= 80 && n <= 101, "watch thread: %d looks in 2 s", n);
    g_slowtick = 1; ms(100); CHECK(!g_slowtick, "a slow look has begun");
    elish_sound_close(); n = g_watch_ticks; ms(3000); CHECK(g_watch_ticks == n, "watch thread: no look after the close (%d)", g_watch_ticks - n);
}
static void s_watchidle(void)
{
    int n; reg("WatchIdleMs", 500); boot(); n = g_watch_ticks; ms(5000); n = g_watch_ticks - n; CHECK(n >= 9 && n <= 11, "WatchIdleMs 500: %d looks in 5 s", n);
    elish_sound_start_playback(ring, sizeof(ring)); ms(600); n = g_watch_ticks; ms(2000); n = g_watch_ticks - n; CHECK(n >= 80, "with a stream as before: %d looks in 2 s", n); elish_sound_stop_playback(); elish_sound_close();
}
static void s_pbstat0(void) { LONG64 p; reg("PbStat", 0); boot(); elish_sound_start_playback(ring, sizeof(ring)); ms(3000); p = g_play_pos; CHECK(p >= 192 * 2950 && p <= 192 * 3080 && !logged("answers no write"), "PbStat 0: 3 s of sound, position %lld", p); stop_quick("PbStat 0"); elish_sound_close(); }
static void s_tick(void) { g_tick = 15625; s_play(); }
static void s_ticksilent(void) { g_tick = 15625; s_playsilent(); }
static void s_slowmapfar(void)     /* the late answers of one map must not count for the next one */
{
    boot(); arm_mic(); rec_start(); ms(300); slow_cmd(ASM_CMD_UNMAP, 0, 1200000); rec_stop(); ms(6000); CHECK(rec_start(), "second recording"); ms(200);
    refuse.op = ASM_CMD_UNMAP; refuse.left = 1; rec_stop(); CHECK(!rec_start(), "the old confirmation does not free the new buffer"); CHECK(live_bufs() == 2, "it is kept"); elish_sound_close();
}
static void s_closenotsent(void)   /* the CLOSE never went out: the session is still open in the ADSP */
{
    boot(); arm_mic(); rec_start(); ms(300); nosend.op = ASM_CMD_CLOSE; nosend.left = 1; rec_stop(); CHECK(A.rd_open, "the session is still open"); ms(100);
    good_rec("CLOSE not sent"); good_rec("CLOSE not sent"); elish_sound_close(); CHECK(live_bufs() == 0, "all buffers freed");
}
static void s_laterefusal(void)    /* a late refusal is no confirmation; the repeat is confirmed */
{
    boot(); arm_mic(); rec_start(); ms(300); refuse.op = ASM_CMD_UNMAP; refuse.left = 1; slow_cmd(ASM_CMD_UNMAP, 0, 1200000); rec_stop(); ms(6000);
    good_rec("UNMAP refused late"); elish_sound_close(); CHECK(live_bufs() == 0, "all buffers freed");
}
static void s_refusedtwice(void)
{
    u32 c; boot(); arm_mic(); rec_start(); ms(300); refuse.op = ASM_CMD_UNMAP; refuse.left = 2; slow_cmd(ASM_CMD_UNMAP, 0, 1200000); rec_stop(); ms(6000);
    CHECK(!rec_start() && live_bufs() == 2, "the repeat is refused: no recording, the buffer is kept"); c = n_cmd; ms(6000); CHECK(!rec_start() && n_cmd == c, "and nothing more is sent"); elish_sound_close();
}
static void s_firstwrite(void)
{
    u32 w; int i, full = 0; boot(); nosend.op = ASM_CMD_WRITE_V2; nosend.left = 1; elish_sound_start_playback(ring, sizeof(ring)); ms(2000); w = n_retired; ms(1000);
    w = n_retired - w; for (i = 0; i < 50; i++) { if (w1 - w0 > full) full = w1 - w0; ms(1); }
    CHECK(w >= 98 && full == (int)PERIODS, "first write not sent: every slot is in use (%u periods, %d of %d queued)", w, full, (int)PERIODS); elish_sound_stop_playback(); elish_sound_close();
}
static void s1(void) { s_play(); }
static void s2(void) { s_rec(); }
static void s3(void) { s_slowclose(ASM_CMD_CLOSE, 1500000, "CLOSE answered after 1.5 s"); }
static void s4(void) { s_slowclose(ADM_CMD_CLOSE_V5, 1500000, "ADM CLOSE answered after 1.5 s"); }
static void s5(void) { s_slowclose(AFE_CMD_STOP, 1500000, "AFE STOP answered after 1.5 s"); }
static void s6(void) { s_slowclose(ASM_CMD_UNMAP, 1500000, "UNMAP answered after 1.5 s"); }
static void s7(void) { s_slowopen(AFE_CMD_START, 3500000, "AFE START carried out after 3.5 s"); }
static void s8(void) { s_slowopen(ASM_CMD_OPEN_RD_V3, 3500000, "OPEN_RD carried out after 3.5 s"); }
static void s9(void) { s_slowopen(ASM_CMD_MAP, 3500000, "MAP carried out after 3.5 s"); }
static void s10(void) { s_slowopen(ADM_CMD_OPEN_V5, 3500000, "ADM OPEN carried out after 3.5 s"); }
static void (*const sc[])(void) = { s1, s2, s3, s4, s5, s6, s7, s8, s9, s10, s_impatient, s_unmaprefused, s_closeowed, s_adspdies, s_playsilent, s_playback_returns, s_ampfail, s_ampsick,
                                    s_nointent, s_lostsend, s_sleep, s_watch, s_watchidle, s_pbstat0, s_tick, s_ticksilent, s_slowmapfar, s_closenotsent, s_laterefusal, s_refusedtwice, s_firstwrite };
int main(int ac, char **av)
{
    int n = (int)(sizeof(sc) / sizeof(sc[0])), i, bad = 0;
    setvbuf(stdout, NULL, _IOLBF, 0);
    if (ac > 1) {
        if (!strcmp(av[1], "trace")) { g_trace = 1; av++; }
        if (ac > 2 && av[ac - 1 - g_trace] && !strcmp(av[ac - 1 - g_trace], "-v")) g_verbose = 1;
        g_sc = atoi(av[1]); if (g_sc < 1 || g_sc > n) return 2;
        co[0].kind = 3; co[0].used = 1; T = 1000000; (void)n_flag; (void)me2; sc[g_sc - 1](); return g_bad ? 1 : 0;
    }
    for (i = 1; i <= n; i++) {       /* a process each: the driver has statics */
        char cmd[600]; int r; snprintf(cmd, sizeof(cmd), "timeout 60 '%s' %d", av[0], i); fflush(stdout); r = system(cmd);
        if (r) { bad++; printf("SCENARIO %d RED%s\n", i, r > 256 || r < 256 ? " (crash or time-out)" : ""); }
    }
    printf("%d scenarios, %d red\n", n, bad); return bad ? 1 : 0;
}
