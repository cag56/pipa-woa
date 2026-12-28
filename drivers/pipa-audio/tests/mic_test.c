/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* mic_test.c -- host test of drivers/pipa-audio/src/pipa_mic.h (x64, cl /W4 /O2 mic_test.c). Exit code = failures.
 * 1. pmc_stage: OFF unless MicEnable == 1 and MicStage in 1..4.
 * 2. pmc_wcd_init: final value of every register = Fedora reference (mic-ref.txt, line in the comment); never writes the
 *    status / read-only registers or the registers of the wrong route; contains the io_init registers 1.0.6.6 missed;
 *    rb flag set exactly on the last write of each register; HPF init pulses on bit5; total sleep within the M2 budget.
 * 3. pmc_txm_stream: final values = Fedora, DEC1 from SWR ADC1 (0x0108 = 2), TX volume -4 dB, PATH_CTL written last.
 * 4. pmc_micb_on/off, pmc_isqrt64, pmc_stat_*.
 * 5-7. review F4 (MCP_CFG), F5/F6 (port tables), F1/F7 (pmc_teardown order). 8-9. re-review Z1 (ADSP lost), Z2 (buffer).
 * 10-12. 1.0.7.7 M4: read ring, position, ring copy, faults, format, unanswered map. */
#include <stdio.h>
#include <string.h>
#include "../src/pipa_mic.h"

static int g_fail;
#define CHECK(c, what) do { if (!(c)) { g_fail++; printf("FAIL %s (line %d)\n", what, __LINE__); } else printf("ok   %s\n", what); } while (0)

/* Fedora end values: mic-ref.txt, a register dump under Linux, not published (wcd938x_csr section), line numbers in the comments */
static const struct { unsigned short reg; unsigned char val; } fedora_wcd[] = {
    { 0x3103, 0xDE }, /* 2160 */ { 0x312A, 0x00 }, /* 2173 */ { 0x3029, 0x85 }, /* 2015 */ { 0x3001, 0x80 }, /* 1984 */
    { 0x3132, 0x00 }, /* 2176 */ { 0x3140, 0x95 }, /* 2190 */ { 0x3141, 0x95 }, /* 2191 */ { 0x30DD, 0xA8 }, /* 2141 */
    { 0x345B, 0x06 }, /* 2326 */ { 0x31E1, 0x14 }, /* 2233 */ { 0x31DF, 0x08 }, /* 2231 */ { 0x34D0, 0x55 }, /* 2438 */
    { 0x34D1, 0x44 }, /* 2439 */ { 0x34D2, 0x11 }, /* 2440 */ { 0x34D3, 0x00 }, /* 2441 */ { 0x34D4, 0x00 }, /* 2442 */
    { 0x306B, 0xFA }, /* 2029 */ { 0x306E, 0xFA }, /* 2032 */ { 0x3071, 0xFA }, /* 2035 */ { 0x3074, 0xFA }, /* 2038 */
    { 0x308F, 0xFA }, /* 2065 */ { 0x30E2, 0xD9 }, /* 2146 */ { 0x346B, 0x4C }, /* 2339 */ { 0x3405, 0x00 }, /* 2245 */
    { 0x3408, 0x18 }, /* 2248 */ { 0x3409, 0xF0 }, /* 2249 */ { 0x3417, 0x1F }, /* 2259 */ { 0x3457, 0x02 }, /* 2323 */
    { 0x3410, 0x30 }, /* 2256 */ { 0x3411, 0x30 }, /* 2257 */ { 0x3127, 0x80 }, /* 2170 */ { 0x300F, 0x14 }, /* 1990 */
    { 0x3011, 0x14 }, /* 1992 */ { 0x3025, 0x63 }, /* 2012 */ { 0x3026, 0x63 }, /* 2013 */
};
/* never written: RO / status (0x305B, 0x34A4, 0x3471), MICB1/MICB2/MICB2_RAMP (wrong route / MBHC), wrong-name LDO
 * registers 1.0.6.6 wrote (0x3128 AUX_AUXPA, 0x3129 LDORXTX_MODE), MBHC 0x31B1, ADC1/ADC3 gains (not in the route),
 * 0x3040 (reset value) */
static const unsigned short forbidden_wcd[] = { 0x305B, 0x34A4, 0x3471, 0x3022, 0x3023, 0x3024, 0x3128, 0x3129, 0x31B1,
                                                0x300E, 0x3010, 0x3040 };
