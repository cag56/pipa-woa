/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* sensors_host_test.c -- host tests of pipa-sensors pure logic (cl /O2 sensors_host_test.c):
 *   SMMU SID 0x541 route (pipa_smmu_sid.h): Wi-Fi method, readback, rollback, clean stop on an ignored write;
 *   main switch SensorsEnable (pipa_sns_switch.h).
 * Model = pipa apps SMMU as read on this device (UEFI r12 log: ID0 4C017E57, ID1 6000004A, display bank CB4 SCTLR 0xE0).
 * No mutation tests (sprint rules). Exit code = number of failures. */
#include <stdio.h>
#include <string.h>
#include "../src/pipa_smmu_sid.h"
#include "../src/pipa_sns_switch.h"

static int g_fail;
#define CHECK(c, what) do { if (!(c)) { g_fail++; printf("FAIL %s (line %d)\n", what, __LINE__); } else printf("ok   %s\n", what); } while (0)

#define N      0x57u
#define SID    0x541u
#define DISPI  3u
#define CB     4u
#define SCTLR_OFF(cb) (((128u + (cb)) << 12) + PSS_CB_SCTLR)

/* hypervisor behaviours */
#define H_NORMAL     0
#define H_IGN_SMR    1      /* SMR writes ignored */
#define H_IGN_ALL    2      /* every write ignored */
#define H_S2_BYPASS  3      /* S2CR write turns into BYPASS */
#define H_S2_LATE    4      /* S2CR write shows only once the SMR is valid */

static unsigned smr[N], s2[N], s2_shadow[N], sctlr[128], id0, id1, mode, nwr, bad_wr;
static unsigned rd(void *c, unsigned off)
{
    (void)c;
    if (off == PSS_ID0) return id0;
    if (off == PSS_ID1) return id1;
    if (off >= PSS_SMR(0) && off < PSS_SMR(N)) return smr[(off - PSS_SMR(0)) / 4];
    if (off >= PSS_S2CR(0) && off < PSS_S2CR(N)) {
        unsigned i = (off - PSS_S2CR(0)) / 4;
        if (mode == H_S2_LATE && !(smr[i] & PSS_SMR_VALID)) return s2_shadow[i];
        return s2[i];
    }
    if (off >= SCTLR_OFF(0) && off < PSS_WINDOW && ((off - SCTLR_OFF(0)) & 0xFFFu) == 0) return sctlr[(off - SCTLR_OFF(0)) >> 12];
    return 0xDEADBEEFu;
}
static void wr(void *c, unsigned off, unsigned v)
{
    (void)c;
    nwr++;
    if (off >= PSS_S2CR(0) && off < PSS_S2CR(N)) {
        unsigned i = (off - PSS_S2CR(0)) / 4;
        if (PSS_S2_TYPE(v) == 1u) bad_wr++;                 /* BYPASS must never be written */
        if (mode == H_IGN_ALL) return;
        if (mode == H_S2_BYPASS) { s2[i] = 0x00010000u; s2_shadow[i] = s2[i]; return; }
        if (mode == H_S2_LATE) { s2[i] = v; return; }        /* shadow keeps the old value until SMR valid */
        s2[i] = v; s2_shadow[i] = v; return;
    }
    if (off >= PSS_SMR(0) && off < PSS_SMR(N)) {
        if (mode == H_IGN_ALL || mode == H_IGN_SMR) return;
        smr[(off - PSS_SMR(0)) / 4] = v; return;
    }
    bad_wr++;                                               /* any other register: CB, CBAR, SCTLR, ID... */
}
static const PSS_IO io = { 0, rd, wr };

static void reset(unsigned m)
{
    unsigned i;
    mode = m; nwr = 0; bad_wr = 0;
    id0 = 0x4C017E00u | N; id1 = 0x6000004Au;
    for (i = 0; i < N; i++) { smr[i] = 0; s2[i] = s2_shadow[i] = 0x00020000u; }      /* invalid + FAULT */
    for (i = 0; i < 10u; i++) { smr[i] = PSS_SMR_VALID | (0x100u + i); s2[i] = s2_shadow[i] = 5u + (i & 1u); }
    smr[DISPI] = PSS_SMR_VALID | 0x820u; s2[DISPI] = s2_shadow[DISPI] = CB;
    memset(sctlr, 0, sizeof(sctlr)); sctlr[CB] = 0xE0u;
}

