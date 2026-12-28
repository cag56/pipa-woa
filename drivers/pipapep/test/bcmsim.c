// SPDX-License-Identifier: MIT
/*
 * bcmsim.c -- host test of the module DDR/BCM (pepbcm.h, pipapep 3.0.0.33). Not part of the driver build.
 * Run: cc -std=gnu99 -Wall -Wextra -Werror -Wno-unused-function -fsanitize=address,undefined -o bcmsim bcmsim.c && ./bcmsim
 *
 *  1. off: BcmModeOn only for 1/2; BcmGlbSys/BcmGlbEpoch with On = 0 change not a single byte.
 *  2. the formula x/y/word against an independent model of Linux bcm-voter.c (several unit/width) and an example for MC0 counted by hand.
 *  3. VCD order and commit.
 *  4. whitelist: every offset -- writes only TCS1 (CTRL, CMDEN, MSGID/ADDR/DATA 0..3) and IRQ_CLEAR = 0x2; cmd-db -- reads only.
 *  5. dry (Live 0, BcmMode 1): 0 calls of Wr, the plan only from the whitelist, "current votes" found in TCS2 (reads only).
 *  6. live write (BcmMode 2): every write in TCS1 / IRQ_CLEAR 0x2; votes in the model = words of the level; no write to TCS0/2/3.
 *  7. way back: readback fails in the second group => the first group returns to its former words; latch; no writes afterwards.
 *  8. time-out => no way back, TCS1 is not touched any more. 9. TCS1 busy => 0 writes. 10. TSENS cap 75/80 C, Fault, hysteresis.
 *  11. fail-closed cmd-db: no name / unit 0 / width 0 / slave / equal addresses.
 *  3.0.0.36: 12. V1 merging with the votes of UEFI (max x/y, ACV OR), arming gates (NOCUR/NoCurOk/CURBAD/HIGH/NOIRQ/WAITC/
 *  T1BUSY); 13. V2 IRQ_ENABLE b1 = 0 => 0 writes (dry has a plan); 14. V6 WAITC != 0 => 0 writes; 15. V7 MSGID with RESP_REQ on every
 *  command; 16. V3 rewrite after 0x28; 17. V4 retreat to floor (once, not after DEAD, not without transactions of ours); a time-out in a way back
 *  => X.Dead; 18. V5 way back of the first Apply -- to the merged floor (not below UEFI); 19. limits of values of the whitelist.
 *  3.0.0.37: 20. the real cmd-db records of pipa from boot 8 (ACV: unit 1, width 0, vcd 11): dry -- DbOk/RscOk/PlanOk, 33 planned
 *  writes, words, 0 calls of Wr; width 0 in SH4/SH0/MC0, width != 0 or unit 0 in ACV, a foreign name => refusal and ErrVal; the gates as before.
 *  3.0.0.38 (H3): 21. the gates want a valid ENABLED vote of all four BCMs in ACTIVE TCS0/1; NoCurOk bypasses only MC0/ACV;
 *  CurAct is at the end of BCM_X (offsets 0..187 are the same).
 */
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include "../pepbcm.h"

static int gChecks, gFail;
#define CHECK(cond, ...) do { gChecks++; if (!(cond)) { gFail++; printf("FAIL %s:%d: ", __FILE__, __LINE__); \
    printf(__VA_ARGS__); printf("\n"); } } while (0)

/* ---------------- model of the hardware ---------------- */
static unsigned char gDb[BCM_CMDDB_BYTES];
static unsigned int  gR[BCM_RSC_RD_BYTES / 4];       /* RSC 0x18220000.. */
static unsigned int  gWrN, gRdN, gTrigN;
static unsigned int  gWrLog[4096][2];
static unsigned int  gVote[8][2];                     /* address -> last DATA the "hardware" accepted */
static unsigned int  gVoteN;
static unsigned int  gBadRbOff, gBadRbAtTrig;         /* the readback of this offset lies once there were gBadRbAtTrig triggers */
static int           gNoCompl, gUseIrq = 1, gLied;
static unsigned int  gNoComplAt;                      /* 3.0.0.36: the trigger with this number (and later ones) never ends; 0 -- off */

static void Vote(unsigned int a, unsigned int d)
{
    unsigned int i;
    for (i = 0; i < gVoteN; i++) if (gVote[i][0] == a) { gVote[i][1] = d; return; }
    gVote[gVoteN][0] = a;
    gVote[gVoteN][1] = d;
    gVoteN++;
}

static unsigned int VoteOf(unsigned int a)
{
    unsigned int i;
    for (i = 0; i < gVoteN; i++) if (gVote[i][0] == a) return gVote[i][1];
    return 0xDEADu;
}

static int MRd(void *c, unsigned int w, unsigned int off, unsigned int *v)
{
    (void)c;
    gRdN++;
    if (w == BCM_W_CMDDB) {
        if (off + 4 > sizeof(gDb)) return 0;
        *v = (unsigned int)gDb[off] | ((unsigned int)gDb[off + 1] << 8) | ((unsigned int)gDb[off + 2] << 16) | ((unsigned int)gDb[off + 3] << 24);
        return 1;
    }
    if (w != BCM_W_RSC || off >= sizeof(gR)) return 0;
    *v = gR[off / 4];
    if (gBadRbOff != 0 && off == gBadRbOff && gTrigN >= gBadRbAtTrig) { *v ^= 0x5A5Au; gLied = 1; }   /* until the next write to this offset */
    return 1;
}

static int MWr(void *c, unsigned int w, unsigned int off, unsigned int v)
{
    unsigned int j;
    (void)c;
    if (gWrN < 4096) { gWrLog[gWrN][0] = (w << 28) | off; gWrLog[gWrN][1] = v; }
    gWrN++;
    if (w != BCM_W_RSC || off >= sizeof(gR)) return 0;
    if (off == gBadRbOff && gLied) gBadRbOff = 0;
    if (off == BCM_R_IRQ_CLR) { gR[BCM_R_IRQ_ST / 4] &= ~v; return 1; }
    gR[off / 4] = v;
    if (off == BCM_T1 + BCM_T_CTRL && (v & BCM_CTRL_TRIG) != 0) {
        gTrigN++;
        if (gNoCompl || (gNoComplAt != 0 && gTrigN >= gNoComplAt)) { gR[(BCM_T1 + BCM_T_STATUS) / 4] = 0; return 1; }
        for (j = 0; j < 16; j++) {
            if ((gR[(BCM_T1 + BCM_T_CMDEN) / 4] & (1u << j)) == 0) continue;
            Vote(gR[(BCM_T1 + BCM_C_ADDR(j)) / 4], gR[(BCM_T1 + BCM_C_DATA(j)) / 4]);
            gR[(BCM_T1 + BCM_C_CMDST(j)) / 4] = BCM_CMDST_COMPL | (1u << 8);
        }
        if (gUseIrq) gR[BCM_R_IRQ_ST / 4] |= BCM_IRQ_BIT;
    }
    return 1;
}

static void MWait(void *c, unsigned int us) { (void)c; (void)us; }

static const BCM_IO kIo = { 0, MRd, MWr, MWait };

static void Put16(unsigned char *p, unsigned int v) { p[0] = (unsigned char)v; p[1] = (unsigned char)(v >> 8); }
static void Put32(unsigned char *p, unsigned int v) { Put16(p, v & 0xFFFF); Put16(p + 2, v >> 16); }

static const unsigned int kAddr[4] = { 0x5000Cu, 0x50004u, 0x50000u, 0x5007Cu };   /* SH4 SH0 MC0 ACV */
static unsigned int kUnit[4] = { 1000000u, 1000000u, 1000000u, 1000000u };
static unsigned int kWidth[4] = { 16u, 4u, 4u, 0u };                      /* ACV is a mask: width 0, as in the cmd-db of pipa (3.0.0.37) */
static unsigned int kVcd[4] = { 1u, 1u, 0u, 0u };