static const struct { unsigned short off; unsigned int val; } fedora_txm[] = {
    { 0x0088, 0x00 }, { 0x0090, 0x01 }, { 0x00A4, 0x0C }, { 0x00C0, 0x0E }, { 0x00C4, 0x0E }, { 0x00C8, 0x0E },   /* 1033-1050 */
    { 0x00CC, 0x0E }, { 0x00D0, 0x00 }, { 0x00D4, 0x00 }, { 0x0100, 0x04 }, { 0x0104, 0x01 }, { 0x0108, 0x02 },   /* 1050-1065 */
    { 0x010C, 0x01 }, { 0x0110, 0x00 }, { 0x0114, 0x00 }, { 0x0118, 0x00 }, { 0x011C, 0x00 },                     /* 1066-1070 */
    { 0x0400, 0x24 }, { 0x0404, 0x10 }, { 0x0408, 0x0B }, { 0x040C, 0xFC }, { 0x0418, 0x01 }, { 0x041C, 0x3C },   /* 1255-1262 */
    { 0x0420, 0x20 }, { 0x042C, 0x0A },                                                                           /* 1263, 1266 */
    { 0x0480, 0x24 }, { 0x0484, 0x10 }, { 0x0488, 0x0B }, { 0x048C, 0xFC }, { 0x0498, 0x01 }, { 0x049C, 0x3C },   /* 1287-1294 */
    { 0x04A0, 0x20 },                                                                                             /* 1295 */
};

static int last_wcd(unsigned short reg, unsigned int *idx)
{
    int v = -1; unsigned int i;
    for (i = 0; i < PMC_N(pmc_wcd_init); i++) if (pmc_wcd_init[i].reg == reg) { v = pmc_wcd_init[i].val; *idx = i; }
    return v;
}

/* re-review Z1 mock driver: state + recorded actions for pmc_teardown_run */
typedef struct {
    PMC_TD st;              /* driver flags (adsp_ok is set by fill) */
    int dead;               /* crash flag (SMP2P fatal / GLINK down)  */
    int unanswered;         /* the capture close will get no answer   */
    int lost_now;           /* set by STREAM when unanswered          */
    int lost_calls;
    unsigned char log[16];
    unsigned int n;
    int adsp_ok_at[16];
} MOCK;
static void mk_fill(void *c, PMC_TD *t, int ok) { MOCK *m = (MOCK *)c; *t = m->st; t->adsp_ok = ok; }
static void mk_act(void *c, unsigned char a, int ok)
{
    MOCK *m = (MOCK *)c;
    if (m->n < 16) { m->adsp_ok_at[m->n] = ok; m->log[m->n++] = a; }
    if (a == PMC_A_STREAM) { m->st.stream = 0; if (m->unanswered) m->lost_now = 1; }
    if (a == PMC_A_FORGET || a == PMC_A_MICB_OFF) m->st.micb = 0;
    if (a == PMC_A_MACRO_OFF) m->st.txm = 0;
    if (a == PMC_A_CLK_OFF) m->st.clk_mclk = m->st.clk_npl = 0;
    if (a == PMC_A_DEVOTE) m->st.held_macro = m->st.held_dcodec = 0;
}
static int mk_lost(void *c) { MOCK *m = (MOCK *)c; m->lost_calls++; return m->dead || m->lost_now; }
static void mk_full(MOCK *m)
{
    memset(m, 0, sizeof(*m));
    m->st.stream = 1; m->st.micb = 1; m->st.txm = 1; m->st.clk_mclk = 1; m->st.clk_npl = 1;
    m->st.held_macro = 1; m->st.held_dcodec = 1; m->st.h_macro = 5; m->st.h_dcodec = 6;
}
static unsigned int mk_run(MOCK *m, int adsp_ok, int full)
{
    PMC_OPS o;
    o.ctx = m; o.fill = mk_fill; o.act = mk_act; o.lost = mk_lost;
    return pmc_teardown_run(&o, adsp_ok, full);
}
static int mk_has(const MOCK *m, unsigned char a) { unsigned int k; for (k = 0; k < m->n; k++) if (m->log[k] == a) return 1; return 0; }
static int mk_no_mmio_apr_after_stream(const MOCK *m)
{
    unsigned int k;
    for (k = 0; k < m->n; k++)
        if (m->log[k] == PMC_A_MICB_OFF || m->log[k] == PMC_A_MACRO_OFF || m->log[k] == PMC_A_CLK_OFF || m->log[k] == PMC_A_DEVOTE) return 0;
    return 1;
}

