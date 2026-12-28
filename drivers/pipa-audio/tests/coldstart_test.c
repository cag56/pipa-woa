/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* coldstart_test.c -- host test of pipa_coldstart.h (cl /W4 coldstart_test.c). With ColdStartRetries absent
 * or 1 exactly one PAS_AUTH_AND_RESET and no PAS_SHUTDOWN (close_hw) + re-init in one boot. Exit code = failures. */
#include <stdio.h>
#include "../src/pipa_coldstart.h"

static int g_fail;
#define CHECK(c, what) do { if (!(c)) { g_fail++; printf("FAIL %s (line %d)\n", what, __LINE__); } else printf("ok   %s\n", what); } while (0)

/* model: adsp_start = one AUTH_AND_RESET (fails if start_ok==0); close_hw = PAS_SHUTDOWN when the DSP is started.
 * 1.0.6.3: boot = the volatile registry marker (survives a driver reload, cleared by reboot); dsp_ready = the ADSP's
 * SMP2P READY/HANDOVER bits, which survive our PAS_SHUTDOWN -> elish_adsp_start then does the stale PAS_SHUTDOWN (:877). */
static unsigned n_auth, n_shut, n_shut_between, n_stale_shut, started, start_ok, stage_res, stopreq;
static unsigned boot, boot_bad, mark_fail, n_mark, dsp_ready;
static long used;
static int  m_stop(void *c) { (void)c; return (int)stopreq; }
static void m_close(void *c) { (void)c; if (started) { n_shut++; if (n_auth) n_shut_between++; started = 0; } }
static void m_sleep(void *c, unsigned ms) { (void)c; (void)ms; }
static int  m_start(void *c)
{
    (void)c;
    if (dsp_ready) { n_stale_shut++; }              /* elish_adsp.c:875-877 */
    n_auth++; started = 1; dsp_ready = 1;          /* AUTH attempted: the ADSP may raise READY before failing */
    return start_ok ? 1 : 0;
}
static unsigned m_stage(void *c) { (void)c; return stage_res; }
static void m_log(void *c, unsigned k, unsigned n, unsigned ms) { (void)c; (void)k; (void)n; (void)ms; }
static unsigned m_bget(void *c) { (void)c; return boot_bad ? PCS_BOOT_BAD : boot; }
static int  m_bmark(void *c, unsigned n) { (void)c; if (mark_fail) return 0; boot = n; n_mark++; return 1; }
static const PCS_IO io = { 0, m_stop, m_close, m_sleep, m_start, m_stage, m_log, m_bget, m_bmark };

/* one driver load: fresh statics (used = 0, g_dsp_started = 0); the boot marker and the ADSP state are kept */
static unsigned load(unsigned attempts, unsigned ok, unsigned st)
{
    unsigned r;
    n_auth = n_shut = n_shut_between = n_stale_shut = n_mark = 0; started = 0;
    start_ok = ok; stage_res = st; stopreq = 0; used = 0;
    r = pcs_run(&io, &used, attempts);
    if (r != PCS_READY && r != PCS_ADSPONLY && r != PCS_STOP && r != PCS_USED && r != PCS_BOOTUSED && r != PCS_NOMARK)
        m_close(NULL);                              /* elish_sound_open: failure -> one close_hw */
    return r;
}
static void reboot(void) { boot = 0; boot_bad = 0; mark_fail = 0; dsp_ready = 0; }

static unsigned run(unsigned attempts, unsigned ok, unsigned st)
{
    n_auth = n_shut = n_shut_between = n_stale_shut = started = 0; start_ok = ok; stage_res = st; stopreq = 0; used = 0;
    reboot();
    return pcs_run(&io, &used, attempts);
}