#define DBF_NO_MC0  1u
#define DBF_UNIT0   2u
#define DBF_WIDTH0  4u
#define DBF_SAMEA   8u
#define DBF_AUX4    16u
/* cmd-db: one BCM header (slv 5) with 4 records + an ARC header (a foreign record) */
static void BuildDb(unsigned int f)
{
    static const char *nm[4] = { "SH4", "SH0", "MC0", "ACV" };
    unsigned int i, n = 0, aux = 6 * 24;
    memset(gDb, 0, sizeof(gDb));
    Put32(gDb, 0x00010000u);
    gDb[4] = 0xDB; gDb[5] = 0x30; gDb[6] = 0x03; gDb[7] = 0x0C;
    for (i = 0; i < 4; i++) {
        unsigned char *e;
        if (i == BCM_I_MC0 && (f & DBF_NO_MC0)) continue;
        e = gDb + 144 + 24 * n;
        memset(e, 0, 24);
        memcpy(e, nm[i], 3);
        Put32(e + 16, (i == BCM_I_SH0 && (f & DBF_SAMEA)) ? kAddr[BCM_I_SH4] : kAddr[i]);
        Put16(e + 20, (f & DBF_AUX4) ? 4u : 8u);
        Put16(e + 22, 8u * i);
        e = gDb + 144 + aux + 8u * i;
        Put32(e, (i == BCM_I_MC0 && (f & DBF_UNIT0)) ? 0u : kUnit[i]);
        Put16(e + 4, (i == BCM_I_SH4 && (f & DBF_WIDTH0)) ? 0u : kWidth[i]);
        e[6] = (unsigned char)kVcd[i];
        n++;
    }
    Put16(gDb + 8, 5); Put16(gDb + 10, 0); Put16(gDb + 12, aux); Put16(gDb + 14, n);
}

/* RSC: DRV_ID major 2, CFG: DRV2 9 TCS, 16 commands; all TCS idle; TCS2 (SLEEP) holds an old vote of MC0 */
static void BuildRsc(void)
{
    unsigned int t;
    memset(gR, 0, sizeof(gR));
    gR[BCM_R_ID / 4] = 0x00020100u;
    gR[BCM_R_CFG / 4] = (16u << 27) | (9u << 12) | (2u << 6) | 2u;
    for (t = 0; t < BCM_TCS_RDMAX; t++) gR[BCM_TR(t, BCM_T_STATUS) / 4] = 1u;
    gR[BCM_R_IRQ_EN / 4] = 0x3u;                           /* 3.0.0.36 V2: UEFI enabled the IRQs of TCS0 and TCS1 (condition for arming) */
    gR[BCM_TR(2, BCM_C_ADDR(3)) / 4] = kAddr[BCM_I_MC0];
    gR[BCM_TR(2, BCM_C_DATA(3)) / 4] = 0x60001111u;
    gR[BCM_TR(0, BCM_C_ADDR(0)) / 4] = 0x30010u;           /* a foreign (ARC) vote in TCS0 */
}

static void World(unsigned int dbf)
{
    BuildDb(dbf);
    BuildRsc();
    gWrN = gRdN = gTrigN = gVoteN = 0;
    gBadRbOff = gBadRbAtTrig = 0;
    gLied = 0;
    gNoCompl = 0;
    gNoComplAt = 0;
    gUseIrq = 1;
}

static unsigned int gHdr[36];
static RPDB_REC gRec[RPDB_REC_MAX];

static int Prep(BCM_ST *s, unsigned int Live)
{
    BcmInit(s, &kIo, Live);
    return BcmDbScan(s, gHdr, gRec) && BcmRscCheck(s) && BcmReadState(s) && BcmPlan(s);
}

/* ---------------- independent model of Linux (bcm_aggregate / bcm_aggregate_mask / tcs_cmd_gen) ---------------- */
static unsigned long long LDiv(unsigned long long n, unsigned long long b) { if (n && n < b) return 1; return n / b; }
static unsigned int LWord(int bcm, unsigned long long ab, unsigned long long ib, unsigned int unit, unsigned int width, int commit)
{
    static const unsigned int bw[4] = { 32, 16, 4, 4 }, ch[4] = { 2, 4, 4, 4 };
    unsigned long long x, y;
    int valid;
    if (bcm == 3) {                                          /* ACV: enable_mask BIT(3), keepalive false */
        x = 0;
        y = (ab || ib) ? 8 : 0;
    } else {
        unsigned long long avg = LDiv(ab * width, (unsigned long long)bw[bcm] * ch[bcm]);
        unsigned long long pk = LDiv(ib * width, bw[bcm]);
        x = LDiv(avg * 1000, unit);
        y = LDiv(pk * 1000, unit);
        if ((bcm == 1 || bcm == 2) && x == 0 && y == 0) x = y = 1;
    }
    valid = !(x == 0 && y == 0);
    if (x > 0x3FFF) x = 0x3FFF;
    if (y > 0x3FFF) y = 0x3FFF;
    return ((unsigned int)commit << 30) | ((unsigned int)valid << 29) | ((unsigned int)x << 14) | (unsigned int)y;
}

static int OnlyTcs1Writes(void)
{
    unsigned int i;
    for (i = 0; i < gWrN && i < 4096; i++) {
        unsigned int w = gWrLog[i][0] >> 28, off = gWrLog[i][0] & 0xFFFFFFF, v = gWrLog[i][1];
        if (w != BCM_W_RSC) return 0;
        if (off == BCM_R_IRQ_CLR) { if (v != BCM_IRQ_BIT) return 0; continue; }
        if (off < BCM_T1 || off >= BCM_T1 + BCM_TCS_STRIDE) return 0;   /* TCS0 (0xD00..0xF9F), TCS2+ (>= 0x1240) */
    }
    return 1;
}

static void TestOff(void)
{
    BCM_GLB g, z;
    unsigned int raws[] = { 0, 3, 4, 0xFFFFFFFFu, 0x101u, 0x80000001u }, i;
    for (i = 0; i < sizeof(raws) / sizeof(raws[0]); i++) CHECK(!BcmModeOn(raws[i]), "raw 0x%x must be off", raws[i]);
    CHECK(BcmModeOn(1) && BcmModeOn(2), "1/2 must be on");
    memset(&g, 0, sizeof(g));
    memset(&z, 0, sizeof(z));
    for (i = 0; i < 100; i++) { BcmGlbSys(&g, i & 1); BcmGlbEpoch(&g, i & 1); }
    CHECK(memcmp(&g, &z, sizeof(g)) == 0, "off: BCM_GLB changed");
    g.On = 1;
    BcmGlbSys(&g, 1); BcmGlbEpoch(&g, 1);
    CHECK(g.Sys == 1 && g.Epoch == 1 && g.SysN == 1 && g.EpochN == 1, "on: flags");
    BcmGlbSys(&g, 0); BcmGlbEpoch(&g, 0);
    CHECK(g.Sys == 0 && g.Epoch == 0 && g.SysN == 2 && g.EpochN == 2, "on: flags clear");
}

static void TestFormula(void)
{
    static const unsigned int units[] = { 1000u, 4096u, 1000000u, 2000000u, 0x7FFFFFFFu }, widths[] = { 1u, 4u, 16u, 32u };
    unsigned int ui, wi, l, k;
    unsigned long long x, y;
    for (ui = 0; ui < 5; ui++) for (wi = 0; wi < 4; wi++) for (l = 0; l < BCM_LVL_N; l++) for (k = 0; k < BCM_N; k++) {
        unsigned int c;
        BcmVote(k, gBcmAb[l], gBcmIb[l], units[ui], widths[wi], &x, &y);
        for (c = 0; c < 2; c++) {
            unsigned int a = BcmWord(c, x, y), b = LWord((int)k, gBcmAb[l], gBcmIb[l], units[ui], widths[wi], (int)c);
            CHECK(a == b, "formula bcm %u lvl %u unit %u width %u commit %u: 0x%08x != linux 0x%08x", k, l, units[ui], widths[wi], c, a, b);
        }
    }
    /* example by hand: MC0, W 4, unit 1e6 => normal x 600, y 8368; floor y 4068; perf x 1059, y 10944 */
    BcmVote(BCM_I_MC0, gBcmAb[1], gBcmIb[1], 1000000u, 4u, &x, &y);
    CHECK(x == 600 && y == 8368, "MC0 normal x %llu y %llu", x, y);
    BcmVote(BCM_I_MC0, gBcmAb[0], gBcmIb[0], 1000000u, 4u, &x, &y);
    CHECK(x == 600 && y == 4068, "MC0 floor x %llu y %llu", x, y);
    BcmVote(BCM_I_MC0, gBcmAb[2], gBcmIb[2], 1000000u, 4u, &x, &y);
    CHECK(x == 1059 && y == 10944, "MC0 perf x %llu y %llu", x, y);
    CHECK(BcmWord(1, 600, 8368) == ((1u << 30) | (1u << 29) | (600u << 14) | 8368u), "word layout");
    CHECK(BcmWord(0, 0x10000, 0x10000) == ((1u << 29) | (0x3FFFu << 14) | 0x3FFFu), "clamp");
    CHECK(BcmWord(0, 0, 0) == 0, "valid 0 on zero vote");
    BcmVote(BCM_I_ACV, gBcmAb[0], gBcmIb[0], 1u, 1u, &x, &y);
    CHECK(x == 0 && y == 8, "ACV one-hot");
    BcmVote(BCM_I_MC0, 0, 0, 1000000u, 4u, &x, &y);
    CHECK(x == 1 && y == 1, "keepalive MC0");
    BcmVote(BCM_I_SH4, 0, 0, 1000000u, 4u, &x, &y);
    CHECK(x == 0 && y == 0, "SH4 no keepalive");
}

