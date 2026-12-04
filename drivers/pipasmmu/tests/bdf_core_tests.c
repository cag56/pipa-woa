/* bdf_core_tests.c -- host model of GCC + PARF for the BDF->SID table. A PARF access without power and clocks is a violation (= a hang). */
#include <stdio.h>
#include <string.h>
#include "bdf_core.h"
static sm_u32 tab[256], cfg, ltssm, gdscr, bcr, vote, cb[4], wlog[2048][2];        /* cb: cfg_ahb aux slv_axi mstr_axi */
static int viol, fails, checks, nw, nr, ncrit, in_crit, steps_crit, nstep, fault, fidx, sticky, die_at, gate_after, stlog[16], gccn, savedflag, gcc_die, save_fail, save_hw, saves;
static struct bdf_rec r;
static void bad(const char *w, sm_u32 o) { viol++; printf("  !!! %s %05x\n", w, o); }
static int powered(void) { int i; if (!(gdscr >> 31) || (gdscr & 1) || (bcr & 1)) return 0; for (i = 0; i < 4; i++) if (cb[i] >> 31) return 0; return 1; }
static sm_u32 gcc(void *c, sm_u32 o)
{
    (void)c; gccn++;
    if (gcc_die && gccn == gcc_die) gdscr &= 0x7FFFFFFF;
    switch (o) { case 0x6B004: return gdscr; case 0x6B000: return bcr; case 0x52008: return vote; case 0x6B024: return cb[0]; case 0x6B028: return cb[1]; case 0x6B014: return cb[2]; case 0x6B01C: return cb[3]; }
    bad("GCC read", o); return 0;
}
static sm_u32 rd(void *c, sm_u32 o)
{
    (void)c; nr++;
    if (!powered()) bad("PARF read without clocks", o);
    if (o == 0x1B0) return ltssm;
    if ((ltssm & 0x13F) != 0x111) bad("PARF table access without a link", o);
    if (o == 0x2C00) return cfg;
    if (o >= 0x2000 && o < 0x2400 && !(o & 3)) return tab[(o - 0x2000) / 4];
    bad("PARF read", o); return 0;
}
static void wrt(void *c, sm_u32 o, sm_u32 v)
{
    sm_u32 i = (o - 0x2000) / 4; (void)c;
    if (!powered()) bad("PARF write without clocks", o);
    if (!in_crit) bad("write outside crit", o);
    if (o < 0x2000 || o >= 0x2400 || (o & 3)) { bad("write outside the table", o); return; }
    if (nw < 2048) { wlog[nw][0] = i; wlog[nw][1] = v; } nw++;
    if (fault == 1 && (int)i == fidx && v == (i == 0x15 ? 0x01000100u : 0u)) v ^= 0x100;      /* a new value is altered */
    if (fault == 2 && (int)i == fidx && nw > 1) return;                                       /* the entry ignores writes */
    if (fault == 4 && nw == 257) cfg |= 1;
    if (sticky && nw > 257 && i == 7) return;                                                 /* the rollback does not stick */
    if (fault == 3 && nw == die_at) { tab[i] = v; cb[1] |= 0x80000000; return; }              /* aux clock dies */
    tab[i] = v;
}
static void step(void *c, sm_u32 s) { (void)c; if (in_crit) steps_crit++; if (nstep < 16) stlog[nstep] = (int)s; nstep++;
    if (gate_after == (int)s) cb[2] |= 0x80000000; if (gate_after == 100 + (int)s) tab[9] ^= 4; if (gate_after == 200 + (int)s) cfg ^= 2; if (gate_after == 300 + (int)s) ltssm = 0x103; }