int main(void)
{
    unsigned int i, j, idx = 0, ms = 0, ok;
    char what[96];

    /* 1 */
    CHECK(pmc_stage(0, 0, 0, 0) == 0, "MicEnable absent -> off");
    CHECK(pmc_stage(1, 0, 1, 3) == 0, "MicEnable 0 + MicStage 3 -> off");
    CHECK(pmc_stage(1, 2, 1, 3) == 0, "MicEnable 2 -> off");
    CHECK(pmc_stage(0, 1, 1, 3) == 0, "MicEnable not REG_DWORD -> off");
    CHECK(pmc_stage(1, 1, 0, 3) == 0, "MicStage absent -> off");
    CHECK(pmc_stage(1, 1, 1, 0) == 0 && pmc_stage(1, 1, 1, 5) == 0 && pmc_stage(1, 1, 1, 0xFFFFFFFFu) == 0, "MicStage 0/5/-1 -> off");
    for (i = 1; i <= 4; i++) { sprintf(what, "MicEnable 1 MicStage %u -> %u", i, i); CHECK(pmc_stage(1, 1, 1, i) == i, what); }

    /* 2 */
    for (i = 0; i < PMC_N(fedora_wcd); i++) {
        int v = last_wcd(fedora_wcd[i].reg, &idx);
        sprintf(what, "WCD 0x%04X final 0x%02X = Fedora 0x%02X", fedora_wcd[i].reg, v & 0xFF, fedora_wcd[i].val);
        CHECK(v == fedora_wcd[i].val, what);
    }
    for (i = 0; i < PMC_N(pmc_wcd_init); i++) {
        ok = 0;
        for (j = 0; j < PMC_N(fedora_wcd); j++) if (fedora_wcd[j].reg == pmc_wcd_init[i].reg) ok = 1;
        if (!ok) { sprintf(what, "WCD 0x%04X written but not in the Fedora list", pmc_wcd_init[i].reg); CHECK(0, what); }
    }
    for (i = 0; i < PMC_N(forbidden_wcd); i++) {
        ok = 1;
        for (j = 0; j < PMC_N(pmc_wcd_init); j++) if (pmc_wcd_init[j].reg == forbidden_wcd[i]) ok = 0;
        sprintf(what, "WCD 0x%04X never written", forbidden_wcd[i]);
        CHECK(ok, what);
    }
    for (i = 0; i < PMC_N(pmc_wcd_init); i++) {
        last_wcd(pmc_wcd_init[i].reg, &idx);
        if ((pmc_wcd_init[i].rb != 0) != (idx == i)) { sprintf(what, "rb flag of row %u (0x%04X)", i, pmc_wcd_init[i].reg); CHECK(0, what); }
        ms += pmc_wcd_init[i].ms;
    }
    CHECK(1, "rb flags checked");
    {   /* order inside io_init: SLEEP_CTL first, ANA_BIAS 80 -> C0 -> 80 */
        CHECK(pmc_wcd_init[0].reg == 0x3103 && pmc_wcd_init[1].reg == 0x3103 && pmc_wcd_init[2].reg == 0x3103, "SLEEP_CTL first (wcd938x.c:347-351)");
        for (i = 0; i < PMC_N(pmc_wcd_init) && pmc_wcd_init[i].reg != 0x3001; i++) {}
        CHECK(i + 2 < PMC_N(pmc_wcd_init) && pmc_wcd_init[i].val == 0x80 && pmc_wcd_init[i + 1].val == 0xC0 && pmc_wcd_init[i + 1].ms >= 10 &&
              pmc_wcd_init[i + 2].val == 0x80, "ANA_BIAS 80, C0 + 10 ms, 80");
    }
    for (i = 0; i + 1 < PMC_N(pmc_wcd_init); i++)
        if (pmc_wcd_init[i].reg == 0x300F || pmc_wcd_init[i].reg == 0x3011) {
            CHECK(pmc_wcd_init[i].val == 0x34 && pmc_wcd_init[i].ms >= 1 && pmc_wcd_init[i + 1].reg == pmc_wcd_init[i].reg &&
                  pmc_wcd_init[i + 1].val == 0x14, "HPF2/HPF4_INIT pulse on bit5 (0x34 -> 0x14)");
            i++;
        }
    for (i = 0; i < PMC_N(pmc_wcd_init) && pmc_wcd_init[i].reg != 0x3127; i++) {}
    for (j = 0; j < PMC_N(pmc_wcd_init) && pmc_wcd_init[j].reg != 0x300F; j++) {}
    CHECK(i < j, "ADC2 MUX INP3 set before ADC2 enable/HPF pulse");
    sprintf(what, "M2 table sleeps %u ms < 100 ms (budget 1000 ms incl. SWR waits)", ms);
    CHECK(ms < 100, what);

    /* 3 */
    for (i = 0; i < PMC_N(fedora_txm); i++) {
        int v = -1;
        for (j = 0; j < PMC_N(pmc_txm_stream); j++) if (pmc_txm_stream[j].off == fedora_txm[i].off) v = (int)pmc_txm_stream[j].val;
        sprintf(what, "TXM 0x%04X = Fedora 0x%02X", fedora_txm[i].off, fedora_txm[i].val);
        CHECK(v == (int)fedora_txm[i].val, what);
    }
    CHECK(PMC_N(pmc_txm_stream) == PMC_N(fedora_txm), "TXM table has no extra rows");
    CHECK(pmc_txm_stream[PMC_N(pmc_txm_stream) - 2].off == 0x0400 && pmc_txm_stream[PMC_N(pmc_txm_stream) - 1].off == 0x0480, "TX0/TX1 PATH_CTL last");

    /* 4 */
    CHECK(PMC_N(pmc_micb_on) == 2 && pmc_micb_on[0].reg == 0x3025 && pmc_micb_on[0].val == 0x63 && pmc_micb_on[1].reg == 0x3026 && pmc_micb_on[1].val == 0x63, "MICB3/4 on = 0x63");
    CHECK(PMC_N(pmc_micb_off) == 2 && pmc_micb_off[0].val == 0x23 && pmc_micb_off[1].val == 0x23, "MICB3/4 off = 0x23 (EN 00, 2.75 V kept)");
    CHECK(pmc_isqrt64(0) == 0 && pmc_isqrt64(1) == 1 && pmc_isqrt64(99) == 9 && pmc_isqrt64(100) == 10 &&
          pmc_isqrt64(32768ull * 32768ull) == 32768 && pmc_isqrt64(0xFFFFFFFFFFFFFFFFull) == 0xFFFFFFFFu, "isqrt64");
    {
        short x[8] = { 100, -200, -100, 200, 32767, -32768, 0, 0 };
        PMC_STAT s; memset(&s, 0, sizeof(s));
        pmc_stat_add(&s, x, 4, 2);
        CHECK(s.peak[0] == 32767 && s.peak[1] == 32768 && s.clip[0] == 1 && s.clip[1] == 1 && s.n == 4, "stat stereo peak/clip");
        CHECK(pmc_stat_rms(&s, 0) == pmc_isqrt64((100ull * 100 + 100 * 100 + 32767ull * 32767) / 4), "stat rms ch0");
        memset(&s, 0, sizeof(s));
        pmc_stat_add(&s, x, 8, 1);
        CHECK(s.peak[0] == 32768 && s.peak[1] == 0 && s.n == 8, "stat mono");
        pmc_stat_add(&s, x, 8, 3);
        CHECK(s.n == 8, "stat ch 3 ignored");
    }
    /* 5. review F4: MCP_CFG only bits 21:17 = 0x1f */
    CHECK(pmc_mcp_cfg(0x00000000u) == 0x003E0000u && pmc_mcp_cfg(0xFFFFFFFFu) == 0xFFFFFFFFu &&
          pmc_mcp_cfg(0x0001FF00u) == 0x003FFF00u && pmc_mcp_cfg(0x12345678u) == ((0x12345678u & ~0x003E0000u) | 0x003E0000u),
          "F4 MCP_CFG replace bits 21:17 only");
    /* 6. review F5/F6: ports */
    {
        int pc = 0, ce1 = -1, ce2 = -1, h[4] = { -1, -1, -1, -1 };
        unsigned int c2 = 0, c3 = 0;
        for (i = 0; i < PMC_N(pmc_dp_bank1); i++) { if ((pmc_dp_bank1[i].reg & 0xFF) == 0x05) pc++; if ((pmc_dp_bank1[i].reg & 0xF0) == 0x20) pc += 100; }
        for (i = 0; i < PMC_N(pmc_dp_bank0); i++) {
            if ((pmc_dp_bank0[i].reg & 0xFF) == 0x05) pc++;
            if (pmc_dp_bank0[i].reg == 0x0120) ce1 = pmc_dp_bank0[i].val;
            if (pmc_dp_bank0[i].reg == 0x0220) ce2 = pmc_dp_bank0[i].val;
        }
        CHECK(pc == 0, "F6 no PREPARECTRL (DPn+0x05) write, bank-1 table has no bank-0 rows");
        CHECK(ce1 == 0x02 && ce2 == 0x02, "F6 slave DP1/DP2 ChannelEn bank 0 = 0x02 (ADC2 / ADC4, ch BIT(1))");
        for (i = 0; i < PMC_N(pmc_mp_bank1); i++) {
            if (pmc_mp_bank1[i].off == 0x1274) h[1] = (int)pmc_mp_bank1[i].val;
            if (pmc_mp_bank1[i].off == 0x1374) h[3] = (int)pmc_mp_bank1[i].val;
        }
        for (i = 0; i < PMC_N(pmc_mp_bank0); i++) {
            if (pmc_mp_bank0[i].off == 0x1234) h[0] = (int)pmc_mp_bank0[i].val;
            if (pmc_mp_bank0[i].off == 0x1334) h[2] = (int)pmc_mp_bank0[i].val;
            if (pmc_mp_bank0[i].off == 0x1224) c2 = pmc_mp_bank0[i].val;
            if (pmc_mp_bank0[i].off == 0x1324) c3 = pmc_mp_bank0[i].val;
        }
        CHECK(h[0] == 0xF0 && h[1] == 0xF0 && h[2] == 0xF0 && h[3] == 0xF0, "F5 master HCTRL 0x1234/0x1274/0x1334/0x1374 = 0xF0");
        CHECK((c2 >> 24) == 0x02 && (c3 >> 24) == 0x02, "F6 master port 2/3 EN_CHAN = 0x02");
        CHECK((c2 & 0x00FFFFFFu) == 0x000101u && (c3 & 0x00FFFFFFu) == 0x000001u, "master port 2/3 offsets unchanged (1.0.6.6)");
    }
    /* 7. review F1/F7: teardown order */
    {
        PMC_TD t; unsigned char a[8]; unsigned int n, k;
        int ps, pm, pmac, pc, pd;
        memset(&t, 0, sizeof(t));
        t.adsp_ok = 1;
        n = pmc_teardown(&t, a, 8);
        CHECK(n == 0, "F1 MicEnable=0 state: no action at all");
        memset(&t, 0, sizeof(t));
        t.adsp_ok = 1; t.stream = 1; t.micb = 1; t.txm = 1; t.clk_mclk = 1; t.clk_npl = 1; t.held_macro = 1; t.held_dcodec = 1;
        t.h_macro = 5; t.h_dcodec = 6;
        n = pmc_teardown(&t, a, 8);
        ps = pm = pmac = pc = pd = -1;
        for (k = 0; k < n; k++) {
            if (a[k] == PMC_A_STREAM) ps = (int)k;
            if (a[k] == PMC_A_MICB_OFF) pm = (int)k;
            if (a[k] == PMC_A_MACRO_OFF) pmac = (int)k;
            if (a[k] == PMC_A_CLK_OFF) pc = (int)k;
            if (a[k] == PMC_A_DEVOTE) pd = (int)k;
        }
        CHECK(n == 5 && ps == 0 && pm == 1 && pmac == 2 && pc == 3 && pd == 4, "F1 order: stream, MICB off, macro bits, AFE clocks, devote");
        t.clk_npl = 0;
        n = pmc_teardown(&t, a, 8);
        CHECK(n >= 2 && a[0] == PMC_A_STREAM && a[1] == PMC_A_FORGET, "F1 clock gone: no MICB SWR write (FORGET)");
        for (k = 0, ok = 1; k < n; k++) if (a[k] == PMC_A_MACRO_OFF || a[k] == PMC_A_MICB_OFF) ok = 0;
        CHECK(ok, "F1 clock gone: no LPASS MMIO action");
        t.clk_npl = 1; t.h_macro = 0;
        n = pmc_teardown(&t, a, 8);
        for (k = 0, ok = 1; k < n; k++) if (a[k] == PMC_A_MACRO_OFF || a[k] == PMC_A_MICB_OFF) ok = 0;
        CHECK(ok, "F7 handle 0: no MMIO");
        CHECK(n >= 1 && a[n - 1] == PMC_A_DEVOTE, "F7 handle 0 for MACRO: devote still sent for DCODEC (non-zero)");
        t.h_dcodec = 0;
        n = pmc_teardown(&t, a, 8);
        for (k = 0, ok = 1; k < n; k++) if (a[k] == PMC_A_DEVOTE) ok = 0;
        CHECK(ok, "F7 both handles 0: no devote");
        memset(&t, 0, sizeof(t));
        t.adsp_ok = 0; t.stream = 1; t.micb = 1; t.txm = 1; t.clk_mclk = 1; t.clk_npl = 1; t.held_macro = 1; t.held_dcodec = 1;
        t.h_macro = 5; t.h_dcodec = 6;
        n = pmc_teardown(&t, a, 8);
        CHECK(n == 1 && a[0] == PMC_A_FORGET, "ADSP gone: no APR, no MMIO");
        memset(&t, 0, sizeof(t));
        t.adsp_ok = 1; t.txm = 1; t.clk_mclk = 1; t.clk_npl = 1; t.held_macro = 1; t.held_dcodec = 1; t.h_macro = 5; t.h_dcodec = 6;
        n = pmc_teardown(&t, a, 8);
        CHECK(n == 3 && a[0] == PMC_A_MACRO_OFF && a[1] == PMC_A_CLK_OFF && a[2] == PMC_A_DEVOTE, "F7 M2 abort: macro bits before AFE clocks off");
        n = pmc_teardown(&t, a, 1);
        CHECK(n == 1, "max respected");
    }
    /* 8. re-review Z1: ADSP lost during teardown (pmc_teardown_run) */
    {
        MOCK m;
        unsigned int n;
        memset(&m, 0, sizeof(m));
        n = mk_run(&m, 1, 1);
        CHECK(n == 0 && m.lost_calls == 0, "Z1 MicEnable=0 state: no action, crash flag not even read");
        mk_full(&m);
        n = mk_run(&m, 1, 1);
        CHECK(n == 5 && m.log[0] == PMC_A_STREAM && m.log[1] == PMC_A_MICB_OFF && m.log[4] == PMC_A_DEVOTE, "Z1 ADSP fine: full F1 order unchanged");
        mk_full(&m);
        n = mk_run(&m, 1, 0);
        CHECK(n == 2 && m.log[0] == PMC_A_STREAM && m.log[1] == PMC_A_MICB_OFF, "Z1 ADSP fine, stream close: STREAM + MICB_OFF only");
        mk_full(&m); m.dead = 1;
        n = mk_run(&m, 1, 1);
        CHECK(n == 1 && m.log[0] == PMC_A_FORGET && m.adsp_ok_at[0] == 0, "Z1 crash flag at entry (close_hw): FORGET only, adsp_ok 0");
        CHECK(!mk_has(&m, PMC_A_STREAM) && mk_no_mmio_apr_after_stream(&m), "Z1 crash flag: no APR, no LPASS MMIO");
        mk_full(&m); m.dead = 1;
        n = mk_run(&m, 1, 0);
        CHECK(n == 1 && m.log[0] == PMC_A_FORGET, "Z1 crash flag at entry (stop_capture): FORGET only");
        mk_full(&m); m.unanswered = 1;
        n = mk_run(&m, 1, 1);
        CHECK(n == 2 && m.log[0] == PMC_A_STREAM && m.log[1] == PMC_A_FORGET && m.adsp_ok_at[1] == 0, "Z1 close unanswered (close_hw): STREAM then FORGET only");
        CHECK(mk_no_mmio_apr_after_stream(&m), "Z1 close unanswered: no MICB_OFF / MACRO_OFF / CLK_OFF / DEVOTE");
        mk_full(&m); m.unanswered = 1;
        n = mk_run(&m, 1, 0);
        CHECK(n == 2 && m.log[1] == PMC_A_FORGET && mk_no_mmio_apr_after_stream(&m), "Z1 close unanswered (stop_capture): no swr2 MICB write");
        mk_full(&m); m.unanswered = 1; m.st.micb = 0;
        n = mk_run(&m, 1, 1);
        CHECK(n == 1 && m.log[0] == PMC_A_STREAM, "Z1 close unanswered, MIC BIAS already off: nothing after STREAM");
        mk_full(&m);
        n = mk_run(&m, 0, 1);
        CHECK(n == 1 && m.log[0] == PMC_A_FORGET && m.lost_calls == 0, "Z1 caller adsp_ok 0: FORGET only");
    }
    /* 9. re-review Z2: capture buffer ownership */
    {
        PMC_CAP c; int f;
        c.mapped = 1; c.unconfirmed = 0; c.buf = 1;
        f = pmc_cap_stream_close(&c, 1);
        CHECK(f == 1 && c.buf == 0 && c.unconfirmed == 0 && c.mapped == 0, "Z2 unmap ACK: buffer freed in the stream close");
        c.mapped = 1; c.unconfirmed = 0; c.buf = 1;
        f = pmc_cap_stream_close(&c, 0);
        CHECK(f == 0 && c.buf == 1 && c.unconfirmed == 1 && c.mapped == 0, "Z2 unmap unanswered: buffer kept, flagged unconfirmed");
        f = pmc_cap_stream_close(&c, 1);
        CHECK(f == 0 && c.buf == 1 && c.unconfirmed == 1, "Z2 second stream close (no map left): still kept");
        f = pmc_cap_close_hw(&c, 0);
        CHECK(f == 0 && c.buf == 1, "Z2 close_hw before ADSP stop: unconfirmed buffer NOT freed");
        f = pmc_cap_close_hw(&c, 1);
        CHECK(f == 1 && c.buf == 0 && c.unconfirmed == 0, "Z2 close_hw after ADSP stop: freed, flag cleared");
        c.mapped = 0; c.unconfirmed = 0; c.buf = 1;
        f = pmc_cap_close_hw(&c, 0);
        CHECK(f == 1 && c.buf == 0, "Z2 confirmed buffer: freed before ADSP stop (as 1.0.7.5)");
        f = pmc_cap_close_hw(&c, 1);
        CHECK(f == 0, "Z2 no double free after ADSP stop");
        c.mapped = 1; c.unconfirmed = 0; c.buf = 1;
        f = pmc_cap_stream_close(&c, 0);   /* FORGET path (ADSP gone) */
        CHECK(f == 0 && c.unconfirmed == 1, "Z2 FORGET with a live map: unconfirmed, kept");
        c.mapped = 0; c.unconfirmed = 0; c.buf = 1;
        f = pmc_cap_stream_close(&c, 0);
        CHECK(f == 1 && c.buf == 0, "Z2 never-mapped buffer: driver's alone, freed");
        c.mapped = 0; c.unconfirmed = 0; c.buf = 0;
        CHECK(pmc_cap_stream_close(&c, 0) == 0 && pmc_cap_close_hw(&c, 0) == 0 && pmc_cap_close_hw(&c, 1) == 0, "Z2 MicEnable=0: no buffer, nothing freed");
    }
    /* 10. 1.0.7.7 M4: ring order, READ_DONE length, position, copy, faults, format */
    {
        PMC_RING r; unsigned int p = 99, i, bad;
        pmc_ring_init(&r);
        CHECK(!pmc_ring_pop(&r, &p), "M4 ring: empty");
        pmc_ring_add(&r, 0x02);
        CHECK(!pmc_ring_pop(&r, &p), "M4 ring: slot 1 before slot 0 waits");
        pmc_ring_add(&r, 0x1D);   /* 0,2,3,4 */
        for (i = 0, bad = 0; i < 5; i++) if (!pmc_ring_pop(&r, &p) || p != i) bad++;
        CHECK(!bad && !pmc_ring_pop(&r, &p), "M4 ring: 0..4 in queue order");
        pmc_ring_add(&r, 0x21);   /* 0 and 5 together after the wrap */
        CHECK(pmc_ring_pop(&r, &p) && p == 5 && pmc_ring_pop(&r, &p) && p == 0, "M4 ring: 5 before 0 after the wrap");
        pmc_ring_add(&r, 0xFFFFFFC0u);
        CHECK(r.done == 0, "M4 ring: bits above the last slot ignored");

        CHECK(pmc_rd_len(0, 3840, 0, 3840) == 3840 && pmc_rd_len(0, 1920, 0, 3840) == 1920 && pmc_rd_len(0, 4, 0, 3840) == 4, "M4 rd_len: whole 32-bit words from offset 0");
        CHECK(pmc_rd_len(0, 0, 0, 3840) == 3840, "M4 rd_len: size 0 = full (M3 rule)");
        CHECK(pmc_rd_len(5, 3840, 0, 3840) == 0 && pmc_rd_len(0xffffffffu, 0, 0, 3840) == 0, "M4 rd_len: status != 0 = failed read");
        CHECK(pmc_rd_len(0, 3844, 0, 3840) == 0 && pmc_rd_len(0, 0xffffffffu, 0, 3840) == 0 && pmc_rd_len(0, 0xfffffffcu, 0, 3840) == 0, "M4 rd_len: size beyond the buffer = failed read");
        CHECK(pmc_rd_len(0, 3838, 0, 3840) == 0 && pmc_rd_len(0, 1, 0, 3840) == 0, "M4 rd_len: misaligned size = failed read");
        CHECK(pmc_rd_len(0, 3840, 4, 3840) == 0 && pmc_rd_len(0, 16, 2, 3840) == 0 && pmc_rd_len(0, 0, 0xfffffffcu, 3840) == 0, "M4 rd_len: any offset = failed read");
        {
            static unsigned int src[962], dst[962];
            for (i = 0; i < 962; i++) { src[i] = i * 2654435761u; dst[i] = 0xA5A5A5A5u; }
            pmc_copy32(dst + 1, src, 3840);
            for (i = 0, bad = 0; i < 960; i++) if (dst[i + 1] != src[i]) bad++;
            CHECK(!bad && dst[0] == 0xA5A5A5A5u && dst[961] == 0xA5A5A5A5u, "M4 copy32: 3840 bytes, nothing outside");
        }
        CHECK(pmc_m4_verdict(1, 0, 10) == 1 && pmc_m4_verdict(50, 1, 9000000) == 0 && pmc_m4_verdict(0, 3, 10) == 0, "M4 verdict: data = good, fault = failed");
        CHECK(pmc_m4_verdict(0, 0, 300000) == -1 && pmc_m4_verdict(0, 0, 300001) == 0 && pmc_m4_verdict(0, 0, 999999) == 0, "M4 verdict: no data for more than 300 ms = failed, shorter = no verdict");
        CHECK(PMC_RD_FRAMES * 4u <= PMC_SLOT_BYTES && PMC_CAP_SLOTS * PMC_SLOT_BYTES == 49152u, "M4 slots fit the mapped DMA buffer");

        CHECK(pmc_cap_fault(5000000, 5000000, 0) == 0 && pmc_cap_fault(6000000, 5000000, 7) == 0, "M4 fault: 1 s / 7 errors still running");
        CHECK(pmc_cap_fault(6000001, 5000000, 0) == 1 && pmc_cap_fault(5000000, 5000000, 8) == 2 && pmc_cap_fault(1, 5000000, 0) == 0, "M4 fault: stall, errors, clock behind");
        i = pmc_m4_fails(pmc_m4_fails(pmc_m4_fails(0, 0), 0), 0);
        CHECK(i == 3 && !pmc_m4_allowed(i) && pmc_m4_allowed(2) && pmc_m4_fails(2, 1) == 0, "M4 three failed captures in a row block, a good one clears");

        CHECK(pmc_m4_format_ok(1, 2, 48000, 16, 4), "M4 format: 48 kHz 16 bit stereo");
        CHECK(!pmc_m4_format_ok(1, 1, 48000, 16, 2) && !pmc_m4_format_ok(1, 2, 44100, 16, 4) && !pmc_m4_format_ok(1, 2, 48000, 24, 6) && !pmc_m4_format_ok(0, 2, 48000, 16, 4), "M4 format: mono, 44.1, 24 bit, non-PCM refused");
    }
    /* 11. M4 stream: 20 ms buffers with jitter and bursts, a client polling the position must read every sample once, in
     * order, and never data that is not written yet; a pause in the middle; ring sizes of AllocateAudioBuffer */
    {
        static const unsigned int sizes[3] = { 16384, 20480, 65536 };
        static unsigned char mem[65536 + 64];
        static short x[PMC_RD_FRAMES * 2];
        unsigned int si, ch, f;
        for (si = 0; si < 3; si++) for (ch = 1; ch <= 2; ch++) {
            PMC_POS pos; unsigned int size = sizes[si], off = 0, seed = 12345u + si, bad = 0, back = 0, ahead = 0, guard = 0, k;
            unsigned long long now = 777777, next_in = now + 20000, rd = 0, prev = 0, in = 0;
            memset(mem, 0, sizeof(mem)); memset(mem + size, 0xA5, 64);
            pmc_pos_reset(&pos);
            for (k = 0; k < 40000; k++) {
                unsigned long long q;
                now += 500;
                if (now >= next_in) {
                    unsigned int burst = 1;
                    seed = seed * 1103515245u + 12345u;
                    if (((seed >> 16) % 50u) == 0u) burst = 3;         /* late poll: several buffers at once */
                    while (burst--) {
                        for (f = 0; f < PMC_RD_FRAMES; f++) {
                            x[f * ch] = (short)((in + f) & 0x7fff);
                            if (ch == 2) x[f * 2 + 1] = (short)~x[f * 2];
                        }
                        off = pmc_cap_put(mem, size, off, x, PMC_RD_FRAMES, ch);
                        in += PMC_RD_FRAMES;
                        pmc_pos_arrive(&pos, PMC_RD_FRAMES * PMC_OUT_FRAME, now);
                        next_in += 20000;
                    }
                    next_in = (next_in > now ? next_in : now) + ((seed >> 20) % 9u) * 500u - 2000u;
                }
                if (k == 20000) {   /* pause + resume without STOP: the write offset goes on from total */
                    pmc_pos_freeze(&pos);
                    if (off != (unsigned int)(pos.total % size)) bad++;
                    now += 3000000; next_in = now + 20000;
                }
                q = pmc_pos_get(&pos, now);
                if (q < prev) back++;
                if (q > pos.total || (q & 3)) ahead++;
                prev = q;
                if (pos.total - rd > size) { bad++; rd = q; }           /* overrun in the simulation itself */
                for (; rd < q; rd += 4) {
                    const short *s = (const short *)(mem + rd % size);
                    short want = (short)((rd / 4) & 0x7fff);
                    if (s[0] != want || s[1] != (ch == 2 ? (short)~want : want)) bad++;
                }
            }
            for (f = 0; f < 64; f++) if (mem[size + f] != 0xA5) guard++;
            printf("     M4 sim ring=%u ch=%u frames=%u bad=%u back=%u ahead=%u\n", size, ch, (unsigned int)in, bad, back, ahead);
            CHECK(in > 400000 && bad == 0 && back == 0 && ahead == 0 && guard == 0, "M4 sim: every frame once, in order, never ahead, never back, inside the ring");
        }
    }
    /* 12. 1.0.7.7: ASM map unanswered (M4): flagged unconfirmed without a map -> kept in both teardown steps before the stop */
    {
        PMC_CAP c;
        c.mapped = 0; c.unconfirmed = 1; c.buf = 1;
        CHECK(pmc_cap_stream_close(&c, 0) == 0 && pmc_cap_close_hw(&c, 0) == 0 && c.buf == 1, "M4 map unanswered: buffer kept while the ADSP runs");
        CHECK(pmc_cap_close_hw(&c, 1) == 1 && c.buf == 0, "M4 map unanswered: freed after the ADSP stop");
    }
    printf("%s: %d failure(s)\n", g_fail ? "FAIL" : "PASS", g_fail);
    return g_fail;
}