static void TestPlan(void)
{
    BCM_ST s;
    World(0);
    CHECK(Prep(&s, 0), "prep");
    /* vcd: MC0 0, ACV 0, SH4 1, SH0 1 => order MC0, ACV, SH4, SH0; commit ACV and SH0 */
    CHECK(s.P.Order[0] == BCM_I_MC0 && s.P.Order[1] == BCM_I_ACV && s.P.Order[2] == BCM_I_SH4 && s.P.Order[3] == BCM_I_SH0,
          "order %u %u %u %u", s.P.Order[0], s.P.Order[1], s.P.Order[2], s.P.Order[3]);
    CHECK(s.P.Commit[BCM_I_ACV] == 1 && s.P.Commit[BCM_I_SH0] == 1 && s.P.Commit[BCM_I_MC0] == 0 && s.P.Commit[BCM_I_SH4] == 0, "commit");
    CHECK(s.P.Word[1][BCM_I_MC0] == LWord(2, 2400000, 8368000, 1000000, 4, 0), "plan word MC0");
    CHECK(s.P.Lkg[BCM_I_MC0] == s.X.MWord[0][BCM_I_MC0] && s.P.LkgKnown == 0, "lkg = merged floor");
    /* V1: the old vote of MC0 in TCS2 = 0x60001111 (x 0, y 0x1111 = 4369) > floor y 4068 => floor is raised, normal (8368) is not */
    CHECK((s.X.MWord[0][BCM_I_MC0] & 0x3FFFu) == 0x1111u && ((s.X.MWord[0][BCM_I_MC0] >> 14) & 0x3FFFu) == 600u, "V1 floor MC0 merged");
    CHECK(s.X.MWord[1][BCM_I_MC0] == s.P.Word[1][BCM_I_MC0] && s.X.Raise[0] == (1u << BCM_I_MC0) && s.X.Raise[1] == 0, "V1 raise bits");
    CHECK(s.X.CurValid[BCM_I_MC0] == 1 && s.X.CurTcs[BCM_I_MC0] == (1u << 2) && s.X.CurEn[BCM_I_MC0] == 0, "V3 cur tcs mask");
    /* "current votes": MC0 in TCS2 cmd3 */
    CHECK(s.P.CurAt[BCM_I_MC0] == ((2u << 8) | 3u) && s.P.CurData[BCM_I_MC0] == 0x60001111u, "cur vote MC0");
    CHECK(s.P.CurAt[BCM_I_SH4] == 0xFFFFFFFFu, "cur SH4 none");
    CHECK(s.P.NTcs == 9 && s.P.Ncpt == 16 && s.P.RscOk == 1, "rsc geometry");
}

/* 3.0.0.36: a value the whitelist lets through for the offset (0 -- the offset is not for writes) */
static int GoodVal(unsigned int off, unsigned int *v)
{
    unsigned int j;
    if (off == BCM_T1 + BCM_T_CTRL) { *v = BCM_CTRL_EN; return 1; }
    if (off == BCM_T1 + BCM_T_CMDEN) { *v = 0x3u; return 1; }
    for (j = 0; j < 4; j++) {
        if (off == BCM_T1 + BCM_C_MSGID(j)) { *v = BCM_MSGID_V; return 1; }
        if (off == BCM_T1 + BCM_C_ADDR(j)) { *v = 0x50004u; return 1; }
        if (off == BCM_T1 + BCM_C_DATA(j)) { *v = 0x60001111u; return 1; }
    }
    return 0;
}

static void TestWhitelist(void)
{
    unsigned int off, n = 0, gv = 0;
    for (off = 0; off < 0x4000; off += 4) {
        int exp = GoodVal(off, &gv);
        CHECK(BcmWlOk(BCM_W_RSC, off, BCM_ACC_WR, exp ? gv : 0x12345678u) == exp, "WR 0x%x", off);
        CHECK(!BcmWlOk(BCM_W_RSC, off, BCM_ACC_WR, 0xFFFFFFFFu), "WR all-ones 0x%x", off);    /* no register accepts it */
        CHECK(BcmWlOk(BCM_W_RSC, off, BCM_ACC_WR, BCM_IRQ_BIT) == ((exp && off != BCM_T1 + BCM_C_ADDR(0) && off != BCM_T1 + BCM_C_ADDR(1) &&
              off != BCM_T1 + BCM_C_ADDR(2) && off != BCM_T1 + BCM_C_ADDR(3) && off != BCM_T1 + BCM_C_MSGID(0) && off != BCM_T1 + BCM_C_MSGID(1) &&
              off != BCM_T1 + BCM_C_MSGID(2) && off != BCM_T1 + BCM_C_MSGID(3) && off != BCM_T1 + BCM_T_CTRL) || off == BCM_R_IRQ_CLR), "WR 0x2 at 0x%x", off);
        if (exp) n++;
        CHECK(!BcmWlOk(BCM_W_CMDDB, off, BCM_ACC_WR, 0), "cmd-db WR 0x%x", off);
        CHECK(!BcmWlOk(2, off, BCM_ACC_WR, 0) && !BcmWlOk(2, off, BCM_ACC_RD, 0), "win 2");
    }
    CHECK(n == 14, "TCS1 write set %u", n);
    CHECK(!BcmWlOk(BCM_W_RSC, BCM_R_IRQ_CLR, BCM_ACC_WR, 1u) && !BcmWlOk(BCM_W_RSC, BCM_R_IRQ_CLR, BCM_ACC_WR, 3u) &&
          !BcmWlOk(BCM_W_RSC, BCM_R_IRQ_CLR, BCM_ACC_WR, 0xFFFFFFFFu), "IRQ_CLR only 0x2");
    CHECK(!BcmWlOk(BCM_W_RSC, BCM_TR(0, BCM_T_CTRL), BCM_ACC_WR, 0) && !BcmWlOk(BCM_W_RSC, BCM_TR(2, BCM_T_CTRL), BCM_ACC_WR, 0) &&
          !BcmWlOk(BCM_W_RSC, BCM_TR(3, BCM_C_DATA(0)), BCM_ACC_WR, 0), "TCS0/2/3 never");
    CHECK(!BcmWlOk(BCM_W_RSC, BCM_T1 + BCM_C_DATA(4), BCM_ACC_WR, 0), "TCS1 cmd4 never");
    CHECK(!BcmWlOk(BCM_W_RSC, BCM_T1 + BCM_T_CTRL + 2, BCM_ACC_WR, 0), "unaligned");
    CHECK(BcmWlOk(BCM_W_CMDDB, 0x1FFFC, BCM_ACC_RD, 0) && !BcmWlOk(BCM_W_CMDDB, 0x20000, BCM_ACC_RD, 0), "cmd-db RD range");
    /* 3.0.0.36: limits of values */
    CHECK(BcmWlOk(BCM_W_RSC, BCM_T1 + BCM_T_CTRL, BCM_ACC_WR, 0) && BcmWlOk(BCM_W_RSC, BCM_T1 + BCM_T_CTRL, BCM_ACC_WR, BCM_CTRL_EN | BCM_CTRL_TRIG) &&
          !BcmWlOk(BCM_W_RSC, BCM_T1 + BCM_T_CTRL, BCM_ACC_WR, BCM_CTRL_TRIG) && !BcmWlOk(BCM_W_RSC, BCM_T1 + BCM_T_CTRL, BCM_ACC_WR, 1u), "CTRL values");
    CHECK(BcmWlOk(BCM_W_RSC, BCM_T1 + BCM_T_CMDEN, BCM_ACC_WR, 0xFu) && !BcmWlOk(BCM_W_RSC, BCM_T1 + BCM_T_CMDEN, BCM_ACC_WR, 0x10u), "CMDEN <= 0xF");
    CHECK(!BcmWlOk(BCM_W_RSC, BCM_T1 + BCM_C_MSGID(0), BCM_ACC_WR, BCM_MSGID), "MSGID without RESP refused");
    CHECK(!BcmWlOk(BCM_W_RSC, BCM_T1 + BCM_C_ADDR(0), BCM_ACC_WR, 0x30010u) && !BcmWlOk(BCM_W_RSC, BCM_T1 + BCM_C_ADDR(0), BCM_ACC_WR, 0) &&
          !BcmWlOk(BCM_W_RSC, BCM_T1 + BCM_C_ADDR(0), BCM_ACC_WR, 0x150000u), "ADDR only BCM slave 5");
    CHECK(!BcmWlOk(BCM_W_RSC, BCM_T1 + BCM_C_DATA(0), BCM_ACC_WR, 0x80000000u) && BcmWlOk(BCM_W_RSC, BCM_T1 + BCM_C_DATA(3), BCM_ACC_WR, 0x7FFFFFFFu), "DATA b31");
    CHECK(!BcmWlOk(BCM_W_RSC, BCM_TR(9, BCM_T_STATUS), BCM_ACC_RD, 0), "TCS9 RD");
}

