// SPDX-License-Identifier: MIT
/*
 * bcmsim.c -- хост-тест модуля DDR/BCM (pepbcm.h, pipapep 3.0.0.33, NOTES §10.33). Не входить у збірку драйвера.
 * Запуск: cc -std=gnu99 -Wall -Wextra -Werror -Wno-unused-function -fsanitize=address,undefined -o bcmsim pipapep/test/bcmsim.c && ./bcmsim
 *
 *  1. вимкнено: BcmModeOn лише для 1/2; BcmGlbSys/BcmGlbEpoch при On = 0 не змінюють жодного байта.
 *  2. формула x/y/слово проти незалежної моделі Linux bcm-voter.c (кілька unit/width) і ручного прикладу MC0.
 *  3. VCD-порядок і commit.
 *  4. білий список: повний перебір -- запис лише TCS1 (CTRL, CMDEN, MSGID/ADDR/DATA 0..3) і IRQ_CLEAR = 0x2; cmd-db -- лише читання.
 *  5. dry (Live 0, BcmMode 1): 0 викликів Wr, план лише з білого списку, «поточні голоси» знайдено в TCS2 (лише читання).
 *  6. живий запис (BcmMode 2): кожен запис у TCS1 / IRQ_CLEAR 0x2; голоси в моделі = слова рівня; жодного запису в TCS0/2/3.
 *  7. відкат: readback у другій групі => перша група повернута до попередніх слів; засувка; далі записів немає.
 *  8. тайм-аут => без відкату, TCS1 більше не чіпаємо. 9. зайнятий TCS1 => 0 записів. 10. кап TSENS 75/80 °C, Fault, гістерезис.
 *  11. fail-closed cmd-db: немає імені / unit 0 / width 0 / слейв / однакові адреси.
 */
#include <stdio.h>
#include <string.h>
#include "../pepbcm.h"

static int gChecks, gFail;
#define CHECK(cond, ...) do { gChecks++; if (!(cond)) { gFail++; printf("FAIL %s:%d: ", __FILE__, __LINE__); \
    printf(__VA_ARGS__); printf("\n"); } } while (0)

/* ---------------- модель заліза ---------------- */
static unsigned char gDb[BCM_CMDDB_BYTES];
static unsigned int  gR[BCM_RSC_RD_BYTES / 4];       /* RSC 0x18220000.. */
static unsigned int  gWrN, gRdN, gTrigN;
static unsigned int  gWrLog[4096][2];
static unsigned int  gVote[8][2];                     /* адреса -> останнє DATA, прийняте «апаратурою» */
static unsigned int  gVoteN;
static unsigned int  gBadRbOff, gBadRbAtTrig;         /* readback цього зсуву бреше, коли вже було gBadRbAtTrig тригерів */
static int           gNoCompl, gUseIrq = 1, gLied;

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
    if (gBadRbOff != 0 && off == gBadRbOff && gTrigN >= gBadRbAtTrig) { *v ^= 0x5A5Au; gLied = 1; }   /* до наступного запису цього зсуву */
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
        if (gNoCompl) { gR[(BCM_T1 + BCM_T_STATUS) / 4] = 0; return 1; }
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
static unsigned int kWidth[4] = { 16u, 4u, 4u, 4u };
static unsigned int kVcd[4] = { 1u, 1u, 0u, 0u };

#define DBF_NO_MC0  1u
#define DBF_UNIT0   2u
#define DBF_WIDTH0  4u
#define DBF_SAMEA   8u
#define DBF_AUX4    16u
/* cmd-db: один заголовок BCM (slv 5) з 4 записами + ARC-заголовок (сторонній запис) */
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

/* RSC: DRV_ID major 2, CFG: DRV2 9 TCS, 16 команд; усі TCS idle; у TCS2 (SLEEP) -- старий голос MC0 */
static void BuildRsc(void)
{
    unsigned int t;
    memset(gR, 0, sizeof(gR));
    gR[BCM_R_ID / 4] = 0x00020100u;
    gR[BCM_R_CFG / 4] = (16u << 27) | (9u << 12) | (2u << 6) | 2u;
    for (t = 0; t < BCM_TCS_RDMAX; t++) gR[BCM_TR(t, BCM_T_STATUS) / 4] = 1u;
    gR[BCM_TR(2, BCM_C_ADDR(3)) / 4] = kAddr[BCM_I_MC0];
    gR[BCM_TR(2, BCM_C_DATA(3)) / 4] = 0x60001111u;
    gR[BCM_TR(0, BCM_C_ADDR(0)) / 4] = 0x30010u;           /* чужий (ARC) голос у TCS0 */
}

