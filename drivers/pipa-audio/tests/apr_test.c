/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* apr_test.c -- host test of the answer handling of the REAL elish_adsp.c (Linux: clang -fshort-wchar -Ifake). -DSRC="..." takes another version. */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#ifndef SRC
#define SRC "../src/elish_adsp.c"
#endif
#define uint64_t elish_uint64_t      /* elish_hw.h names its own */
#include SRC
#undef uint64_t
static int bad, n_ev, sleeps, act_at, mode; static unsigned long long T = 1000000; static u32 ev_tok[8];
#define CHECK(c, w) do { int k_ = !!(c); if (!k_) bad++; printf("%s %s\n", k_ ? "ok  " : "FAIL", w); } while (0)
static BOOLEAN ev(u8 s, u16 p, u32 op, u32 tok, const u32 *w, u32 l) { (void)s; (void)p; (void)op; (void)w; (void)l; ev_tok[n_ev++ & 7] = tok; return (BOOLEAN)(mode == 1); }
static void in(u32 tok, u32 st) { struct { struct apr_header h; u32 w[2]; } m; memset(&m, 0, sizeof(m)); m.h.field = APR_HDR_FIELD(2, sizeof(m.h)); m.h.token = tok; m.h.opcode = 0x110E8; m.h.from_service = 7; m.w[0] = 0xABC; m.w[1] = st; apr_deliver((const u8 *)&m, sizeof(m)); }
NTSTATUS KeDelayExecutionThread(int m, BOOLEAN a, PLARGE_INTEGER t)
{
    (void)m; (void)a; T += (unsigned long long)(-t->QuadPart) / 10;
    if (++sleeps == act_at) { if (mode == 2) in(77, 5); in(g_apr_waited_token, 0); in(78, 5); }
    return 0;
}
ULONGLONG KeQueryInterruptTime(void) { return T * 10; }
ULONG READ_REGISTER_ULONG(volatile ULONG *p) { return *p; }
void WRITE_REGISTER_ULONG(volatile ULONG *p, ULONG v) { *p = v; }
void ExAcquireFastMutex(FAST_MUTEX *m) { if (m->held) { printf("FAIL lock taken twice\n"); exit(1); } m->held = 1; }
BOOLEAN ExTryToAcquireFastMutex(FAST_MUTEX *m) { if (m->held) return FALSE; m->held = 1; return TRUE; }
void ExReleaseFastMutex(FAST_MUTEX *m) { if (!m->held) { printf("FAIL lock not held\n"); exit(1); } m->held = 0; }
void elish_log(const char *f, ...) { (void)f; }
int main(void)
{
    ELISH_APR_ANSWER a; u32 w = 1;
    g_smem = calloc(1, 65536); g_ipcc = calloc(1, 0x10000);
    g_glink.up = TRUE; g_glink.desc = 0; g_glink.ours = 0x1000; g_glink.ours_sz = 0x4000; g_glink.theirs = 0x8000; g_glink.theirs_sz = 0x4000;
    g_glink.apr_ch.open = TRUE; g_glink.apr_ch.ours = 1; g_glink.apr_ch.their_intents[0].there = TRUE; g_glink.apr_ch.their_intents[0].size = 512;
#define GO(m, at, wait) (mode = (m), act_at = (at), sleeps = 0, n_ev = 0, g_glink.apr_ch.their_intents[0].in_use = FALSE, memset(&a, 0, sizeof(a)), elish_adsp_apr(7, 0x201, 0, 0xABC, &w, 4, (wait), &a))
    elish_adsp_set_events(ev);
    CHECK(GO(0, 3, 50) && a.opcode == 0x110E8 && a.words[0] == 0xABC && a.words[1] == 0, "the awaited answer is not overwritten by a late one in the same pump");
    CHECK(n_ev == 1 && ev_tok[0] == 78, "the late one goes to the event function");
    CHECK(GO(2, 3, 50) && a.words[1] == 0 && n_ev == 2, "one before and one after it");
    CHECK(GO(1, 50, 50) && a.words[1] == 0, "an answer in the last millisecond is taken");
    CHECK(!GO(1, 60, 50), "no answer: FALSE"); n_ev = 0; in(g_apr_next_token - 1, 0); CHECK(n_ev == 1, "after the time-out the answer goes to the event function");
    elish_adsp_set_events(NULL); CHECK(GO(0, 3, 50) && a.words[1] == 0, "also without an event function");
    printf("%d failed\n", bad); return bad ? 1 : 0;
}