static void TestDry(void)
{
    BCM_ST s;
    unsigned int i;
    World(0);
    CHECK(Prep(&s, 0), "dry prep");
    CHECK(BcmApply(&s, BCM_LVL_NORMAL) == 1, "dry apply");
    CHECK(gWrN == 0, "dry: %u real writes", gWrN);
    CHECK(s.P.PlanN == 2 * (3 * 2 + 7) && s.P.Hw == BCM_HW_NONE, "dry plan n %u", s.P.PlanN);
    for (i = 0; i < s.P.PlanN && i < BCM_PLAN_N; i++) {
        unsigned int w = s.P.Plan[i][0] >> 28, off = s.P.Plan[i][0] & 0xFFFFFFF;
        CHECK(w == BCM_W_RSC && off >= BCM_T1 && off < BCM_T1 + BCM_TCS_STRIDE, "dry plan entry 0x%x", off);
    }
    /* IO without Wr (like gBcmIoRo of the driver): dry has no errors all the same */
    {
        BCM_IO ro = kIo;
        ro.Wr = 0;
        BcmInit(&s, &ro, 0);
        CHECK(BcmDbScan(&s, gHdr, gRec) && BcmRscCheck(&s) && BcmReadState(&s) && BcmPlan(&s) && BcmApply(&s, 1), "ro dry");
        CHECK(gWrN == 0 && s.P.ErrAll == 0, "ro dry no writes");
        BcmInit(&s, &ro, 1);                                 /* Live without a write function => an IO error and not a write */
        CHECK(BcmDbScan(&s, gHdr, gRec) && BcmRscCheck(&s) && BcmPlan(&s) && !BcmApply(&s, 1) && s.P.ErrAll == BCM_E_IO && gWrN == 0, "ro live");
    }
}

static void TestLive(void)
{
    BCM_ST s;
    unsigned int k, l;
    for (l = 0; l < BCM_LVL_N; l++) {
        World(0);
        CHECK(Prep(&s, 1), "live prep");
        CHECK(BcmApply(&s, l) == 1, "live apply %u err %u/%u at 0x%x", l, s.P.ErrAll, s.P.ErrT, s.P.ErrAt);
        CHECK(OnlyTcs1Writes(), "live lvl %u: write outside TCS1", l);
        for (k = 0; k < BCM_N; k++) CHECK(VoteOf(kAddr[k]) == s.X.MWord[l][k], "vote %u lvl %u", k, l);
        CHECK(gTrigN == 2 && s.P.Hw == l && s.P.LkgKnown == 1, "2 groups, hw");
        CHECK((gR[BCM_R_IRQ_ST / 4] & BCM_IRQ_BIT) == 0 && gR[(BCM_T1 + BCM_T_CTRL) / 4] == 0 && gR[(BCM_T1 + BCM_T_CMDEN) / 4] == 0, "clean");
        CHECK(gR[BCM_TR(2, BCM_C_DATA(3)) / 4] == 0x60001111u && gR[BCM_TR(0, BCM_C_ADDR(0)) / 4] == 0x30010u, "TCS0/2 untouched");
    }
    /* no IRQ: ended by COMPL */
    kVcd[0] = kVcd[1] = kVcd[2] = kVcd[3] = 0;               /* one group of 4 commands */
    World(0);
    gUseIrq = 0;
    CHECK(Prep(&s, 1) && BcmApply(&s, 1) == 1 && s.P.TDoneBy == BCM_DB_COMPL && gTrigN == 1, "compl path, one group");
    CHECK(s.P.Commit[BCM_I_ACV] == 1 && s.P.Commit[BCM_I_SH4] == 0 && s.P.Commit[BCM_I_SH0] == 0 && s.P.Commit[BCM_I_MC0] == 0, "commit last");
    CHECK(OnlyTcs1Writes(), "compl path writes");
    for (k = 0; k < BCM_N; k++) CHECK(VoteOf(kAddr[k]) == s.X.MWord[1][k], "vote one group %u", k);
    /* no IRQ and a second transaction: old COMPL => cannot be told apart => time-out (fail-closed) */
    CHECK(BcmApply(&s, 0) == 0 && s.P.ErrT == BCM_E_TMO, "stale COMPL without IRQ => timeout");
    kVcd[0] = 1; kVcd[1] = 1; kVcd[2] = 0; kVcd[3] = 0;
}

static void TestRollback(void)
{
    BCM_ST s;
    unsigned int k, w0;
    World(0);
    CHECK(Prep(&s, 1) && BcmApply(&s, BCM_LVL_FLOOR) == 1, "rb: floor first");
    /* the second group (SH4, SH0) lies on the readback of DATA of command 1 after the first trigger of the new Apply (2 triggers by then) */
    gBadRbOff = BCM_T1 + BCM_C_DATA(1);
    gBadRbAtTrig = 3;
    w0 = gWrN;
    CHECK(BcmApply(&s, BCM_LVL_NORMAL) == 0, "rb: must fail");
    CHECK(s.P.ErrT == BCM_E_RB, "rb: latch %u", s.P.ErrT);
    CHECK(s.P.RbkN == 1 && s.P.RbkFail == 0, "rb: one rollback (%u/%u)", s.P.RbkN, s.P.RbkFail);
    for (k = 0; k < BCM_N; k++) CHECK(VoteOf(kAddr[k]) == s.X.MWord[BCM_LVL_FLOOR][k], "rb: vote %u back to floor", k);
    CHECK(s.P.Hw == BCM_LVL_FLOOR, "rb: hw stays floor");
    CHECK(OnlyTcs1Writes() && gWrN > w0, "rb writes");
    w0 = gWrN;
    CHECK(BcmApply(&s, BCM_LVL_NORMAL) == 0 && gWrN == w0, "rb: latched => no more writes");
}

static void TestTimeout(void)
{
    BCM_ST s;
    unsigned int w0;
    World(0);
    CHECK(Prep(&s, 1) && BcmApply(&s, BCM_LVL_FLOOR) == 1, "tmo: floor");
    gNoCompl = 1;
    CHECK(BcmApply(&s, BCM_LVL_NORMAL) == 0 && s.P.ErrT == BCM_E_TMO && s.P.RbkN == 0, "tmo: latch, no rollback");
    w0 = gWrN;
    CHECK(BcmApply(&s, BCM_LVL_FLOOR) == 0 && gWrN == w0, "tmo: no more writes");
    CHECK(OnlyTcs1Writes(), "tmo writes");
}

static void TestBusy(void)
{
    BCM_ST s;
    unsigned int i;
    static const unsigned int offs[4] = { BCM_T1 + BCM_T_CTRL, BCM_T1 + BCM_T_CMDEN, BCM_R_IRQ_ST, BCM_T1 + BCM_T_STATUS };
    for (i = 0; i < 4; i++) {
        World(0);
        if (i < 3) gR[offs[i] / 4] = (i == 2) ? BCM_IRQ_BIT : 0x10000u;
        else gR[offs[i] / 4] = 0;
        CHECK(Prep(&s, 1), "busy prep");
        CHECK(BcmApply(&s, BCM_LVL_NORMAL) == 0 && s.P.ErrT == BCM_E_TBUSY && gWrN == 0, "busy %u: wr %u", i, gWrN);
    }
}