int main(void)
{
    unsigned r;
    CHECK(pcs_attempts(0, 0, 0) == 1u, "ColdStartRetries absent -> 1");
    CHECK(pcs_attempts(1, 1, 1) == 1u && pcs_attempts(1, 1, 2) == 2u && pcs_attempts(1, 1, 3) == 3u, "1..3 taken as is");
    CHECK(pcs_attempts(1, 1, 0) == 1u && pcs_attempts(1, 1, 4) == 1u && pcs_attempts(1, 1, 0xFFFFFFFFu) == 1u, "out of range -> 1");
    CHECK(pcs_attempts(1, 0, 3) == 1u, "not a DWORD -> 1");

    r = run(1, 0, PCS_READY);
    CHECK(r == PCS_FAIL && n_auth == 1 && n_shut == 0, "retries=1, AUTH fails: one AUTH_AND_RESET, no PAS_SHUTDOWN, stop");
    r = run(1, 1, PCS_RETRY);
    CHECK(r == PCS_FAIL && n_auth == 1 && n_shut == 0, "retries=1, AFE/stream fails: one AUTH_AND_RESET, no PAS_SHUTDOWN, stop");
    r = run(1, 1, PCS_READY);
    CHECK(r == PCS_READY && n_auth == 1 && n_shut == 0, "retries=1, success: one AUTH_AND_RESET");
    r = run(1, 1, PCS_FATAL);
    CHECK(r == PCS_FATAL && n_auth == 1 && n_shut == 0, "retries=1, SMMU/pins fatal: stop, no retry");
    r = run(1, 1, PCS_ADSPONLY);
    CHECK(r == PCS_ADSPONLY && n_auth == 1, "flag_adsponly: one start");
    r = run(0, 0, PCS_READY);
    CHECK(r == PCS_FAIL && n_auth == 1 && n_shut == 0, "attempts 0 passed in -> treated as 1");

    /* second open in the same driver load (device restart) */
    r = run(1, 0, PCS_READY);
    n_auth = 0; r = pcs_run(&io, &used, 3);
    CHECK(r == PCS_USED && n_auth == 0 && n_shut == 0, "second cold start in one driver load refused: 0 AUTH, 0 SHUTDOWN");

    r = run(3, 0, PCS_READY);
    CHECK(r == PCS_FAIL && n_auth == 3 && n_shut_between == 2, "retries=3 (explicit): 3 AUTH, 2 PAS_SHUTDOWN between");
    r = run(2, 1, PCS_RETRY);
    CHECK(r == PCS_FAIL && n_auth == 2 && n_shut_between == 1, "retries=2: 2 AUTH, 1 PAS_SHUTDOWN between");
    n_auth = n_shut = 0; started = 0; start_ok = 1; stage_res = PCS_READY; stopreq = 1; used = 0; reboot();
    r = pcs_run(&io, &used, 1);
    CHECK(r == PCS_STOP && n_auth == 0, "stop requested: nothing started");

    /* 1.0.6.3 (review C2): two driver loads in one boot session (unload + reload, statics reset) */
    {
        unsigned tot_auth, tot_stale, second_shut, fails[3] = { PCS_FATAL, PCS_RETRY, PCS_READY };
        unsigned okv[3] = { 1, 1, 0 }, i;
        for (i = 0; i < 3; i++) {
            reboot();
            r = load(1, okv[i], fails[i]);
            tot_auth = n_auth; tot_stale = n_stale_shut;
            CHECK(boot == 1 && n_mark == 1, "load 1: ColdStartUsed=1 written before the AUTH");
            r = load(1, 1, PCS_READY);
            tot_auth += n_auth; tot_stale += n_stale_shut; second_shut = n_shut + n_stale_shut;
            CHECK(r == PCS_BOOTUSED && tot_auth == 1 && second_shut == 0 && tot_stale == 0 && n_mark == 0,
                  "load 2 same boot (retries=1): exactly one AUTH in the session, no PAS_SHUTDOWN from load 2");
        }
        /* load 1 succeeded (stream up), device removed (close_hw), reload: still refused */
        reboot();
        r = load(1, 1, PCS_READY);
        m_close(NULL);
        r = load(1, 1, PCS_READY);
        CHECK(r == PCS_BOOTUSED && n_auth == 0 && n_shut == 0 && n_stale_shut == 0, "success, unload, reload: refused, 0 SMC");
        /* the second load with ColdStartRetries raised to 3: only the remaining 2 starts */
        reboot();
        r = load(1, 0, PCS_READY);
        r = load(3, 0, PCS_READY);
        CHECK(r == PCS_FAIL && n_auth == 2 && boot == 3, "retries 1 then 3 in one boot: 2 more starts, budget 3 total");
        r = load(3, 0, PCS_READY);
        CHECK(r == PCS_BOOTUSED && n_auth == 0 && n_stale_shut == 0, "budget 3 used: third load refused");
        /* reboot clears the volatile marker: a new boot starts normally */
        reboot();
        r = load(1, 1, PCS_READY);
        CHECK(r == PCS_READY && n_auth == 1 && boot == 1, "after reboot: normal cold start");
        /* marker unreadable / not writable: fail closed, 0 SMC */
        reboot(); boot_bad = 1;
        r = load(1, 1, PCS_READY);
        CHECK(r == PCS_NOMARK && n_auth == 0 && n_shut == 0, "marker unreadable: no start");
        reboot(); mark_fail = 1;
        r = load(1, 1, PCS_READY);
        CHECK(r == PCS_NOMARK && n_auth == 0 && n_shut == 0, "marker not writable: no start");
    }

    printf(g_fail ? "COLDSTART HOST TESTS: %d FAILED\n" : "COLDSTART HOST TESTS: ALL PASS\n", g_fail);
    return g_fail;
}
