/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* pipa_coldstart.h -- ADSP cold-start attempts. On OnePlus the pattern "PAS_AUTH_AND_RESET fails ->
 * PAS_SHUTDOWN -> init again" in one boot ended in a CrashDump. So:
 *   - Parameters\ColdStartRetries (REG_DWORD) = number of attempts, 1..3; absent / wrong type / out of range -> 1;
 *   - with 1 attempt: exactly one elish_adsp_start (one AUTH_AND_RESET), no close_hw (PAS_SHUTDOWN) + re-init in the loop;
 *   - one cold-start sequence per driver load: any later open (restart of the device) is refused, log and stop.
 * The stale-state PAS_SHUTDOWN inside elish_adsp_start (left over from the previous boot, before the first AUTH) stays.
 * 1.0.6.3 / 1.0.7.2 (review C2): one cold-start budget per BOOT, not per driver load. A driver unload + reload in the same
 * boot resets the statics, and elish_adsp_start would see the ADSP's stale READY/HANDOVER SMP2P bits -> PAS_SHUTDOWN
 * (elish_adsp.c "cleared stale ADSP state") + AUTH again = the OnePlus pattern. So the number of elish_adsp_start calls
 * made in this boot lives in a volatile registry value (Parameters\Volatile\ColdStartUsed, REG_OPTION_VOLATILE: gone
 * at reboot). It is written (and read back) BEFORE every elish_adsp_start. At start: used >= attempts -> nothing is
 * started (no stale PAS_SHUTDOWN, no AUTH), log and stop: audio stays dead until reboot, by design. used < attempts
 * (only with ColdStartRetries > 1) -> the rest of the budget. Marker not written / unreadable -> no start (fail closed).
 * Pure C (host test: tests/coldstart_test.c). */
#pragma once

#define PCS_MAX       3u
#define PCS_DEFAULT   1u

/* stage results after a successful elish_adsp_start */
#define PCS_READY     0u   /* stream open: done */
#define PCS_RETRY     1u   /* afe_start / stream_open failed: another attempt if the budget allows */
#define PCS_FATAL     2u   /* SMMU / pins: stop now */
#define PCS_ADSPONLY  3u   /* flag_adsponly: ADSP up, done */
/* loop results */
#define PCS_FAIL      4u   /* every attempt used */
#define PCS_STOP      5u   /* stop requested */
#define PCS_USED      6u   /* a cold start was already done in this driver load: nothing started */
#define PCS_BOOTUSED  7u   /* the boot budget was used by an earlier driver load (volatile marker): nothing started */
#define PCS_NOMARK    8u   /* the boot marker could not be read / written: nothing (more) started */

#define PCS_BOOT_BAD  0xFFFFFFFFu  /* boot_get: the marker is unreadable / malformed */

static unsigned pcs_attempts(int present, int is_dword, unsigned v)
{
    if (!present || !is_dword || v < 1u || v > PCS_MAX) return PCS_DEFAULT;
    return v;
}

typedef struct {
    void *ctx;
    int      (*stop)(void *ctx);
    void     (*close_hw)(void *ctx);              /* elish_sound_close_hw: PAS_SHUTDOWN if the DSP was started */
    void     (*sleep_ms)(void *ctx, unsigned ms);
    int      (*adsp_start)(void *ctx);            /* elish_adsp_start: one PAS_AUTH_AND_RESET at most */
    unsigned (*stage)(void *ctx);                 /* PCS_READY / RETRY / FATAL / ADSPONLY */
    void     (*log_retry)(void *ctx, unsigned k, unsigned n, unsigned ms);
    unsigned (*boot_get)(void *ctx);              /* starts already made in this boot: 0 if no marker, PCS_BOOT_BAD */
    int      (*boot_mark)(void *ctx, unsigned n); /* store n starts in this boot (volatile) + read back; 1 = ok */
} PCS_IO;

static unsigned pcs_run(const PCS_IO *io, volatile long *used, unsigned attempts)
{
    static const unsigned wait_ms[PCS_MAX] = { 0u, 3000u, 5000u };
    unsigned k, r, boot, budget;
    if (*used) return PCS_USED;
    *used = 1;
    if (attempts < 1u || attempts > PCS_MAX) attempts = PCS_DEFAULT;
    boot = io->boot_get(io->ctx);
    if (boot == PCS_BOOT_BAD) return PCS_NOMARK;
    if (boot >= attempts) return PCS_BOOTUSED;        /* earlier driver load in this boot used the budget */
    budget = attempts - boot;
    for (k = 0; k < budget; k++) {
        if (io->stop(io->ctx)) return PCS_STOP;
        if (k > 0) {                                  /* only when ColdStartRetries > 1 */
            io->log_retry(io->ctx, k, budget - 1u, wait_ms[k]);
            io->close_hw(io->ctx);
            io->sleep_ms(io->ctx, wait_ms[k]);
            if (io->stop(io->ctx)) return PCS_STOP;
        }
        if (!io->boot_mark(io->ctx, boot + k + 1u)) return PCS_NOMARK;   /* before any SMC of this start */
        if (!io->adsp_start(io->ctx)) continue;
        r = io->stage(io->ctx);
        if (r != PCS_RETRY) return r;
    }
    return PCS_FAIL;
}