static void TestDbFail(void)
{
    BCM_ST s;
    unsigned int f[] = { DBF_NO_MC0, DBF_UNIT0, DBF_WIDTH0, DBF_SAMEA, DBF_AUX4 }, i;
    for (i = 0; i < 5; i++) {
        World(f[i]);
        BcmInit(&s, &kIo, 1);
        CHECK(!BcmDbScan(&s, gHdr, gRec) && s.P.DbOk == 0 && !BcmPlan(&s), "db fail 0x%x", f[i]);
        (void)BcmRscCheck(&s);
        CHECK(BcmApply(&s, 1) == 0 && gWrN == 0, "db fail 0x%x: no writes", f[i]);
    }
    World(0);
    gR[BCM_R_ID / 4] = 0x00030000u;                          /* v3 layout => refusal */
    BcmInit(&s, &kIo, 1);
    CHECK(BcmDbScan(&s, gHdr, gRec) && !BcmRscCheck(&s) && BcmApply(&s, 1) == 0 && gWrN == 0, "rsc v3");
    World(0);
    gR[BCM_R_CFG / 4] = (16u << 27) | (1u << 12);            /* 1 TCS => refusal */
    BcmInit(&s, &kIo, 1);
    CHECK(BcmDbScan(&s, gHdr, gRec) && !BcmRscCheck(&s), "rsc 1 tcs");
}

static void TestCap(void)
{
    BCM_CAP c;
    unsigned int i, r;
    BcmCapInit(&c, 0, 0, 0, 0, 0, 0, 0, 0);
    CHECK(c.T1 == 750 && c.T2 == 800 && c.Hyst == 50 && c.MinS == 10, "defaults");
    CHECK(BcmCapStep(&c, 1, 600) == BCM_LVL_PERF, "cool");
    CHECK(BcmCapStep(&c, 1, 750) == BCM_LVL_NORMAL, "75 => normal");
    CHECK(BcmCapStep(&c, 1, 800) == BCM_LVL_FLOOR, "80 => floor");
    for (i = 0; i < 9; i++) CHECK(BcmCapStep(&c, 1, 760) == BCM_LVL_FLOOR, "76 > 80-5: hold");
    CHECK(c.Good == 0, "no progress above thr");
    for (i = 0; i < 9; i++) CHECK(BcmCapStep(&c, 1, 750) == BCM_LVL_FLOOR, "<= thr, MinS not yet");
    CHECK(BcmCapStep(&c, 1, 750) == BCM_LVL_NORMAL && c.Lvl == 1, "down one step to normal");
    for (i = 0; i < 9; i++) CHECK(BcmCapStep(&c, 1, 700) == BCM_LVL_NORMAL, "1->0 needs MinS");
    CHECK(BcmCapStep(&c, 1, 700) == BCM_LVL_PERF, "cap off after MinS <= 70");
    /* a break in the series */
    BcmCapInit(&c, 0, 0, 0, 0, 0, 0, 0, 0);
    (void)BcmCapStep(&c, 1, 760);
    for (i = 0; i < 9; i++) (void)BcmCapStep(&c, 1, 690);
    (void)BcmCapStep(&c, 1, 720);
    for (i = 0; i < 9; i++) CHECK(BcmCapStep(&c, 1, 690) == BCM_LVL_NORMAL, "series broken");
    CHECK(BcmCapStep(&c, 1, 690) == BCM_LVL_PERF, "series again");
    /* Fault */
    BcmCapInit(&c, 0, 0, 0, 0, 0, 0, 0, 0);
    CHECK(BcmCapStep(&c, 0, 0) == BCM_LVL_PERF, "1 bad tick: no fault yet");
    CHECK(BcmCapStep(&c, 0, 0) == BCM_LVL_FLOOR && c.Fault == 1, "2 bad => fault floor");
    for (i = 0; i < 9; i++) CHECK(BcmCapStep(&c, 1, 500) == BCM_LVL_FLOOR, "fault holds");
    CHECK(BcmCapStep(&c, 1, 500) == BCM_LVL_FLOOR && c.Fault == 0 && c.Lvl == 2, "fault exit to lvl 2");
    for (i = 0; i < 10; i++) r = BcmCapStep(&c, 1, 500);
    CHECK(r == BCM_LVL_NORMAL, "then normal");
    /* parameters */
    BcmCapInit(&c, 1, 650, 1, 680, 1, 30, 1, 5);
    CHECK(c.T1 == 650 && c.T2 == 680 && c.Hyst == 30 && c.MinS == 5, "custom");
    BcmCapInit(&c, 1, 650, 1, 660, 0, 0, 0, 0);
    CHECK(c.T1 == 750 && c.T2 == 800, "T2 < T1 + 2 => defaults");
    BcmCapInit(&c, 1, 800, 1, 790, 1, 1, 1, 1000);
    CHECK(c.T1 == 750 && c.T2 == 800 && c.Hyst == 50 && c.MinS == 10, "bad order / ranges => defaults");
    BcmCapInit(&c, 1, 1000, 0, 0, 0, 0, 0, 0);
    CHECK(c.T1 == 750, "T1 out of range");
    /* target */
    CHECK(BcmTarget(1, 0, 0, BCM_LVL_PERF) == 1 && BcmTarget(2, 0, 0, BCM_LVL_PERF) == 1 && BcmTarget(2, 1, 0, BCM_LVL_PERF) == 2, "target perf top");
    CHECK(BcmTarget(1, 0, 1, BCM_LVL_PERF) == 0 && BcmTarget(1, 0, 0, BCM_LVL_FLOOR) == 0 && BcmTarget(9, 0, 0, BCM_LVL_PERF) == 1, "target epoch/cap/bad");
}

/* ---------------- 3.0.0.36 (bcm-v17): V1-V7 ---------------- */
static unsigned int Wd(unsigned int c, unsigned int x, unsigned int y) { return (c << 30) | (1u << 29) | (x << 14) | y; }

/* votes of UEFI in TCS0 (ACTIVE): MC0 y 9000 (above normal 8368), x 700; ACV mask 0x1; SH4/SH0 -- small (3.0.0.38 H3); all commands enabled */
static void UefiVotes(void)
{
    gR[BCM_TR(0, BCM_C_ADDR(1)) / 4] = kAddr[BCM_I_MC0];
    gR[BCM_TR(0, BCM_C_DATA(1)) / 4] = Wd(0, 700u, 9000u);
    gR[BCM_TR(0, BCM_C_ADDR(2)) / 4] = kAddr[BCM_I_ACV];
    gR[BCM_TR(0, BCM_C_DATA(2)) / 4] = Wd(1, 0x2u, 0x1u);
    gR[BCM_TR(0, BCM_C_ADDR(3)) / 4] = kAddr[BCM_I_SH4];
    gR[BCM_TR(0, BCM_C_DATA(3)) / 4] = Wd(0, 1u, 1u);
    gR[BCM_TR(0, BCM_C_ADDR(4)) / 4] = kAddr[BCM_I_SH0];
    gR[BCM_TR(0, BCM_C_DATA(4)) / 4] = Wd(1, 1u, 1u);
    gR[BCM_TR(0, BCM_T_CMDEN) / 4] = 0x1Eu;
}

static int OnlyGoodValues(void)
{
    unsigned int i;
    for (i = 0; i < gWrN && i < 4096; i++) {
        unsigned int w = gWrLog[i][0] >> 28, off = gWrLog[i][0] & 0xFFFFFFF;
        if (!BcmWlOk(w, off, BCM_ACC_WR, gWrLog[i][1])) return 0;
        if (off >= BCM_T1 + BCM_C_MSGID(0) && off < BCM_T1 + BCM_C_MSGID(4) && (off - BCM_T1 - BCM_C_MSGID(0)) % 0x14u == 0 &&
            gWrLog[i][1] != BCM_MSGID_V) return 0;                                   /* V7 */
    }
    return 1;
}