static void World(unsigned int dbf)
{
    BuildDb(dbf);
    BuildRsc();
    gWrN = gRdN = gTrigN = gVoteN = 0;
    gBadRbOff = gBadRbAtTrig = 0;
    gLied = 0;
    gNoCompl = 0;
    gUseIrq = 1;
}

static unsigned int gHdr[36];
static RPDB_REC gRec[RPDB_REC_MAX];

static int Prep(BCM_ST *s, unsigned int Live)
{
    BcmInit(s, &kIo, Live);
    return BcmDbScan(s, gHdr, gRec) && BcmRscCheck(s) && BcmReadState(s) && BcmPlan(s);
}

/* ---------------- незалежна модель Linux (bcm_aggregate / bcm_aggregate_mask / tcs_cmd_gen) ---------------- */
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
    /* ручний приклад: MC0, W 4, unit 1e6 => normal x 600, y 8368; floor y 4068; perf x 1059, y 10944 */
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
    /* vcd: MC0 0, ACV 0, SH4 1, SH0 1 => порядок MC0, ACV, SH4, SH0; commit ACV і SH0 */
    CHECK(s.P.Order[0] == BCM_I_MC0 && s.P.Order[1] == BCM_I_ACV && s.P.Order[2] == BCM_I_SH4 && s.P.Order[3] == BCM_I_SH0,
          "order %u %u %u %u", s.P.Order[0], s.P.Order[1], s.P.Order[2], s.P.Order[3]);
    CHECK(s.P.Commit[BCM_I_ACV] == 1 && s.P.Commit[BCM_I_SH0] == 1 && s.P.Commit[BCM_I_MC0] == 0 && s.P.Commit[BCM_I_SH4] == 0, "commit");
    CHECK(s.P.Word[1][BCM_I_MC0] == LWord(2, 2400000, 8368000, 1000000, 4, 0), "plan word MC0");
    CHECK(s.P.Lkg[BCM_I_MC0] == s.P.Word[0][BCM_I_MC0] && s.P.LkgKnown == 0, "lkg = floor");
    /* «поточні голоси»: MC0 у TCS2 cmd3 */
    CHECK(s.P.CurAt[BCM_I_MC0] == ((2u << 8) | 3u) && s.P.CurData[BCM_I_MC0] == 0x60001111u, "cur vote MC0");
    CHECK(s.P.CurAt[BCM_I_SH4] == 0xFFFFFFFFu, "cur SH4 none");
    CHECK(s.P.NTcs == 9 && s.P.Ncpt == 16 && s.P.RscOk == 1, "rsc geometry");
}