static int save(void *c) { (void)c; saves++; if (in_crit || nw) bad("save too late", 0); if (save_fail) return 0; savedflag = r.dumped; if (save_hw) cb[save_hw == 1 ? 0 : 2] |= 2; return 1; }
static void crit(void *c, int e) { (void)c; in_crit = e; if (e) { ncrit++; if (!savedflag) bad("crit before the old values were saved", 0); } }
static const struct bdf_io iow = {0, gcc, rd, wrt, step, save, crit}, ior = {0, gcc, rd, 0, step, save, crit};
static void reset(int kind)
{
    int i;
    for (i = 0; i < 256; i++) tab[i] = kind == 2 ? 0x5A000000u + i * 0x10101u : 0;
    if (kind == 1) tab[0x15] = 0x01000100;
    if (kind == 3) tab[0x15] = 0x01000200;
    cfg = 0; ltssm = 0x111; gdscr = 0x80000000; bcr = 0; vote = 0xF; for (i = 0; i < 4; i++) cb[i] = 0x20000000;
    nw = nr = ncrit = in_crit = steps_crit = nstep = fault = fidx = sticky = die_at = gate_after = gccn = savedflag = gcc_die = save_fail = save_hw = saves = 0;
}
static void check(const char *n, int ok) { checks++; if (!ok) fails++; printf("%s %s  -- verdict %s write %s\n", ok ? "ok  " : "FAIL", n, bdf_name(r.verdict), bdf_name(r.wres)); }
static void gate(const char *n, sm_u32 want, int parf)      /* read and write runs refuse, PARF touched at most `parf` times */
{
    sm_u32 e = bdf_read(&iow, &r), w; int v = nr; w = bdf_write(&iow, &r);
    check(n, e == want && w == want && nw == 0 && v == parf && nr == parf && !ncrit && bdf_not_tried(&r));
}
int main(void)
{
    int i, ok; sm_u32 save[256], e, o, n;
    puts("== BDF->SID table: gates");
    reset(0); gdscr = 0; gate("T1 GDSC off", BD_E_GDSC, 0);
    reset(0); gdscr = 0x80000001; gate("T2 GDSC collapsing", BD_E_GDSC, 0);
    reset(0); gdscr = ~0u; gate("T3 GDSCR all ones", BD_E_GDSC, 0);
    reset(0); bcr = 1; gate("T4 controller in reset", BD_E_GDSC, 0);
    for (i = 0; i < 4; i++) {
        char t[64];
        reset(0); cb[i] = 0x80000001; sprintf(t, "T5.%d clock off", i); gate(t, BD_E_CLK, 0);
        reset(0); cb[i] = 0x80000003; sprintf(t, "T6.%d clock off, HW_CTL does not count", i); gate(t, BD_E_CLK, 0);
        reset(0); cb[i] = 0xA0000001; sprintf(t, "T7.%d clock off, FSM on does not count", i); gate(t, BD_E_CLK, 0);
        reset(0); vote = 0xF & ~(1u << (i == 0 ? 2 : i == 1 ? 3 : i == 2 ? 0 : 1)); sprintf(t, "T8.%d running, but nobody votes", i); gate(t, BD_E_CLK, 0);
        cb[i] |= 1; bdf_read(&iow, &r); sprintf(t, "T9.%d own enable bit instead of the vote", i); check(t, r.verdict == BD_V_ZERO);
    }
    reset(0); vote = ~0u; gate("T10 vote register all ones", BD_E_CLK, 0);
    reset(0); ltssm = 0x100; gate("T11 link not up: only LTSSM was read", BD_E_LINK, 1);
    reset(0); ltssm = 0x011; gate("T12 LTSSM not enabled", BD_E_LINK, 1);
    reset(0); ltssm = 0x114; gate("T13 L1 is not L0", BD_E_LINK, 1);
    reset(0); ltssm = ~0u; gate("T14 LTSSM all ones", BD_E_LINK, 1);
    reset(0); gate_after = BD_ST_LTSSM; gate("T15 clock lost during the breadcrumb 11", BD_E_CLK, 0);
    reset(0); gate_after = BD_ST_TABLE; gate("T16 clock lost during the breadcrumb 12", BD_E_CLK, 1);
    puts("== read");
    reset(1); e = bdf_read(&ior, &r); check("U1 wanted table", e == SM_OK && r.nonzero == 1 && r.dumped && nw == 0 && nstep == 3);
    reset(0); e = bdf_read(&ior, &r); check("U2 all zero", e == BD_V_ZERO && r.nonzero == 0);
    reset(2); e = bdf_read(&ior, &r); check("U3 garbage", e == BD_V_OTHER && r.nonzero == 256 && !memcmp(r.tab, tab, 1024));
    reset(3); e = bdf_read(&ior, &r); check("U4 wrong SID in [0x15]", e == BD_V_OTHER);
    reset(1); tab[0] = 1; e = bdf_read(&ior, &r); check("U5 one more entry", e == BD_V_OTHER);
    reset(1); tab[255] = 1; e = bdf_read(&ior, &r); check("U6 the last entry counts", e == BD_V_OTHER);
    reset(1); cfg = 1; e = bdf_read(&ior, &r); check("U7 BYPASS set, table dumped", e == BD_E_BYPASS && r.dumped && r.cfg == 1);
    reset(1); cfg = ~0u; e = bdf_read(&ior, &r); check("U8 CFG all ones", e == BD_E_ONES);
    reset(1); tab[200] = ~0u; e = bdf_read(&ior, &r); check("U9 an entry reads all ones", e == BD_E_ONES && !r.dumped);
    reset(0); bdf_read(&ior, &r); savedflag = 1; e = bdf_write(&ior, &r); check("U10 io without wr: nothing can be written", nw == 0 && r.nwrites == 0 && r.wblocked && e != SM_OK && !bdf_not_tried(&r));
    puts("== write");
    reset(1); bdf_read(&iow, &r); e = bdf_write(&iow, &r); check("W1 already wanted: nothing written", e == SM_OK && nw == 0 && !ncrit && bdf_not_tried(&r));
    reset(0); cfg = 1; bdf_read(&iow, &r); e = bdf_write(&iow, &r); check("W2 BYPASS: refused, CFG not cleared", e == BD_E_BYPASS && nw == 0 && cfg == 1 && bdf_not_tried(&r));
    reset(0); tab[3] = ~0u; bdf_read(&iow, &r); e = bdf_write(&iow, &r); check("W3 all ones: refused", e == BD_E_ONES && nw == 0);
    for (i = 0; i < 3; i++) {
        char t[64]; int kind = i == 0 ? 0 : i + 1;
        reset(kind); bdf_read(&iow, &r); e = bdf_write(&iow, &r); ok = e == SM_OK && nw == 257 && r.backed && !r.rolled && !steps_crit && !in_crit && !bdf_not_tried(&r);
        for (n = 0; n < 256; n++) ok &= tab[n] == (n == 0x15 ? 0x01000100u : 0u) && wlog[n][0] == n && wlog[n][1] == 0 && r.back[n] == tab[n];
        sprintf(t, "W4.%d written: 256 zeros, then [0x15]", i); check(t, ok && wlog[256][0] == 0x15 && wlog[256][1] == 0x01000100 && cfg == 0);
    }
    for (i = 0; i < 4; i++) {
        char t[64]; static const int x[4] = {0, 0x15, 100, 255};
        reset(2); memcpy(save, tab, 1024); fault = 1; fidx = x[i]; bdf_read(&iow, &r); e = bdf_write(&iow, &r);
        sprintf(t, "W5.%d entry %d reads back wrong: rolled back", i, x[i]); check(t, e == BD_W_FAIL && r.rolled && !r.notrestored && !memcmp(save, tab, 1024) && (int)r.bad_idx == x[i] && nw == 513);
        reset(2); memcpy(save, tab, 1024); fault = 2; fidx = x[i]; bdf_read(&iow, &r); e = bdf_write(&iow, &r);
        if (i) { sprintf(t, "W6.%d entry %d ignores writes: rolled back", i, x[i]); check(t, e == BD_W_FAIL && r.rolled && !r.notrestored && !memcmp(save, tab, 1024)); }
    }
    reset(2); fault = 1; fidx = 100; sticky = 1; bdf_read(&iow, &r); e = bdf_write(&iow, &r); check("W7 rollback does not stick: NotRestored", e == BD_W_NOTRESTORED && r.notrestored == 1);
    reset(2); fault = 3; die_at = 257; bdf_read(&iow, &r); e = bdf_write(&iow, &r); check("W8 clock dies at the end of the write: PARF left alone, NotRestored", e == BD_W_NOTRESTORED && r.notrestored == 257 && nw == 257);
    reset(2); fault = 4; bdf_read(&iow, &r); e = bdf_write(&iow, &r); check("W9 CFG changes during the write: rolled back", e == BD_W_FAIL && r.rolled && !r.notrestored && tab[5] == r.tab[5]);
    reset(2); gate_after = 100 + BD_ST_WRITE; bdf_read(&iow, &r); e = bdf_write(&iow, &r); check("W10 table changes before the write: nothing written", e == BD_W_MOVED && nw == 0 && bdf_not_tried(&r));
    reset(2); gate_after = 200 + BD_ST_WRITE; bdf_read(&iow, &r); e = bdf_write(&iow, &r); check("W11 CFG changes before the write: nothing written", e == BD_W_MOVED && nw == 0);
    reset(2); gate_after = 300 + BD_ST_WRITE; bdf_read(&iow, &r); e = bdf_write(&iow, &r); check("W12 link lost before the write", e == BD_E_LINK && nw == 0);
    reset(2); gate_after = BD_ST_WRITE; bdf_read(&iow, &r); e = bdf_write(&iow, &r); check("W13 clock lost before the write", e == BD_E_CLK && nw == 0);
    /* GCC reads: 3 gates of 7 in bdf_read, 1 in apply, then after the write, rollback start, rollback end */
    reset(2); fault = 1; fidx = 3; gcc_die = 36; bdf_read(&iow, &r); e = bdf_write(&iow, &r); check("W14 power lost before the rollback", e == BD_W_NOTRESTORED && nw == 257);
    reset(2); fault = 1; fidx = 3; gcc_die = 43; bdf_read(&iow, &r); e = bdf_write(&iow, &r); check("W15 power lost before the rollback readback", e == BD_W_NOTRESTORED && nw == 513);
    reset(2); save_fail = 1; bdf_read(&iow, &r); e = bdf_write(&iow, &r); check("W16 the old values cannot be saved: nothing written, attempt kept", e == BD_E_NOSAVE && saves == 1 && nw == 0 && !ncrit && bdf_not_tried(&r));
    for (i = 0; i < 4; i++) {
        char t[80]; int strict = i == 0 || i == 2;         /* cfg_ahb aux slv_axi mstr_axi */
        reset(2); cb[i] |= 2; bdf_read(&iow, &r); e = bdf_write(&iow, &r);
        sprintf(t, "W17.%d HW_CTL with a running clock: %s", i, strict ? "refused, not even saved" : "allowed"); check(t, strict ? e == BD_E_HWCTL && !saves && !nw && !ncrit && bdf_not_tried(&r) : e == SM_OK && nw == 257);
        reset(2); cb[i] |= 2; check("W17 read is still possible", bdf_read(&ior, &r) == BD_V_OTHER);
    }
    for (i = 1; i < 3; i++) { reset(2); save_hw = i; bdf_read(&iow, &r); e = bdf_write(&iow, &r); check("W18 HW_CTL appears after the saving: nothing written", e == BD_E_HWCTL && nw == 0 && bdf_not_tried(&r)); }
    reset(1); cb[0] |= 2; bdf_read(&iow, &r); e = bdf_write(&iow, &r); check("W19 already wanted with HW_CTL: OK, nothing written", e == SM_OK && nw == 0 && !saves);
    puts("== whitelist");
    reset(2); bdf_read(&iow, &r);
    for (o = 0, ok = 1; o < BDF_PARF_SIZE; o++) { int in = o >= 0x2000 && o <= 0x23FC && !(o & 3); if (bdf_wr_ok(&r, o, 0) != in) ok = 0; if (!in && bdf_wr_ok(&r, o, 0x01000100)) ok = 0; }
    check("X1 only the 256 entries", ok && !bdf_wr_ok(&r, 0x2C00, 0) && !bdf_wr_ok(&r, 0xFFFFE000u, 0));
    check("X2 values", bdf_wr_ok(&r, 0x2054, 0x01000100) && !bdf_wr_ok(&r, 0x2050, 0x01000100) && bdf_wr_ok(&r, 0x2050, r.tab[0x14]) && !bdf_wr_ok(&r, 0x2050, r.tab[0x15]));
    r.dumped = 0; check("X3 nothing without saved values", !bdf_wr_ok(&r, 0x2000, 0));
    printf("SUMMARY: %d checks, %d FAILED, %d invariant violations\n", checks, fails, viol);
    return fails || viol;
}