static void TestV1Merge(void)
{
    BCM_ST s;
    unsigned int k, l;
    World(0);
    UefiVotes();
    CHECK(Prep(&s, 1), "v1 prep");
    CHECK(s.X.CurMaxY[BCM_I_MC0] == 9000u && s.X.CurMaxX[BCM_I_MC0] == 700u && s.X.CurValid[BCM_I_MC0] == 2, "v1 max over TCS0+TCS2");
    CHECK(s.X.CurTcs[BCM_I_MC0] == ((1u << 0) | (1u << 2)) && s.X.CurEn[BCM_I_MC0] == 1u, "v1 tcs/en masks");
    CHECK(s.X.CurMaxY[BCM_I_ACV] == 0x1u && s.X.CurMaxX[BCM_I_ACV] == 0x2u, "v1 acv mask");
    for (l = 0; l < 2; l++) {                                 /* floor and normal: MC0 y = 9000, x = max(600, 700) */
        CHECK((s.X.MWord[l][BCM_I_MC0] & 0x3FFFu) == 9000u && ((s.X.MWord[l][BCM_I_MC0] >> 14) & 0x3FFFu) == 700u, "v1 mc0 lvl %u", l);
        CHECK((s.X.MWord[l][BCM_I_ACV] & 0x3FFFu) == 0x9u && ((s.X.MWord[l][BCM_I_ACV] >> 14) & 0x3FFFu) == 0x2u, "v1 acv OR lvl %u", l);
    }
    CHECK((s.X.MWord[2][BCM_I_MC0] & 0x3FFFu) == 10944u, "v1 perf above uefi stays formula");
    for (l = 0; l < BCM_LVL_N; l++) for (k = 0; k < BCM_N; k++) {
        unsigned int m = s.X.MWord[l][k], f = s.P.Word[l][k];
        CHECK(((m >> 30) & 1u) == s.P.Commit[k] && (m & 0x3FFFu) >= (f & 0x3FFFu) && ((m >> 14) & 0x3FFFu) >= ((f >> 14) & 0x3FFFu), "v1 never below formula %u/%u", l, k);
    }
    CHECK(BcmApply(&s, BCM_LVL_FLOOR) == 1 && VoteOf(kAddr[BCM_I_MC0]) == s.X.MWord[0][BCM_I_MC0] && (VoteOf(kAddr[BCM_I_MC0]) & 0x3FFFu) == 9000u,
          "v1 floor write keeps uefi mc0");
    CHECK(OnlyTcs1Writes() && OnlyGoodValues(), "v1 writes");
    CHECK(BcmArmGate(&s, 0) == BCM_G_OK, "v1 gate ok with uefi votes (%u)", BcmArmGate(&s, 0));
}

static void TestGate(void)
{
    BCM_ST s;
    unsigned int k, c;
    static const unsigned int slot[4] = { 3u, 4u, 1u, 2u };   /* command in TCS0 for SH4 SH0 MC0 ACV (UefiVotes) */
    World(0);                                                 /* there is only MC0 in TCS2 */
    CHECK(Prep(&s, 0) && BcmArmGate(&s, 0) == BCM_G_NOCUR && BcmArmGate(&s, 1) == BCM_G_NOCUR, "gate nocur: NoCurOk does not cover SH4/SH0");
    World(0); UefiVotes();
    CHECK(Prep(&s, 0) && BcmArmGate(&s, 0) == BCM_G_OK, "gate four enabled active votes");
    for (k = 0; k < BCM_N; k++) CHECK(s.X.CurAct[k] == 1, "CurAct %u = %u", k, s.X.CurAct[k]);   /* MC0 in TCS2 does not count */
    CHECK(s.X.CurValid[BCM_I_MC0] == 2, "CurValid still counts every TCS");
    CHECK(sizeof(BCM_X) == 51u * 4u && offsetof(BCM_X, CurAct) == 47u * 4u, "BCM_X layout: CurAct appended");
    for (k = 0; k < BCM_N; k++) for (c = 0; c < 4; c++) {     /* H3: one BCM at a time: 0 missing, 1 disabled, 2 valid 0, 3 only SLEEP/WAKE */
        unsigned int t, d;
        for (t = (c == 3) ? 2u : 0u; t < ((c == 3) ? 8u : 1u); t++) {
            World(0); UefiVotes();
            gR[BCM_TR(2, BCM_C_ADDR(3)) / 4] = 0;
            d = gR[BCM_TR(0, BCM_C_DATA(slot[k])) / 4];
            if (c == 0 || c == 3) gR[BCM_TR(0, BCM_C_ADDR(slot[k])) / 4] = 0;
            if (c == 1) gR[BCM_TR(0, BCM_T_CMDEN) / 4] &= ~(1u << slot[k]);
            if (c == 2) gR[BCM_TR(0, BCM_C_DATA(slot[k])) / 4] = d & ~(1u << 29);
            if (c == 3) {
                gR[BCM_TR(t, BCM_C_ADDR(5)) / 4] = kAddr[k];
                gR[BCM_TR(t, BCM_C_DATA(5)) / 4] = d;
                gR[BCM_TR(t, BCM_T_CMDEN) / 4] = 1u << 5;
            }
            CHECK(Prep(&s, 0) && s.X.CurAct[k] == 0 && BcmArmGate(&s, 0) == BCM_G_NOCUR, "h3 bcm %u case %u tcs %u", k, c, t);
            CHECK(BcmArmGate(&s, 2) == BCM_G_NOCUR, "gate NoCurOk only 1");
            CHECK(BcmArmGate(&s, 1) == ((k == BCM_I_MC0 || k == BCM_I_ACV) ? BCM_G_OK : BCM_G_NOCUR), "h3 NoCurOk bcm %u case %u", k, c);
        }
    }
    World(0); UefiVotes();                                    /* a vote in TCS1 (ACTIVE): CMDEN of TCS1 != 0 => T1BUSY, and a disabled one does not count */
    gR[BCM_TR(0, BCM_C_ADDR(3)) / 4] = 0;
    gR[(BCM_T1 + BCM_C_ADDR(0)) / 4] = kAddr[BCM_I_SH4];
    gR[(BCM_T1 + BCM_C_DATA(0)) / 4] = Wd(0, 1u, 1u);
    CHECK(Prep(&s, 0) && BcmArmGate(&s, 0) == BCM_G_NOCUR, "h3 disabled vote in TCS1");
    World(0); UefiVotes();
    gR[BCM_TR(3, BCM_C_ADDR(0)) / 4] = kAddr[BCM_I_SH0];
    gR[BCM_TR(3, BCM_C_DATA(0)) / 4] = 0x80000001u;
    CHECK(Prep(&s, 0) && s.X.CurBad == 1 && BcmArmGate(&s, 1) == BCM_G_CURBAD, "gate curbad");
    World(0); UefiVotes();
    gR[BCM_TR(0, BCM_C_DATA(1)) / 4] = Wd(0, 700u, 12000u);   /* above perf 10944 */
    CHECK(Prep(&s, 0) && BcmArmGate(&s, 0) == BCM_G_HIGH, "gate high");
    World(0); UefiVotes();
    gR[BCM_R_IRQ_EN / 4] = 0x1u;
    CHECK(Prep(&s, 0) && BcmArmGate(&s, 0) == BCM_G_NOIRQ, "gate noirq");
    World(0); UefiVotes();
    gR[(BCM_T1 + BCM_T_WAITC) / 4] = 0x2u;
    CHECK(Prep(&s, 0) && BcmArmGate(&s, 0) == BCM_G_WAITC, "gate waitc");
    World(0); UefiVotes();
    gR[(BCM_T1 + BCM_T_CMDEN) / 4] = 0x1u;
    CHECK(Prep(&s, 0) && BcmArmGate(&s, 0) == BCM_G_T1BUSY, "gate t1 busy");
    World(DBF_NO_MC0); UefiVotes();
    BcmInit(&s, &kIo, 0);
    (void)BcmDbScan(&s, gHdr, gRec);
    CHECK(BcmArmGate(&s, 1) == BCM_G_T1BUSY, "gate without plan");
}