int main(void)
{
    static PSS_REC r;
    unsigned v;

    reset(H_NORMAL); v = pss_route(&io, &r, SID);
    CHECK(v == PSS_CREATED && pss_ok(v), "normal: CREATED");
    CHECK(r.idx == 10u && smr[10] == (PSS_SMR_VALID | SID) && s2[10] == CB, "normal: lowest free SMR 10, exact SID mask 0, S2CR TRANS -> display bank 4");
    CHECK(nwr == 2u && bad_wr == 0u, "normal: exactly 2 writes (S2CR then SMR), no CB/CBAR/SCTLR, no BYPASS");
    v = pss_route(&io, &r, SID);
    CHECK(v == PSS_EXISTS && nwr == 2u, "second run: EXISTS, no new write");

    reset(H_IGN_SMR); v = pss_route(&io, &r, SID);
    CHECK(v == PSS_E_SMR && !pss_ok(v), "hyp ignores SMR write: readback differs -> E_SMR, driver stops");
    CHECK(smr[10] == 0u && s2[10] == 0x00020000u && bad_wr == 0u, "hyp ignores SMR: entry rolled back to invalid + FAULT");

    reset(H_IGN_ALL); v = pss_route(&io, &r, SID);
    CHECK(v == PSS_E_SMR && !pss_ok(v) && smr[10] == 0u && s2[10] == 0x00020000u, "hyp ignores every write: E_SMR, nothing changed, stop");

    reset(H_S2_BYPASS); v = pss_route(&io, &r, SID);
    CHECK((v & 0xFFu) == PSS_E_S2CR && !pss_ok(v) && smr[10] == 0u, "S2CR reads back BYPASS: E_S2CR before any SMR write, stop");
    CHECK(bad_wr == 0u, "S2CR BYPASS case: we never wrote BYPASS ourselves");

    reset(H_S2_LATE); v = pss_route(&io, &r, SID);
    CHECK(v == PSS_CREATED && rd(0, PSS_S2CR(10)) == CB, "S2CR visible only with a valid SMR (pipasmmu case): CREATED after the SMR readback");

    reset(H_NORMAL); sctlr[CB] = 0xE1u; v = pss_route(&io, &r, SID);
    CHECK(v == PSS_E_DISPCB && nwr == 0u, "display bank translating (M=1): refused, 0 writes");

    reset(H_NORMAL); smr[DISPI] = 0; v = pss_route(&io, &r, SID);
    CHECK(v == PSS_E_NODISP && nwr == 0u, "no 0x820 SMR: refused, 0 writes");

    reset(H_NORMAL); smr[5] = PSS_SMR_VALID | 0x820u; s2[5] = CB; v = pss_route(&io, &r, SID);
    CHECK(v == PSS_E_NODISP && nwr == 0u, "two 0x820 SMRs: refused, 0 writes");

    reset(H_NORMAL); smr[20] = PSS_SMR_VALID | (0x0Fu << 16) | 0x540u; s2[20] = 7u; v = pss_route(&io, &r, SID);
    CHECK(v == PSS_E_OTHER && nwr == 0u, "0x541 already covered by a masked SMR of another bank: not touched, stop");

    reset(H_NORMAL); s2[10] = s2_shadow[10] = 0x00010000u; v = pss_route(&io, &r, SID);
    CHECK(v == PSS_E_OLDS2 && nwr == 0u, "free entry has old BYPASS S2CR: not written (could not restore exactly)");

    reset(H_NORMAL); { unsigned i; for (i = 0; i + 1u < N; i++) if (!(smr[i] & PSS_SMR_VALID)) smr[i] = PSS_SMR_VALID | (0x2000u + i); }
    v = pss_route(&io, &r, SID);
    CHECK(v == PSS_E_NOFREE && nwr == 0u, "only the last index free: never used -> NOFREE, 0 writes");

    reset(H_NORMAL); id0 = 0xFFFFFFFFu; id1 = 0xFFFFFFFFu; v = pss_route(&io, &r, SID);
    CHECK(v == PSS_E_LAYOUT && nwr == 0u, "all-ones ID registers: LAYOUT, 0 writes");

    /* switch */
    CHECK(!pipa_sns_enabled(PIPA_SNS_REG_MISSING, PIPA_SNS_REG_MISSING, 0), "switch: SensorsEnable missing -> OFF");
    CHECK(!pipa_sns_enabled(0u, 0u, 0), "switch: SensorsEnable=0 -> OFF");
    CHECK(pipa_sns_enabled(1u, 0u, 0), "switch: SensorsEnable=1, Disable=0 -> ON");
    CHECK(pipa_sns_enabled(1u, PIPA_SNS_REG_MISSING, 0), "switch: SensorsEnable=1, Disable missing -> ON");
    CHECK(!pipa_sns_enabled(2u, 0u, 0), "switch: SensorsEnable=2 -> OFF (only exactly 1 runs)");
    CHECK(!pipa_sns_enabled(1u, 1u, 0), "switch: Disable=1 wins -> OFF");
    CHECK(!pipa_sns_enabled(1u, 0u, 1), "switch: file flag wins -> OFF");

    /* sensors-1065: audio gate (PipaSocIpcLock contract) and RotateEnable */
    CHECK(pipa_sns_audio_gate(0, PIPA_SNS_REG_MISSING, PIPA_SNS_REG_MISSING, PIPA_SNS_REG_MISSING) == 0, "audio gate 1.0.3.1: no PipaAudio service (D2/emergency) -> stop");
    CHECK(pipa_sns_audio_gate(1, 3u, 1u, 1u) == 1, "audio gate: audio 1.0.7.4 in lock mode (Aware=1) -> go");
    CHECK(pipa_sns_audio_gate(1, 3u, 1u, PIPA_SNS_REG_MISSING) == 0, "audio gate: audio loaded, no Aware (1.0.6.5) -> wait/stop");
    CHECK(pipa_sns_audio_gate(1, 3u, PIPA_SNS_REG_MISSING, PIPA_SNS_REG_MISSING) == 0, "audio gate: audio enabled, not loaded yet -> wait");
    CHECK(pipa_sns_audio_gate(1, 4u, PIPA_SNS_REG_MISSING, PIPA_SNS_REG_MISSING) == 0, "audio gate 1.0.3.1: Start=4 and not loaded -> stop");
    CHECK(pipa_sns_audio_gate(1, 4u, 0u, PIPA_SNS_REG_MISSING) == 0, "audio gate 1.0.3.1: Start=4, Enum.Count=0 -> stop");
    CHECK(pipa_sns_audio_gate(0, PIPA_SNS_REG_MISSING, PIPA_SNS_REG_MISSING, 1u) == 1, "audio gate 1.0.3.1: Aware=1 is the only go (inputs ignored)");
    CHECK(pipa_sns_audio_gate(1, 4u, 0u, 2u) == 0, "audio gate 1.0.3.1: Aware=2 -> stop");
    CHECK(pipa_sns_audio_gate(1, 4u, 1u, PIPA_SNS_REG_MISSING) == 0, "audio gate: Start=4 set live but audio still loaded -> wait/stop");
    CHECK(pipa_sns_audio_gate(1, 3u, 1u, 0u) == 0, "audio gate: Aware=0 -> wait/stop");
    CHECK(pipa_sns_rotate(1u) == 1 && pipa_sns_rotate(0u) == 0 && pipa_sns_rotate(PIPA_SNS_REG_MISSING) == 0 && pipa_sns_rotate(2u) == 0,
          "RotateEnable: only exactly 1 reports accelerometer data");

    printf(g_fail ? "SENSORS HOST TESTS: %d FAILED\n" : "SENSORS HOST TESTS: ALL PASS\n", g_fail);
    return g_fail;
}
