/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* pipa_audio_lockmode.h -- pipa-audio 1.0.7.4: when the SoC IPC lock (drivers/pipa-common/pipa_soclock.h) is used.
 *
 * Lock mode = HKLM\SYSTEM\CurrentControlSet\Services\PipaSensors\Parameters\SensorsEnable is REG_DWORD 1
 * (the same value and the same test pipa-sensors uses to run, pipa_sns_switch.h). Read ONCE in DriverEntry.
 *   - lock mode OFF (sensors driver absent, SensorsEnable missing/0/other): every QMP / SMEM / SMMU call goes straight to
 *     the 1.0.6.5 function, unchanged -- same MMIO sequence as 1.0.6.5, no named event, no extra registry write.
 *   - lock mode ON: the same 1.0.6.5 functions, each run while holding L (\KernelObjects\PipaSocIpcLock); L not taken in
 *     PSL_LOCAL_MS (15 s) / not PASSIVE -> the call writes nothing and fails (QMP/SMEM/SMMU = FALSE). In DriverEntry
 *     audio also writes the volatile marker Services\PipaAudio\Parameters\SocLock\Aware = 1: pipa-sensors starts only
 *     when it sees it (or when audio is not installed / Start=4), so an older audio (1.0.6.5, no L) blocks the sensors.
 *   - H (TCSR mutex 3) stays the 1.0.6.5 scheme inside smem_make_private (write 1, read back) in both modes: between the
 *     two APPS drivers L gives the exclusion, against remote processors H does (as in 1.0.6.5).
 * SMMU in lock mode: first a read-only scan (pam_smmu_classify, same rules as smmu_setup_audio_bypass_raw); if 1.0.6.5
 * would write nothing (SID 0x1801 already covered and its CB not translating) -> TRUE without L, otherwise L + the 1.0.6.5
 * function (which scans again under L).
 * Pure C below (host test: tests/lockmode_test.c). */
#pragma once

#define PAM_SID_AUDIO 0x1801u

/* present: the value exists; is_dword: REG_DWORD of 4 bytes; v: its value */
static int pam_lock_mode(int present, int is_dword, unsigned int v)
{
    return (present && is_dword && v == 1u) ? 1 : 0;
}

#define PAM_NOT_COVERED   0u   /* no valid SMR matches 0x1801 -> 1.0.6.5 would write (or fail without writes) */
#define PAM_COVERED_OTHER 1u   /* covered, S2CR type != translate (bypass/fault) -> 1.0.6.5 writes nothing, TRUE */
#define PAM_COVERED_TRANS 2u   /* covered, S2CR translate -> *cb = context bank; caller checks its SCTLR.M */

/* Same loop as smmu_setup_audio_bypass_raw: n < matches and n < 128, SMR valid bit 31, id 0..14, mask 16..30;
 * the LAST matching SMR wins (raw overwrites covered_idx on each match). */
static unsigned int pam_smmu_classify(unsigned int matches, const unsigned int *smr, const unsigned int *s2cr,
                                      unsigned int *cb)
{
    unsigned int n, covered = 0, cs2 = 0;
    for (n = 0; n < matches && n < 128u; n++) {
        if (smr[n] & 0x80000000u) {
            unsigned int id = smr[n] & 0x7fffu, mask = (smr[n] >> 16) & 0x7fffu;
            if (((id ^ PAM_SID_AUDIO) & ~mask) == 0u) { covered = 1; cs2 = s2cr[n]; }
        }
    }
    if (!covered) return PAM_NOT_COVERED;
    if ((cs2 & 0x30000u) != 0u) return PAM_COVERED_OTHER;
    *cb = cs2 & 0xffu;
    return PAM_COVERED_TRANS;
}

/* 1 = 1.0.6.5 would write (needs L), 0 = it would write nothing. cb_ok: cb < num_cb and its page inside the map;
 * cb_m: SCTLR.M of that CB (only meaningful with cb_ok). Mirrors raw: covered on a translating CB with M=1 -> rewrite. */
static int pam_smmu_needs_write(unsigned int cls, int cb_ok, int cb_m)
{
    if (cls == PAM_NOT_COVERED) return 1;
    if (cls == PAM_COVERED_OTHER) return 0;
    return (cb_ok && cb_m) ? 1 : 0;
}