static void TestNoIrqWaitc(void)
{
    BCM_ST s;
    World(0); UefiVotes();
    gR[BCM_R_IRQ_EN / 4] = 0x1u;                              /* only TCS0 */
    CHECK(Prep(&s, 1) && BcmApply(&s, BCM_LVL_NORMAL) == 0 && s.P.ErrT == BCM_E_NOIRQ && gWrN == 0 && s.X.NoIrqN == 1, "v2 noirq => 0 writes");
    CHECK(BcmApply(&s, BCM_LVL_NORMAL) == 0 && gWrN == 0, "v2 latched");
    World(0); UefiVotes();
    gR[BCM_R_IRQ_EN / 4] = 0;
    CHECK(Prep(&s, 0) && BcmApply(&s, BCM_LVL_NORMAL) == 1 && s.P.PlanN == 26 && gWrN == 0, "v2 dry still plans");
    World(0); UefiVotes();
    gR[(BCM_T1 + BCM_T_WAITC) / 4] = 0x2u;
    CHECK(Prep(&s, 1) && BcmApply(&s, BCM_LVL_NORMAL) == 0 && s.P.ErrT == BCM_E_WAITC && gWrN == 0 && s.X.WaitcN == 1, "v6 waitc => 0 writes");
    /* IRQ_EN vanished between the transactions (somebody turned it off) => the second group is not written, the first goes back to Lkg */
    World(0); UefiVotes();
    CHECK(Prep(&s, 1) && BcmApply(&s, BCM_LVL_FLOOR) == 1, "v2 floor");
    gR[BCM_R_IRQ_EN / 4] = 0x1u;
    CHECK(BcmApply(&s, BCM_LVL_NORMAL) == 0 && s.P.ErrT == BCM_E_NOIRQ, "v2 noirq on 2nd apply");
    CHECK(OnlyTcs1Writes() && OnlyGoodValues(), "v2 writes");
}

static void TestResume(void)
{
    BCM_ST s;
    unsigned int k, w0;
    World(0); UefiVotes();
    CHECK(Prep(&s, 1) && BcmApply(&s, BCM_LVL_NORMAL) == 1, "v3 normal");
    CHECK(BcmResume(&s, 0, 0) == 0 && s.P.Hw == BCM_LVL_NORMAL, "v3 same SysN: nothing");
    CHECK(BcmResume(&s, 1, 1) == 0 && s.P.Hw == BCM_LVL_NORMAL, "v3 in sleep: nothing");
    Vote(kAddr[BCM_I_MC0], 0x20000005u);                      /* the WAKE set of UEFI rewrote the vote */
    CHECK(BcmResume(&s, 2, 0) == 1 && s.P.Hw == BCM_HW_NONE && s.X.ResumeN == 1, "v3 resume => Hw NONE");
    CHECK(BcmResume(&s, 2, 0) == 0, "v3 once per SysN");
    w0 = gWrN;
    CHECK(BcmApply(&s, BCM_LVL_NORMAL) == 1 && gWrN > w0, "v3 rewrite");
    for (k = 0; k < BCM_N; k++) CHECK(VoteOf(kAddr[k]) == s.X.MWord[1][k], "v3 vote %u restored", k);
    BcmInit(&s, &kIo, 0);
    CHECK(BcmResume(&s, 5, 0) == 0, "v3 dry: nothing");
}

static void TestRetreat(void)
{
    BCM_ST s;
    unsigned int k, w0;
    /* kill without a hardware error (Stop / FailSafe): normal -> floor once */
    World(0); UefiVotes();
    CHECK(Prep(&s, 1) && BcmApply(&s, BCM_LVL_NORMAL) == 1, "v4 normal");
    CHECK(BcmRetreat(&s) == 1 && s.P.Hw == BCM_LVL_FLOOR && s.X.RetreatOk == 1 && s.X.RetreatN == 1, "v4 retreat");
    for (k = 0; k < BCM_N; k++) CHECK(VoteOf(kAddr[k]) == s.X.MWord[0][k], "v4 vote %u floor", k);
    w0 = gWrN;
    CHECK(BcmRetreat(&s) == 0 && gWrN == w0, "v4 only once");
    CHECK(OnlyTcs1Writes() && OnlyGoodValues(), "v4 writes");
    /* after the latch E_RB (TCS1 alive): there is an attempt, the reason of the kill stays */
    World(0); UefiVotes();
    CHECK(Prep(&s, 1) && BcmApply(&s, BCM_LVL_NORMAL) == 1, "v4b normal");
    gBadRbOff = BCM_T1 + BCM_C_DATA(0);
    gBadRbAtTrig = 2;
    CHECK(BcmApply(&s, BCM_LVL_FLOOR) == 0 && s.P.ErrT == BCM_E_RB, "v4b rb latch");
    gBadRbOff = 0;
    CHECK(BcmRetreat(&s) == 1 && s.P.ErrT == BCM_E_RB && s.P.Hw == BCM_LVL_FLOOR, "v4b retreat after rb, latch kept");
    for (k = 0; k < BCM_N; k++) CHECK(VoteOf(kAddr[k]) == s.X.MWord[0][k], "v4b vote %u floor", k);
    /* DEAD (time-out) => not a single write */
    World(0); UefiVotes();
    CHECK(Prep(&s, 1) && BcmApply(&s, BCM_LVL_FLOOR) == 1, "v4c floor");
    gNoCompl = 1;
    CHECK(BcmApply(&s, BCM_LVL_NORMAL) == 0 && s.X.Dead == 1, "v4c dead");
    gNoCompl = 0;
    gR[(BCM_T1 + BCM_T_STATUS) / 4] = 1u;
    gR[(BCM_T1 + BCM_T_CTRL) / 4] = 0;
    gR[(BCM_T1 + BCM_T_CMDEN) / 4] = 0;
    w0 = gWrN;
    CHECK(BcmRetreat(&s) == 0 && gWrN == w0, "v4c no retreat after DEAD");
    s.P.ErrT = 0;
    CHECK(BcmApply(&s, BCM_LVL_FLOOR) == 0 && gWrN == w0 && s.P.ErrT == BCM_E_DEAD, "v4c dead blocks even without latch");
    /* there was no transaction of ours => nothing */
    World(0); UefiVotes();
    CHECK(Prep(&s, 1) && BcmRetreat(&s) == 1 && gWrN == 0 && s.X.RetreatN == 0, "v4d no tx => no write");
    /* dry => nothing */
    World(0);
    CHECK(Prep(&s, 0) && BcmRetreat(&s) == 0 && gWrN == 0, "v4e dry");
    /* a time-out in a WAY BACK => X.Dead (the latch ErrT stays E_RB -- before, TMO hid behind it) => no retreat */
    World(0);
    CHECK(Prep(&s, 1) && BcmApply(&s, BCM_LVL_FLOOR) == 1 && gTrigN == 2, "v4f floor");
    gBadRbOff = BCM_T1 + BCM_C_DATA(1);
    gBadRbAtTrig = 3;                                         /* group 2 of the new Apply lies after trigger 3 => group 1 goes back */
    gNoComplAt = 4;                                           /* the trigger of the way back (the 4th) never ends */
    CHECK(BcmApply(&s, BCM_LVL_NORMAL) == 0 && s.P.RbkN == 1 && s.P.RbkFail == 1 && s.X.Dead == 1, "v4f rollback timeout => dead");
    CHECK(s.P.ErrT == BCM_E_RB, "v4f latch keeps first cause (%u)", s.P.ErrT);
    w0 = gWrN;
    CHECK(BcmRetreat(&s) == 0 && gWrN == w0, "v4f no retreat after dead rollback");
    CHECK(OnlyTcs1Writes() && OnlyGoodValues(), "v4f writes");
}

static void TestV5FirstRollback(void)
{
    BCM_ST s;
    World(0); UefiVotes();
    CHECK(Prep(&s, 1), "v5 prep");
    gBadRbOff = BCM_T1 + BCM_C_DATA(1);                       /* the second group of the very first Apply lies */
    gBadRbAtTrig = 1;
    CHECK(BcmApply(&s, BCM_LVL_PERF) == 0 && s.P.RbkN == 1 && s.P.RbkFail == 0, "v5 first apply rolled back");
    CHECK(VoteOf(kAddr[BCM_I_MC0]) == s.X.MWord[0][BCM_I_MC0] && (VoteOf(kAddr[BCM_I_MC0]) & 0x3FFFu) == 9000u, "v5 MC0 back to merged floor (uefi)");
    CHECK(VoteOf(kAddr[BCM_I_ACV]) == s.X.MWord[0][BCM_I_ACV] && (VoteOf(kAddr[BCM_I_ACV]) & 0x3FFFu) == 0x9u, "v5 ACV keeps uefi bit");
    CHECK(s.P.Hw == BCM_HW_NONE, "v5 hw none");
}