static void TestWhitelist(void)
{
    unsigned int off, n = 0, j;
    for (off = 0; off < 0x4000; off += 4) {
        int exp = 0;
        if (off == BCM_T1 + BCM_T_CTRL || off == BCM_T1 + BCM_T_CMDEN) exp = 1;
        for (j = 0; j < 4; j++) if (off == BCM_T1 + BCM_C_MSGID(j) || off == BCM_T1 + BCM_C_ADDR(j) || off == BCM_T1 + BCM_C_DATA(j)) exp = 1;
        CHECK(BcmWlOk(BCM_W_RSC, off, BCM_ACC_WR, 0x12345678u) == exp, "WR 0x%x", off);
        CHECK(BcmWlOk(BCM_W_RSC, off, BCM_ACC_WR, BCM_IRQ_BIT) == (exp || off == BCM_R_IRQ_CLR), "WR irqclr 0x%x", off);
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
    /* IO без Wr (як gBcmIoRo драйвера): dry так само без помилок */
    {
        BCM_IO ro = kIo;
        ro.Wr = 0;
        BcmInit(&s, &ro, 0);
        CHECK(BcmDbScan(&s, gHdr, gRec) && BcmRscCheck(&s) && BcmReadState(&s) && BcmPlan(&s) && BcmApply(&s, 1), "ro dry");
        CHECK(gWrN == 0 && s.P.ErrAll == 0, "ro dry no writes");
        BcmInit(&s, &ro, 1);                                 /* Live без функції запису => помилка IO, а не запис */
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
        for (k = 0; k < BCM_N; k++) CHECK(VoteOf(kAddr[k]) == s.P.Word[l][k], "vote %u lvl %u", k, l);
        CHECK(gTrigN == 2 && s.P.Hw == l && s.P.LkgKnown == 1, "2 groups, hw");
        CHECK((gR[BCM_R_IRQ_ST / 4] & BCM_IRQ_BIT) == 0 && gR[(BCM_T1 + BCM_T_CTRL) / 4] == 0 && gR[(BCM_T1 + BCM_T_CMDEN) / 4] == 0, "clean");
        CHECK(gR[BCM_TR(2, BCM_C_DATA(3)) / 4] == 0x60001111u && gR[BCM_TR(0, BCM_C_ADDR(0)) / 4] == 0x30010u, "TCS0/2 untouched");
    }
    /* без IRQ: завершення за COMPL */
    kVcd[0] = kVcd[1] = kVcd[2] = kVcd[3] = 0;               /* одна група з 4 команд */
    World(0);
    gUseIrq = 0;
    CHECK(Prep(&s, 1) && BcmApply(&s, 1) == 1 && s.P.TDoneBy == BCM_DB_COMPL && gTrigN == 1, "compl path, one group");
    CHECK(s.P.Commit[BCM_I_ACV] == 1 && s.P.Commit[BCM_I_SH4] == 0 && s.P.Commit[BCM_I_SH0] == 0 && s.P.Commit[BCM_I_MC0] == 0, "commit last");
    CHECK(OnlyTcs1Writes(), "compl path writes");
    for (k = 0; k < BCM_N; k++) CHECK(VoteOf(kAddr[k]) == s.P.Word[1][k], "vote one group %u", k);
    /* без IRQ і другою транзакцією: старий COMPL => не відрізнити => тайм-аут (fail-closed) */
    CHECK(BcmApply(&s, 0) == 0 && s.P.ErrT == BCM_E_TMO, "stale COMPL without IRQ => timeout");
    kVcd[0] = 1; kVcd[1] = 1; kVcd[2] = 0; kVcd[3] = 0;
}

static void TestRollback(void)
{
    BCM_ST s;
    unsigned int k, w0;
    World(0);
    CHECK(Prep(&s, 1) && BcmApply(&s, BCM_LVL_FLOOR) == 1, "rb: floor first");
    /* друга група (SH4, SH0) бреше на readback DATA команди 1 після першого тригера нового Apply (уже 2 тригери) */
    gBadRbOff = BCM_T1 + BCM_C_DATA(1);
    gBadRbAtTrig = 3;
    w0 = gWrN;
    CHECK(BcmApply(&s, BCM_LVL_NORMAL) == 0, "rb: must fail");
    CHECK(s.P.ErrT == BCM_E_RB, "rb: latch %u", s.P.ErrT);
    CHECK(s.P.RbkN == 1 && s.P.RbkFail == 0, "rb: one rollback (%u/%u)", s.P.RbkN, s.P.RbkFail);
    for (k = 0; k < BCM_N; k++) CHECK(VoteOf(kAddr[k]) == s.P.Word[BCM_LVL_FLOOR][k], "rb: vote %u back to floor", k);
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
    gR[BCM_R_ID / 4] = 0x00030000u;                          /* v3 розкладка => відмова */
    BcmInit(&s, &kIo, 1);
    CHECK(BcmDbScan(&s, gHdr, gRec) && !BcmRscCheck(&s) && BcmApply(&s, 1) == 0 && gWrN == 0, "rsc v3");
    World(0);
    gR[BCM_R_CFG / 4] = (16u << 27) | (1u << 12);            /* 1 TCS => відмова */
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
    /* розрив серії */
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
    /* параметри */
    BcmCapInit(&c, 1, 650, 1, 680, 1, 30, 1, 5);
    CHECK(c.T1 == 650 && c.T2 == 680 && c.Hyst == 30 && c.MinS == 5, "custom");
    BcmCapInit(&c, 1, 650, 1, 660, 0, 0, 0, 0);
    CHECK(c.T1 == 750 && c.T2 == 800, "T2 < T1 + 2 => defaults");
    BcmCapInit(&c, 1, 800, 1, 790, 1, 1, 1, 1000);
    CHECK(c.T1 == 750 && c.T2 == 800 && c.Hyst == 50 && c.MinS == 10, "bad order / ranges => defaults");
    BcmCapInit(&c, 1, 1000, 0, 0, 0, 0, 0, 0);
    CHECK(c.T1 == 750, "T1 out of range");
    /* ціль */
    CHECK(BcmTarget(1, 0, 0, BCM_LVL_PERF) == 1 && BcmTarget(2, 0, 0, BCM_LVL_PERF) == 1 && BcmTarget(2, 1, 0, BCM_LVL_PERF) == 2, "target perf top");
    CHECK(BcmTarget(1, 0, 1, BCM_LVL_PERF) == 0 && BcmTarget(1, 0, 0, BCM_LVL_FLOOR) == 0 && BcmTarget(9, 0, 0, BCM_LVL_PERF) == 1, "target epoch/cap/bad");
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
    printf("bcmsim: %d перевірок, %d провалів\n", gChecks, gFail);
    return gFail ? 1 : 0;
}