/* ---------------- 3.0.0.37: cmd-db of pipa, boot 8 ---------------- */
/* Bcm_Dry.Addr/Unit/Width/Vcd/AuxLen word for word as read on the tablet in boot 8, 17 Dec 2026 (pipapep 3.0.0.35, BcmMode 1). */
static const unsigned int kB8[5][4] = {
    { 0x50014u, 0x50004u, 0x50000u, 0x5007Cu },               /* SH4 SH0 MC0 ACV */
    { 4000000u, 4000000u, 2700000u, 1u },
    { 64u, 64u, 16u, 0u },
    { 1u, 1u, 0u, 11u },
    { 8u, 8u, 8u, 8u } };

static void WorldB8(void)
{
    unsigned int i;
    World(0);
    for (i = 0; i < 4; i++) {
        Put32(gDb + 144 + 24 * i + 16, kB8[0][i]);
        Put32(gDb + 144 + 144 + 8 * i, kB8[1][i]);
        Put16(gDb + 144 + 144 + 8 * i + 4, kB8[2][i]);
        gDb[144 + 144 + 8 * i + 6] = (unsigned char)kB8[3][i];
    }
    gR[BCM_TR(2, BCM_C_ADDR(3)) / 4] = 0;                     /* in boot 8 the RSC was not read: no invented votes of UEFI */
    gR[BCM_TR(2, BCM_C_DATA(3)) / 4] = 0;
}

static void B8Fail(unsigned int Val, const char *what)
{
    BCM_ST s;
    BcmInit(&s, &kIo, 1);
    CHECK(!BcmDbScan(&s, gHdr, gRec) && s.P.DbOk == 0 && s.P.ErrT == BCM_E_DB && s.P.ErrVal == Val, "b8 %s: ErrT %u ErrVal 0x%x", what, s.P.ErrT, s.P.ErrVal);
    CHECK(BcmRscCheck(&s) && !BcmPlan(&s) && BcmApply(&s, 1) == 0 && BcmArmGate(&s, 1) != BCM_G_OK && gWrN == 0, "b8 %s: no plan, no writes", what);
}

static void TestBoot8Db(void)
{
    /* normal, order SH4 SH0 MC0 ACV; counted by hand: x = ab*W/(bw*ch)*1000/unit, y = ib*W/bw*1000/unit; ACV x 0, y 8 */
    static const unsigned int kX[4] = { 600u, 600u, 888u, 0u }, kY[4] = { 4184u, 8368u, 12397u, 8u }, kC[4] = { 0u, 1u, 1u, 1u };
    static const unsigned int kW[4] = { 0x20961058u, 0x609620B0u, 0x60DE306Du, 0x60000008u };
    BCM_ST s;
    BCM_IO ro = kIo;
    unsigned int i, l, nd = 0;
    ro.Wr = 0;                                                /* like gBcmIoRo of the driver: there is no write function */
    WorldB8();
    BcmInit(&s, &ro, 0);
    CHECK(BcmDbScan(&s, gHdr, gRec) && BcmRscCheck(&s) && BcmReadState(&s) && BcmPlan(&s) && BcmApply(&s, BCM_LVL_NORMAL) == 1, "b8 dry chain");
    CHECK(s.P.DbRc == RPDB_OK && s.P.DbOk == 1 && s.P.RscOk == 1 && s.P.PlanOk == 1 && s.X.MergeOk == 1, "b8 ok flags");
    CHECK(s.P.ErrAll == 0 && s.P.ErrT == 0 && s.P.ErrVal == 0, "b8 no latches");
    CHECK(gWrN == 0 && s.P.NWr == 0 && s.P.Live == 0 && s.P.Hw == BCM_HW_NONE, "b8 zero writes");
    for (i = 0; i < 4; i++) {
        CHECK(s.P.Addr[i] == kB8[0][i] && s.P.Unit[i] == kB8[1][i] && s.P.Width[i] == kB8[2][i] && s.P.Vcd[i] == kB8[3][i] && s.P.AuxLen[i] == kB8[4][i], "b8 aux %u", i);
        CHECK(s.P.X[1][i] == kX[i] && s.P.Y[1][i] == kY[i] && s.P.Commit[i] == kC[i] && s.P.Word[1][i] == kW[i] && s.X.MWord[1][i] == kW[i],
              "b8 normal %u: x %u y %u c %u word 0x%08x", i, s.P.X[1][i], s.P.Y[1][i], s.P.Commit[i], s.P.Word[1][i]);
        for (l = 0; l < BCM_LVL_N; l++) CHECK(s.P.Word[l][i] == LWord((int)i, gBcmAb[l], gBcmIb[l], kB8[1][i], kB8[2][i], (int)kC[i]), "b8 linux %u/%u", l, i);
    }
    CHECK(s.P.Order[0] == BCM_I_MC0 && s.P.Order[1] == BCM_I_SH4 && s.P.Order[2] == BCM_I_SH0 && s.P.Order[3] == BCM_I_ACV, "b8 order");
    /* 3 VCD groups (0, 1, 11): 4 commands x 3 + 3 x 7 = 33; Plan has 32 places -- the last one (CMD_ENABLE = 0) is only in the counter */
    CHECK(s.P.PlanN == 33u && s.P.TxN == 3u && s.P.ApplyN == 1u, "b8 plan n %u tx %u", s.P.PlanN, s.P.TxN);
    for (i = 0; i < BCM_PLAN_N; i++) {
        unsigned int w = s.P.Plan[i][0] >> 28, off = s.P.Plan[i][0] & 0xFFFFFFF;
        CHECK(w == BCM_W_RSC && BcmWlOk(w, off, BCM_ACC_WR, s.P.Plan[i][1]), "b8 plan entry %u 0x%x", i, off);
        if (off == BCM_T1 + BCM_C_DATA(0) || off == BCM_T1 + BCM_C_DATA(1)) nd++;
    }
    CHECK(nd == 4u, "b8 four vote words in plan (%u)", nd);
    /* the gates were not weakened: without votes of UEFI -- NOCUR, even now that the scan passes */
    CHECK(BcmArmGate(&s, 0) == BCM_G_NOCUR, "b8 gate nocur %u", BcmArmGate(&s, 0));
    /* model of a live write with the same data: only TCS1, three triggers */
    WorldB8();
    CHECK(Prep(&s, 1) && BcmApply(&s, BCM_LVL_NORMAL) == 1 && gTrigN == 3 && OnlyTcs1Writes() && OnlyGoodValues(), "b8 live model");
    for (i = 0; i < 4; i++) CHECK(VoteOf(kB8[0][i]) == kW[i], "b8 live vote %u", i);
    /* width 0 is legal ONLY for ACV */
    for (i = 0; i < 3; i++) {
        WorldB8();
        Put16(gDb + 144 + 144 + 8 * i + 4, 0);
        B8Fail(1u << i, "width 0 not a mask BCM");
    }
    WorldB8();
    Put16(gDb + 144 + 144 + 8 * 3 + 4, 4u);
    B8Fail(1u << BCM_I_ACV, "acv width 4");
    WorldB8();
    Put32(gDb + 144 + 144 + 8 * 3, 0);
    B8Fail(1u << BCM_I_ACV, "acv unit 0");
    WorldB8();
    Put16(gDb + 144 + 24 * 3 + 20, 4u);
    B8Fail(1u << BCM_I_ACV, "acv aux 4 bytes");
    WorldB8();
    Put32(gDb + 144 + 24 * 3 + 16, 0x4007Cu);                 /* a VRM slave under the BCM header */
    B8Fail(0x101u << BCM_I_ACV, "acv slave 4");
    WorldB8();
    gDb[144 + 24 * 3 + 2] = 'X';                              /* ACX: width 0 under another name gives nothing */
    B8Fail(0x101u << BCM_I_ACV, "acv name missing");
}

int main(void)
{
    TestOff();
    TestFormula();
    TestPlan();
    TestWhitelist();
    TestDry();
    TestLive();
    TestRollback();
    TestTimeout();
    TestBusy();
    TestDbFail();
    TestCap();
    TestV1Merge();
    TestGate();
    TestNoIrqWaitc();
    TestResume();
    TestRetreat();
    TestV5FirstRollback();
    TestBoot8Db();
    printf("bcmsim: %d checks, %d failures\n", gChecks, gFail);
    return gFail ? 1 : 0;
}
