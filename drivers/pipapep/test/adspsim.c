// SPDX-License-Identifier: MIT
/*
 * adspsim.c -- host model of module 4 "ADSP rails" (3.0.0.30): fake cmd-db, MSGRAM + AOP, IPCC SEND_ID, TCS0 APPS
 * DRV2. The first half is the pure logic ../pepadsp.h; the second is the SAME ../pipapep_adsp.h with stand-ins for the WDK (the registry is a table
 * that survives a "boot"; mappings are pointers which the world turns back into physical addresses).
 * The world has its OWN whitelist by physical address (not PaWlOk): any access outside it, a write to a "read only"
 * mapping, a write to the TCS during a transaction, a trigger without the mode is a violation (gViol) and the test fails.
 *
 *   cc -std=gnu99 -O1 -Wall -Wextra -Wno-unused-function -DADSP_WR_ALLOWED=1 -o adspsim adspsim.c && ./adspsim   # everything
 *   cc ... -o adspoff adspsim.c && ./adspoff                                # like the driver: modes 2/3 only dry / without pepif
 *   cc ... -DADSP_WR_ALLOWED=1 -DADSP_BUILD_C -o adspc adspsim.c            # like the build for boot C: only the test key, no service
 *   cc ... -DADSP_WR_ALLOWED=1 -DADSP_BUILD_E -o adspe adspsim.c            # only the service key, no self test
 *   cc -fsyntax-only -DADSP_WR_ALLOWED=1 -DADSP_NO_KEYS adspsim.c           # MUST NOT compile (#error: permission without a key)
 * A build without the permission has no stand-ins WRITE_REGISTER_ULONG and PAGE_READWRITE at all: any use of them in
 * pipapep_adsp.h outside #if ADSP_WR_ALLOWED is a compile error.
 * Run together with the mutants: adspmut.py. Not part of the driver.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <setjmp.h>

/* ================================================================== the world */
#define W_DB    0x80860000u
#define W_MS    0x0C300000u
#define W_IPCC  0x0040800Cu
#define W_RSC   0x18220000u
#define W_TCS   0x18220D00u
#define UP      0x0000FFFFu
#define DOWN    0xFFFF0000u
#define EN      (1u << 16)
#define TRIG    (1u << 24)
#define COMPL   (1u << 16)
#define ISSUED  (1u << 8)
#define LCX_A   0x00030030u                                  /* as on pipa (dry, 5 Dec): lcx.lvl 0x30030, lmx.lvl 0x30040 */
#define LMX_A   0x00030040u

static unsigned char gDb[0x20000];
static unsigned int gMs[0x100], gT[16], gRscId, gRscCfg;
static unsigned long long gUs;
static struct { unsigned int pa, val; } gWl[1024];           /* all writes that reached the world */
static unsigned int gWlN, gRdN, gViol, gKickN, gCloseN, gMsgN, gTxN;
static char gViolWhy[96];
static char gMsg[8][65];
static struct { unsigned int addr, data; } gTx[32];
static unsigned int gAopDead, gTxnUs, gTxnDead, gStaleClr, gIrqLatch, gLag, gCorruptPa, gRdFailAt, gWrFailAt;
static unsigned int gBusy, gLagOff, gLagOld, gLagN, gCurA, gCurD, gBusyLag;
static unsigned long long gTxnEnd, gTxnStart;
static void (*gOnFirstWr)(void);
static unsigned int gNoCompl;                                /* 1 => a transaction ends with IRQ_STATUS b0 but WITHOUT COMPL in CMD_STATUS */
static unsigned int gNoIdle;                                /* 1 => STATUS stays not idle after a transaction (b0 = 0) */
static unsigned int gNoIrq;                                  /* 1 => a transaction ends WITHOUT IRQ_STATUS b0 (COMPL is there) */
static unsigned int gMsgLagUs, gMsgPend;                     /* the AOP takes a message late (diagnostics: time of the ack) */
static unsigned int gMsgLate;                                /* the AOP reached the mailbox and the length is already 0: the message was taken back, not carried out */
static unsigned long long gMsgAt;
static void AopMsg(unsigned int len);

static void Viol(const char *why)
{
    if (gViol++ == 0) snprintf(gViolWhy, sizeof(gViolWhy), "%s", why);
}

static unsigned int BoxOff(void) { return gMs[0x38 / 4]; }

static void Adv(void)
{
    if (gMsgPend && gUs >= gMsgAt) {
        gMsgPend = 0;
        if (gMs[BoxOff() / 4] != 0) AopMsg(gMs[BoxOff() / 4]);
        else gMsgLate++;                                     /* the sender took the message back (length 0) before the AOP read it */
    }
    if (gBusy && !gTxnDead && gUs >= gTxnEnd) {
        gBusy = 0;
        gT[15] |= gNoCompl ? ISSUED : (ISSUED | COMPL);
        gT[6] = gNoIdle ? 0 : 1;
        if (!gNoIrq) gT[1] |= 1;
        if (gTxN < 32) { gTx[gTxN].addr = gCurA; gTx[gTxN].data = gCurD; }
        gTxN++;
    }
}

/* An independent whitelist by physical address. */
static int WAllowed(unsigned int pa, int wr)
{
    unsigned int o;
    if (pa & 3u) return 0;
    if (pa >= W_DB && pa < W_DB + 0x20000u) return !wr;
    if (pa >= W_MS && pa < W_MS + 0x400u) {
        o = pa - W_MS;
        if (BoxOff() >= 0x3Cu && o >= BoxOff() && o < BoxOff() + 68u) return 1;
        if (!wr) return o <= 0x38u;
        return o == 0x10u || o == 0x18u || o == 0x24u || o == 0x2Cu;
    }
    if (pa == W_IPCC) return wr;
    if (pa == W_RSC || pa == W_RSC + 0x0Cu) return !wr;
    if (pa >= W_TCS && pa < W_TCS + 0x40u) {
        o = pa - W_TCS;
        if (!wr) return o == 0x00 || o == 0x04 || o == 0x10 || o == 0x14 || o == 0x18 || o == 0x1C || o == 0x30 || o == 0x34 ||
                        o == 0x38 || o == 0x3C;
        return o == 0x08 || o == 0x14 || o == 0x1C || o == 0x30 || o == 0x34 || o == 0x38;
    }
    return 0;
}

static int WorldRd(unsigned int pa, unsigned int *v)
{
    unsigned int o;
    Adv();
    *v = 0;
    if (!WAllowed(pa, 0)) { Viol("read outside the world whitelist"); return 1; }
    if (gRdFailAt && ++gRdN == gRdFailAt) return 0;
    if (!gRdFailAt) gRdN++;
    if (pa >= W_DB && pa < W_DB + 0x20000u) { memcpy(v, gDb + (pa - W_DB), 4); return 1; }
    if (pa >= W_MS && pa < W_MS + 0x400u) { *v = gMs[(pa - W_MS) / 4]; return 1; }
    if (pa == W_RSC) { *v = gRscId; return 1; }
    if (pa == W_RSC + 0x0Cu) { *v = gRscCfg; return 1; }
    o = pa - W_TCS;
    if (gLagN && o == gLagOff) { gLagN--; *v = gLagOld; return 1; }
    *v = gT[o / 4];
    if (o == 0x18 && gBusy && gUs < gTxnStart + gBusyLag) *v = 1;   /* STATUS has not shown "busy" yet */
    return 1;
}

static void Aop(void)
{
    unsigned int len;
    gKickN++;
    if (gMs[0x24 / 4] == DOWN) {
        gCloseN++;
    } else if (gMs[0x24 / 4] == UP && gMs[0x28 / 4] != UP) {
        if (gMs[0x10 / 4] != gMs[0x0C / 4]) Viol("UCORE_LINK_ACK is not a copy of UCORE_LINK");
        if (!(gAopDead & 1)) gMs[0x28 / 4] = UP;
    } else if (gMs[0x2C / 4] == UP && gMs[0x14 / 4] != UP) {
        if (!(gAopDead & 2)) gMs[0x14 / 4] = UP;
    } else if (gMs[0x18 / 4] == UP && gMs[0x30 / 4] != UP) {
        if (!(gAopDead & 4)) gMs[0x30 / 4] = UP;
    } else if ((len = gMs[BoxOff() / 4]) != 0) {
        if (gAopDead & 8) return;
        if (gMsgLagUs != 0) {
            gMsgPend = 1;
            gMsgAt = gUs + gMsgLagUs;
            return;
        }
        AopMsg(len);
    } else {
        Viol("kick with nothing to do");
    }
}

static void AopMsg(unsigned int len)
{
    unsigned int i;
    if (len != 64) Viol("message length is not 64");
    if (gMs[0x28 / 4] != UP || gMs[0x30 / 4] != UP || gMs[0x14 / 4] != UP) Viol("message on a closed channel");
    if (gMsgN < 8) {
        for (i = 0; i < 64; i++) gMsg[gMsgN][i] = (char)(gMs[(BoxOff() + 4 + i) / 4] >> (8 * (i & 3)));
        gMsg[gMsgN][64] = 0;
    }
    gMsgN++;
    gMs[BoxOff() / 4] = 0;
}

static int WorldWr(unsigned int pa, unsigned int val)
{
    unsigned int o, old;
    Adv();
    if (gWlN == 0 && gOnFirstWr) gOnFirstWr();
    if (!WAllowed(pa, 1)) { Viol("write outside the world whitelist"); return 1; }
    if (gWrFailAt && gWlN + 1 == gWrFailAt) return 0;
    if (gWlN < 1024) { gWl[gWlN].pa = pa; gWl[gWlN].val = val; }
    gWlN++;
    if (pa == gCorruptPa) val ^= 0x100u;
    if (pa == W_IPCC) {
        if (val != 0) Viol("SEND_ID value is not 0");        /* (IPCC_CLIENT_AOP 0 << 16) | IPCC_MPROC_SIGNAL_GLINK_QMP 0 */
        Aop();
        return 1;
    }
    if (pa >= W_MS && pa < W_MS + 0x400u) { gMs[(pa - W_MS) / 4] = val; return 1; }
    o = pa - W_TCS;
    if (gBusy) Viol("TCS write while the transaction is in flight");
    old = gT[o / 4];
    gLagOff = o; gLagOld = old; gLagN = gLag;
    if (o == 0x08) { gT[1] &= ~val; return 1; }
    gT[o / 4] = val;
    if (o == 0x14 && (val & TRIG) && !(old & TRIG)) {
        if (!(old & EN) || !(val & EN)) Viol("trigger without AMC mode enabled first");
        if (!(gT[7] & 1)) Viol("trigger without CMD_ENABLE");
        if (gT[7] != 1) Viol("more than command 0 enabled");
        if (gT[12] != 0x10108u) Viol("MSGID is not LEN 8 | RESP_REQ | WRITE");
        gBusy = 1;
        gTxnStart = gUs;
        gTxnEnd = gUs + gTxnUs;
        gT[6] = 0;
        if (gStaleClr) gT[15] = 0;
        gT[15] |= ISSUED;
        gCurA = gT[13];
        gCurD = gT[14];
        gLagN = 0;
    }
    return 1;
}

static void Put16(unsigned char *p, unsigned int v) { p[0] = (unsigned char)v; p[1] = (unsigned char)(v >> 8); }
static void Put32(unsigned char *p, unsigned int v) { Put16(p, v & 0xFFFF); Put16(p + 2, v >> 16); }

static const unsigned short kLcx[8] = { 0, 16, 48, 64, 128, 192, 256, 384 };      /* the top is index 7 (vlvl 384) */
static const unsigned short kLmx[6] = { 0, 48, 64, 128, 256, 416 };               /* the top is index 5 */

/* cmd-db: an ARC header (slv 3) with cx/mx/lcx/lmx and a VRM one (slv 4) with smpa4. The aux of the rails is padded with zeros to 16 levels. */
#define DB_NO_LMX   1u
#define DB_DUP_DIFF 2u
#define DB_SAME_A   4u
#define DB_BAD_SLV  8u
static void DbEnt(unsigned int ent, unsigned int i, const char *id, unsigned int addr, unsigned int len, unsigned int off)
{
    unsigned char *e = gDb + 144 + ent + 24 * i;
    memset(e, 0, 24);
    memcpy(e, id, strlen(id));
    Put32(e + 16, addr);
    Put16(e + 20, len);
    Put16(e + 22, off);
}
static void DbAux(unsigned int at, const unsigned short *v, unsigned int n)
{
    unsigned int i;
    memset(gDb + 144 + at, 0, 32);
    for (i = 0; i < n; i++) Put16(gDb + 144 + at + 2 * i, v[i]);
}
static void BuildDb(unsigned int f, const unsigned short *lcx, unsigned int nl, unsigned int lcxLen)
{
    unsigned int n = 0, aux = 6 * 24;
    memset(gDb, 0, sizeof(gDb));
    Put32(gDb, 0x00010000u);
    gDb[4] = 0xDB; gDb[5] = 0x30; gDb[6] = 0x03; gDb[7] = 0x0C;
    DbEnt(0, n++, "cx.lvl", 0x30000u, 32, 0);
    DbEnt(0, n++, "mx.lvl", 0x30010u, 32, 0);
    DbEnt(0, n++, "lcx.lvl", (f & DB_BAD_SLV) ? 0x40080u : LCX_A, lcxLen, 32);
    if (!(f & DB_NO_LMX)) DbEnt(0, n++, "lmx.lvl", (f & DB_SAME_A) ? LCX_A : LMX_A, 32, 64);
    if (f & DB_DUP_DIFF) DbEnt(0, n++, "lcx.lvl", 0x300A0u, 32, 32);
    Put16(gDb + 8, 3); Put16(gDb + 10, 0); Put16(gDb + 12, aux); Put16(gDb + 14, n);
    DbAux(aux, kLcx, 8);
    DbAux(aux + 32, lcx, nl);
    DbAux(aux + 64, kLmx, 6);
    DbEnt(aux + 96, 0, "smpa4", 0x40000u, 0, 0);
    Put16(gDb + 24, 4); Put16(gDb + 26, aux + 96); Put16(gDb + 28, aux + 96 + 24); Put16(gDb + 30, 1);
}

#define Q_FREE 0
#define Q_UP   1
#define Q_PART 2
#define Q_FOREIGN 3
#define Q_PIPA 4                                             /* as dry showed on pipa: ULINK = UP, the other 7 state words DOWN */
static void WorldReset(int q)
{
    memset(gMs, 0, sizeof(gMs));
    memset(gT, 0, sizeof(gT));
    gMs[0] = 0x4D41494Cu; gMs[1] = 1; gMs[0x0C / 4] = UP; gMs[0x34 / 4] = 0x100; gMs[0x38 / 4] = 0x100;
    gMs[0x1C / 4] = 0x100; gMs[0x20 / 4] = 0x200;
    if (q == Q_UP) gMs[0x10 / 4] = gMs[0x14 / 4] = gMs[0x18 / 4] = gMs[0x24 / 4] = gMs[0x28 / 4] = gMs[0x2C / 4] = gMs[0x30 / 4] = UP;
    if (q == Q_PART) gMs[0x14 / 4] = UP;
    if (q == Q_FOREIGN) gMs[0x2C / 4] = 1;
    if (q == Q_PIPA) gMs[0x10 / 4] = gMs[0x14 / 4] = gMs[0x18 / 4] = gMs[0x24 / 4] = gMs[0x28 / 4] = gMs[0x2C / 4] = gMs[0x30 / 4] = DOWN;
    gT[6] = 1;
    gRscId = 0x00020700u;
    gRscCfg = (16u << 27) | (9u << 12);
    gUs = 1000000; gWlN = gRdN = gViol = gKickN = gCloseN = gMsgN = gTxN = 0;
    gAopDead = gTxnDead = gIrqLatch = gLag = gCorruptPa = gRdFailAt = gWrFailAt = gBusy = gLagN = gBusyLag = 0;
    gTxnUs = 300; gStaleClr = 1;
    gOnFirstWr = NULL;
    gMsgLagUs = gMsgPend = gMsgLate = gNoIrq = gNoCompl = gNoIdle = 0;
    BuildDb(0, kLcx, 8, 32);
}

static int gFail, gChecks;
#define CHECK(c, ...) do { gChecks++; if (!(c)) { gFail++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); \
                           printf("\n"); } } while (0)
#define NOVIOL() CHECK(gViol == 0, "world violation: %s (%u)", gViolWhy, gViol)

/* ================================================================== 1. pure logic */
#include "../pepadsp.h"

static const unsigned int kBase[PA_W_N] = { W_DB, W_MS, W_IPCC, W_TCS, W_RSC };
static int SimRd(void *c, unsigned int w, unsigned int off, unsigned int *v) { (void)c; return WorldRd(kBase[w] + off, v); }
static int SimWr(void *c, unsigned int w, unsigned int off, unsigned int v) { (void)c; return WorldWr(kBase[w] + off, v); }
static void SimWait(void *c, unsigned int us) { (void)c; gUs += us; Adv(); }
static unsigned int SimNow(void *c) { (void)c; return (unsigned int)(gUs / 1000); }
static const PA_IO kIo = { NULL, SimRd, SimWr, SimWait, SimNow };

static unsigned int gHdr[36];
static RPDB_REC gRec[RPDB_REC_MAX];
static PA_ST S;

static void Start(int q, unsigned int live)                  /* the world + an instance with rails and RSC */
{
    WorldReset(q);
    PaInit(&S, &kIo, live);
    CHECK(PaRailsScan(&S, gHdr, gRec) == 1, "rails scan");
    CHECK(PaRscCheck(&S) == 1, "rsc check");
}
static unsigned int WrIn(unsigned int lo, unsigned int n)    /* writes to the world in the range [lo, lo + n) */
{
    unsigned int i, c = 0;
    for (i = 0; i < gWlN && i < 1024; i++) if (gWl[i].pa >= lo && gWl[i].pa - lo < n) c++;
    return c;
}
static unsigned int QWr(void) { return WrIn(W_MS, 0x400) + WrIn(W_IPCC, 4); }
static unsigned int TWr(void) { return WrIn(W_TCS, 0x40); }
static void UpAll(unsigned int live)                         /* on + vote top/top from the ADSP */
{
    Start(Q_FREE, live);
    CHECK(PaLoad(&S, 0, 1, 0) == PA_R_OK, "load on");
    CHECK(PaVote(&S, 0, PA_LVL_TOP, PA_LVL_TOP) == PA_R_OK, "vote top");
}

static void TestWhitelist(void)
{
    static const unsigned int forb[][2] = { { 0x03DA0000u, 4 }, { 0x03DA2000u, 0x6000 }, { 0x0B295500u, 4 } };
    static const unsigned int span[PA_W_N] = { 0x20000, 0x400, 4, 0x40, 0x10 };
    unsigned int w, off, acc, i, n = 0;

    WorldReset(Q_FREE);
    for (w = 0; w < PA_W_N + 2; w++) {
        for (off = 0; off < 0x21000; off += (w == 0 && off >= 0x100 && off < 0x1FF00) ? 0x3FC : 1) {
            for (acc = 0; acc <= 3; acc++) {
                int exp = (w < PA_W_N && (acc == 1 || acc == 2) && off < span[w]) ? WAllowed(kBase[w] + off, acc == 2) : 0;
                int got = PaWlOk(w, off, acc, 0x100, 0x100);
                if (got != exp) n++;
            }
        }
    }
    CHECK(n == 0, "whitelist differs from the world table in %u places", n);
    CHECK(PaWlOk(PA_W_MSGRAM, 0x100, PA_ACC_WR, 0, 0) == 0 && PaWlOk(PA_W_MSGRAM, 0x100, PA_ACC_RD, 0, 0) == 0, "no mailbox before geometry");
    CHECK(PaWlOk(PA_W_MSGRAM, 0x140, PA_ACC_WR, 0x100, 0x100) == 1 && PaWlOk(PA_W_MSGRAM, 0x144, PA_ACC_WR, 0x100, 0x100) == 0, "mailbox is 68 bytes");
    CHECK(PaWlOk(PA_W_MSGRAM, 0x120, PA_ACC_WR, 0x100, 0x20) == 0, "mailbox bounded by its size");
    CHECK(PaWlOk(PA_W_IPCC, 0, PA_ACC_RD, 0, 0) == 0 && PaWlOk(PA_W_IPCC, 4, PA_ACC_WR, 0, 0) == 0, "ipcc: write of SEND_ID only");
    CHECK(PaWlOk(PA_W_TCS, PA_T_IRQ_EN, PA_ACC_WR, 0, 0) == 0 && PaWlOk(PA_W_TCS, PA_T_WAITC, PA_ACC_WR, 0, 0) == 0 &&
          PaWlOk(PA_W_TCS, 0x44, PA_ACC_WR, 0, 0) == 0 && PaWlOk(PA_W_TCS, 0x2A0 + PA_T_CTRL, PA_ACC_WR, 0, 0) == 0, "tcs0 cmd0 only");
    for (i = 0; i < 3; i++) {
        for (w = 0; w < PA_W_N; w++) {
            CHECK(forb[i][0] + forb[i][1] <= kBase[w] || kBase[w] + span[w] <= forb[i][0], "window %u overlaps a forbidden range", w);
        }
    }
    CHECK(PA_CMDDB_PHYS == W_DB && PA_MSGRAM_PHYS == W_MS && PA_IPCC_SEND == W_IPCC && PA_TCS_PHYS == W_TCS && PA_RSC_PHYS == W_RSC, "bases");
    /* an attempt outside the list through PaRd/PaWr: the world does not see it, latch */
    PaInit(&S, &kIo, 1);
    CHECK(PaWr(&S, PA_W_TCS, PA_T_IRQ_EN, 1) == 0 && S.P.ErrAll == PA_E_WL && gWlN == 0, "bad write refused before the world");
    CHECK(PaWr(&S, PA_W_IPCC, 0, 0) == 0 && gWlN == 0, "latched: nothing more is written");
    PaInit(&S, &kIo, 1);
    off = gRdN;
    CHECK(PaRd(&S, PA_W_IPCC, 4, &w) == 0 && S.P.ErrAll == PA_E_WL && gRdN == off, "bad read refused before the world");
    NOVIOL();
}

static void TestLevels(void)
{
    unsigned char a[40];
    unsigned int i;
    memset(a, 0, sizeof(a));
    for (i = 0; i < 8; i++) Put16(a + 2 * i, kLcx[i]);
    CHECK(PaLvlCount(a, 16) == 8, "8 levels");
    CHECK(PaLvlCount(a, 32) == 8, "zero padding is dropped (%u)", PaLvlCount(a, 32));
    CHECK(PaLvlCount(a, 15) == 0 && PaLvlCount(a, 0) == 0 && PaLvlCount(a, 34) == 0 && PaLvlCount(0, 16) == 0, "bad lengths");
    CHECK(PaLvlCount(a, 2) == 0, "one level is not a table");
    Put16(a + 6, 48);
    CHECK(PaLvlCount(a, 16) == 0, "not increasing");
    for (i = 0; i < 16; i++) Put16(a + 2 * i, i * 16);
    CHECK(PaLvlCount(a, 32) == 16, "16 levels");

    Start(Q_FREE, 0);
    CHECK(S.P.RAddr[0] == LCX_A && S.P.RAddr[1] == LMX_A && S.P.RCnt[0] == 8 && S.P.RTop[0] == 7 && S.P.RCnt[1] == 6 && S.P.RTop[1] == 5,
          "rails: %x/%u %x/%u", S.P.RAddr[0], S.P.RTop[0], S.P.RAddr[1], S.P.RTop[1]);
    CHECK(gWlN == 0, "scan writes nothing");
    {
        static const unsigned int f[4] = { DB_NO_LMX, DB_DUP_DIFF, DB_SAME_A, DB_BAD_SLV };
        for (i = 0; i < 4; i++) {
            WorldReset(Q_FREE);
            BuildDb(f[i], kLcx, 8, 32);
            PaInit(&S, &kIo, 1);
            CHECK(PaRailsScan(&S, gHdr, gRec) == 0, "bad cmd-db %u accepted", i);
            (void)PaRscCheck(&S);
            CHECK(PaVote(&S, 0, PA_LVL_TOP, PA_LVL_TOP) != PA_R_OK && gWlN == 0, "bad cmd-db %u: vote must not write", i);
        }
    }
    PaInit(&S, &kIo, 1);                                     /* PaRailSet alone (without RpDbScan): foreign slave, address, flag */
    CHECK(PaRailSet(&S, 0, 1, LCX_A, a, 32) == 1 && S.P.RTop[0] == 15, "rail set");
    CHECK(PaRailSet(&S, 0, 1, 0x40080u, a, 32) == 0 && S.P.RCnt[0] == 0, "VRM address is not a rail");
    CHECK(PaRailSet(&S, 0, 1, LCX_A + 2, a, 32) == 0 && PaRailSet(&S, 0, 1, 0, a, 32) == 0 && PaRailSet(&S, 0, 0, LCX_A, a, 32) == 0, "bad address / unusable");
    WorldReset(Q_FREE);
    BuildDb(0, kLcx, 8, 31);                                 /* odd length of the aux */
    PaInit(&S, &kIo, 1);
    CHECK(PaRailsScan(&S, gHdr, gRec) == 0 && S.P.RCnt[0] == 0, "odd aux length");
    gDb[4] = 0;                                              /* not a cmd-db */
    PaInit(&S, &kIo, 1);
    CHECK(PaRailsScan(&S, gHdr, gRec) == 0 && S.P.DbRc == RPDB_E_MAGIC, "bad magic");
    NOVIOL();
}

static void TestRsc(void)
{
    static const unsigned int id[3] = { 0x00030000u, 0x00010700u, 0x00040300u };
    unsigned int i;
    for (i = 0; i < 4; i++) {
        WorldReset(Q_FREE);
        if (i < 3) gRscId = id[i]; else gRscCfg = 16u << 27;  /* DRV2 has no TCS */
        PaInit(&S, &kIo, 1);
        (void)PaRailsScan(&S, gHdr, gRec);
        CHECK(PaRscCheck(&S) == 0 && S.P.ErrT == PA_E_RSC, "rsc case %u accepted", i);
        CHECK(PaVote(&S, 0, PA_LVL_TOP, PA_LVL_TOP) == PA_R_FAIL && gWlN == 0, "rsc case %u: vote must not write", i);
    }
    WorldReset(Q_FREE);
    PaInit(&S, &kIo, 1);
    (void)PaRailsScan(&S, gHdr, gRec);
    CHECK(PaVote(&S, 0, PA_LVL_TOP, PA_LVL_TOP) == PA_R_FAIL && gWlN == 0, "no vote before the rsc check");
    NOVIOL();
}

static void TestClassify(void)
{
    unsigned int a[15], b[15];
    WorldReset(Q_FREE); memcpy(a, gMs, 60); memcpy(b, a, 60);
    CHECK(PaQmpClassify(a, b, 0) == PA_QS_FREE, "free");
    a[3] = b[3] = 0; CHECK(PaQmpClassify(a, b, 0) == PA_QS_FREE, "free, ulink 0");
    a[9] = b[9] = DOWN; a[11] = b[11] = DOWN; CHECK(PaQmpClassify(a, b, 0) == PA_QS_FREE, "free, closed");
    CHECK(PaQmpClassify(a, b, 64) == PA_QS_BOXBUSY, "box busy");
    b[10] = UP; CHECK(PaQmpClassify(a, b, 0) == PA_QS_MOVING, "moving");
    a[10] = UP; CHECK(PaQmpClassify(a, b, 0) == PA_QS_PART, "partial");
    a[10] = b[10] = 7; CHECK(PaQmpClassify(a, b, 0) == PA_QS_FOREIGN, "foreign");
    WorldReset(Q_UP); memcpy(a, gMs, 60); memcpy(b, a, 60);
    CHECK(PaQmpClassify(a, b, 0) == PA_QS_UP, "all up");
    a[6] = b[6] = 0; CHECK(PaQmpClassify(a, b, 0) == PA_QS_PART, "seven of eight");
    memcpy(a, gMs, 60); memcpy(b, a, 60);
    a[0] = b[0] = 0; CHECK(PaQmpClassify(a, b, 0) == PA_QS_DESC, "magic");
    a[0] = b[0] = PA_Q_MAGIC; a[1] = b[1] = 2; CHECK(PaQmpClassify(a, b, 0) == PA_QS_DESC, "version");
    a[1] = b[1] = 1; a[14] = b[14] = 0x38; CHECK(PaQmpClassify(a, b, 0) == PA_QS_DESC, "offset inside the descriptor");
    a[14] = b[14] = 0x3C2; CHECK(PaQmpClassify(a, b, 0) == PA_QS_DESC, "offset unaligned");
    a[14] = b[14] = 0x3C0; a[13] = b[13] = 0x44; CHECK(PaQmpClassify(a, b, 0) == PA_QS_DESC, "box past the window");
    a[14] = b[14] = 0x100; a[13] = b[13] = 0x40; CHECK(PaQmpClassify(a, b, 0) == PA_QS_DESC, "box too small");
}

static void TestHappy(void)
{
    static const unsigned int hs[7][2] = { { W_MS + 0x10, UP }, { W_MS + 0x24, UP }, { W_IPCC, 0 }, { W_MS + 0x2C, UP },
                                           { W_IPCC, 0 }, { W_MS + 0x18, UP }, { W_IPCC, 0 } };
    unsigned int i, ok = 1, w0;

    Start(Q_FREE, 1);
    CHECK(PaLoad(&S, PA_CL_ADSP, 1, 0) == PA_R_OK && S.P.QOpen == 1 && S.P.QLoad == 1, "load on (%x)", S.P.ErrAt);
    for (i = 0; i < 7; i++) if (gWl[i].pa != hs[i][0] || gWl[i].val != hs[i][1]) ok = 0;
    CHECK(ok && gWlN == 25, "handshake order, 25 writes (%u)", gWlN);
    for (i = 0; i < 16; i++) if (gWl[7 + i].pa != W_MS + 0x104 + 4 * i) ok = 0;
    CHECK(ok && gWl[23].pa == W_MS + 0x100 && gWl[23].val == 64 && gWl[24].pa == W_IPCC, "text, then length, then kick");
    CHECK(gMsgN == 1 && strcmp(gMsg[0], "{class: image, res: load_state, name: adsp, val: on}") == 0, "message: '%s'", gMsg[0]);
    CHECK(gKickN == 4 && gCloseN == 0 && TWr() == 0, "4 kicks, no TCS");
    CHECK(PaLoad(&S, 1, 1, 0) == PA_R_ARG && PaLoad(&S, 2, 0, 0) == PA_R_ARG && gWlN == 25, "load_state: ADSP only");

    w0 = gWlN;
    CHECK(PaVote(&S, PA_CL_ADSP, PA_LVL_TOP, PA_LVL_TOP) == PA_R_OK, "vote top (%x)", S.P.ErrAt);
    CHECK(gTxN == 2 && gTx[0].addr == LCX_A && gTx[0].data == 7 && gTx[1].addr == LMX_A && gTx[1].data == 5,
          "hlvl index in TCS: %x=%u %x=%u", gTx[0].addr, gTx[0].data, gTx[1].addr, gTx[1].data);
    CHECK(gTx[0].data != 384 && gTx[1].data != 416, "vlvl must never reach the TCS");
    CHECK(S.P.Hw[0] == 7 && S.P.Hw[1] == 5 && gT[5] == 0 && gT[7] == 0 && gT[6] == 1, "TCS left clean and idle");
    CHECK(gWlN - w0 == 22 && QWr() == 25 && WrIn(W_TCS + 0x08, 4) == 2, "11 TCS writes per rail: 10 + the existing IRQ_CLEAR of the completion bit");
    CHECK(gWl[w0].pa == W_TCS + 0x30 && gWl[w0].val == 0x10108 && gWl[w0 + 1].pa == W_TCS + 0x34 && gWl[w0 + 2].pa == W_TCS + 0x38 &&
          gWl[w0 + 3].pa == W_TCS + 0x1C && gWl[w0 + 6].val == (EN | TRIG) && gWl[w0 + 7].val == EN && gWl[w0 + 8].val == 0 &&
          gWl[w0 + 9].pa == W_TCS + 0x1C && gWl[w0 + 9].val == 0, "TCS order");
    w0 = gWlN;
    CHECK(PaVote(&S, 0, PA_LVL_TOP, PA_LVL_TOP) == PA_R_OK && gWlN == w0, "same vote: no TCS write");
    CHECK(PaVote(&S, 1, 3, 2) == PA_R_OK && gWlN == w0 && S.P.Agg[0] == 7, "lower vote of another client: no TCS write");
    CHECK(PaVote(&S, 0, 8, 0) == PA_R_ARG && PaVote(&S, 0, 0, 6) == PA_R_ARG && PaVote(&S, 2, 0, 0) == PA_R_ARG && gWlN == w0 &&
          S.P.Lvl[0][0] == 7, "index >= rows refused");
    CHECK(PaVote(&S, 0, 384, 5) == PA_R_ARG && gWlN == w0, "a vlvl passed as a level is refused");
    CHECK(PaDrop(&S, 0, PA_DR_PREAUTH) == PA_R_OK && gTxN == 4 && gTx[2].addr == LCX_A && gTx[2].data == 3 && gTx[3].data == 2,
          "drop of ADSP falls to SLPI's level");
    CHECK(PaVote(&S, 0, 7, 5) == PA_R_OK && gTxN == 6 && gTx[4].data == 7, "explicit top index accepted");
    w0 = gWlN;
    CHECK(PaDrop(&S, 1, PA_DR_PREAUTH) == PA_R_OK && gWlN == w0, "SLPI drop under ADSP top: nothing");
    CHECK(PaDrop(&S, 0, PA_DR_PREAUTH) == PA_R_OK && gTxN == 8 && gTx[6].data == 0 && gTx[7].data == 0 && gT[1] == 0 &&
          WrIn(W_TCS + 0x08, 4) == 8, "IRQ_CLEAR: one per transaction (the completion bit is always latched)");
    NOVIOL();

    /* descriptor as on pipa (ULINK = UP, the rest DOWN) => "free" => the same full handshake as with zeros */
    Start(Q_PIPA, 1);
    CHECK(PaLoad(&S, PA_CL_ADSP, 1, 0) == PA_R_OK && S.P.QState == PA_QS_FREE && S.P.QOpen == 1 && S.P.QStep == 4 && S.P.QLoad == 1, "pipa descriptor: full handshake");
    ok = 1;
    for (i = 0; i < 7; i++) if (gWl[i].pa != hs[i][0] || gWl[i].val != hs[i][1]) ok = 0;
    CHECK(ok && gWlN == 25 && gKickN == 4 && gMsgN == 1 && gCloseN == 0, "pipa descriptor: same 25 writes, 4 kicks (%u, %u)", gWlN, gKickN);
    CHECK(gMs[0x10 / 4] == UP && gMs[0x24 / 4] == UP && gMs[0x28 / 4] == UP && gMs[0x2C / 4] == UP && gMs[0x14 / 4] == UP && gMs[0x18 / 4] == UP &&
          gMs[0x30 / 4] == UP, "pipa descriptor: all eight state words UP after the handshake");
    CHECK(PA_IPCC_VAL == 0 && PA_IPCC_SEND == 0x00408000u + 0x0Cu, "IPCC: SEND_ID = base + 0x0C, value (AOP 0 << 16) | GLINK_QMP 0");
    CHECK(PaLoad(&S, PA_CL_ADSP, 0, 0) == PA_R_OK && S.P.QLoad == 2 && gMsgN == 2 && gWlN == 43 && gKickN == 5 &&
          strcmp(gMsg[1], "{class: image, res: load_state, name: adsp, val: off}") == 0, "off: 16 text words, length 64, one kick ('%s')", gMsg[1]);
    CHECK(gWl[41].pa == W_MS + 0x100 && gWl[41].val == 64 && gWl[42].pa == W_IPCC && gWl[42].val == 0 && gMs[0x100 / 4] == 0, "off: length, kick, AOP took it");
    NOVIOL();

    /* "all UP": without the permission a refusal without writes; with it -- no handshake */
    Start(Q_UP, 1);
    CHECK(PaLoad(&S, 0, 1, 0) == PA_R_FAIL && S.P.ErrQ == PA_E_QSTATE && gWlN == 0, "all-UP channel refused without AdspUpOk");
    Start(Q_UP, 1);
    CHECK(PaLoad(&S, 0, 1, 1) == PA_R_OK && S.P.QOpen == 2 && gWlN == 18 && gKickN == 1 && gMsgN == 1, "adopted channel: message only");
    NOVIOL();
}

/* After Drop/Load nothing may change in the world. */
#define QUIET(expr, res, what) do { unsigned int w0_ = gWlN; unsigned int r_ = (expr); \
        CHECK(r_ == (res) && gWlN == w0_, "%s: rc %u, %u world writes", what, r_, gWlN - w0_); } while (0)

static void TestDrop(void)
{
    unsigned int w0, r;

    /* no pin: Drop -- only the votes; off -- separately */
    UpAll(1);
    w0 = gWlN;
    CHECK(PaDrop(&S, 0, PA_DR_PREAUTH) == PA_R_OK && gTxN == 4 && gTx[2].data == 0 && gTx[3].data == 0, "preauth drop");
    CHECK(QWr() == 25 && gMsgN == 1 && gWlN - w0 == 22, "Drop must never send load_state off (%u msgs)", gMsgN);
    CHECK(PaLoad(&S, 0, 0, 0) == PA_R_OK && gMsgN == 2 && strcmp(gMsg[1], "{class: image, res: load_state, name: adsp, val: off}") == 0,
          "separate off: '%s'", gMsg[1]);
    QUIET(PaLoad(&S, 0, 0, 0), PA_R_OK, "second off is a no-op");
    NOVIOL();

    /* pin: PREAUTH, off, automatic release -- refused without writes */
    UpAll(1);
    CHECK(PaPin(&S, 0) == PA_R_OK && PaPin(&S, 2) == PA_R_ARG, "pin");
    QUIET(PaDrop(&S, 0, PA_DR_PREAUTH), PA_R_PIN, "Drop(PREAUTH) under pin");
    QUIET(PaLoad(&S, 0, 0, 0), PA_R_PIN, "load off under pin");
    QUIET((PaAutoDrop(&S), 0u), 0u, "auto drop under pin");
    CHECK(S.P.Hw[0] == 7 && S.P.QLoad == 1 && S.P.PinSkipN == 4, "still voted and on (%u)", S.P.PinSkipN);
    /* AUTH_DENIED: pin removed, votes; off -- separately and now allowed */
    w0 = gMsgN;
    CHECK(PaDrop(&S, 0, PA_DR_AUTHFAIL) == PA_R_OK && gTxN == 4 && gTx[3].data == 0 && gMsgN == w0 && S.P.Pin == 0, "authfail drop");
    CHECK(PaLoad(&S, 0, 0, 0) == PA_R_OK && gMsgN == 2, "off after AUTH_DENIED");
    NOVIOL();

    /* TIMEOUT / UNSURE: nothing released, from then on everything but HANDOVER is forbidden */
    for (r = PA_DR_TIMEOUT; r <= PA_DR_UNSURE; r++) {
        UpAll(1);
        if (r == PA_DR_TIMEOUT) (void)PaPin(&S, 0);          /* UNSURE -- even without a pin before */
        QUIET(PaDrop(&S, 0, r), PA_R_KEPT, "Drop(TIMEOUT/UNSURE) keeps everything");
        QUIET(PaDrop(&S, 0, PA_DR_AUTHFAIL), PA_R_PIN, "AUTHFAIL after hold");
        QUIET(PaDrop(&S, 0, PA_DR_PREAUTH), PA_R_PIN, "PREAUTH after hold");
        QUIET(PaLoad(&S, 0, 0, 0), PA_R_PIN, "off after hold");
        QUIET((PaAutoDrop(&S), 0u), 0u, "auto drop after hold");
        CHECK(S.P.Hw[0] == 7 && S.P.Hw[1] == 5 && S.P.QLoad == 1 && S.P.KeepN == 1 && gTxN == 2 && gMsgN == 1, "reason %u: kept", r);
        NOVIOL();
    }

    /* HANDOVER: only the votes; load_state on until shutdown */
    UpAll(1);
    (void)PaPin(&S, 0);
    w0 = QWr();
    CHECK(PaDrop(&S, 0, PA_DR_HANDOVER) == PA_R_OK && gTxN == 4 && gTx[2].data == 0 && gTx[3].data == 0 && QWr() == w0 && gMsgN == 1,
          "handover: votes only");
    QUIET(PaLoad(&S, 0, 0, 0), PA_R_PIN, "off after handover");
    QUIET((PaAutoDrop(&S), 0u), 0u, "auto drop after handover");
    QUIET(PaDrop(&S, 0, PA_DR_AUTHFAIL), PA_R_PIN, "AUTHFAIL after handover");
    CHECK(S.P.QLoad == 1, "load_state stays on");
    NOVIOL();

    /* automatic release without a pin: votes, then off */
    UpAll(1);
    PaAutoDrop(&S);
    CHECK(gTxN == 4 && gTx[2].data == 0 && gTx[3].data == 0 && gMsgN == 2 && strstr(gMsg[1], "val: off}") != NULL && S.P.QLoad == 2,
          "auto drop without pin");
    w0 = gWlN;
    CHECK(gWl[w0 - 1].pa == W_IPCC && gWl[w0 - 19].pa == W_TCS + 0x08 && gWl[w0 - 20].pa == W_TCS + 0x1C, "votes first, then off");
    QUIET((PaAutoDrop(&S), 0u), 0u, "second auto drop");
    NOVIOL();

    UpAll(1);
    QUIET(PaDrop(&S, 0, 0), PA_R_ARG, "reason 0");
    QUIET(PaDrop(&S, 0, 6), PA_R_ARG, "reason 6");
    QUIET(PaDrop(&S, 2, PA_DR_PREAUTH), PA_R_ARG, "client 2");
    Start(Q_FREE, 1);
    QUIET(PaDrop(&S, 0, PA_DR_PREAUTH), PA_R_OK, "drop with nothing voted");
    QUIET(PaDrop(&S, 0, PA_DR_HANDOVER), PA_R_OK, "handover with nothing voted");
    NOVIOL();
}

static void TestDry(void)
{
    static PA_ST L;
    unsigned int i, ok = 1, rd;

    Start(Q_FREE, 1);                                        /* reference: a live run */
    CHECK(PaLoad(&S, 0, 1, 0) == PA_R_OK && PaVote(&S, 0, PA_LVL_TOP, PA_LVL_TOP) == PA_R_OK, "live reference");
    L = S;
    {
        static struct { unsigned int pa, val; } ref[64];
        unsigned int n = 0, k;
        for (k = 0; k < gWlN && k < 64; k++) if (gWl[k].pa != W_TCS + 0x08) { ref[n].pa = gWl[k].pa; ref[n++].val = gWl[k].val; }   /* the IRQ_CLEAR of the live run is not in the plan: only the clean-up after IRQ_STATUS writes it */
        WorldReset(Q_FREE);
        gT[13] = 0x00030010u; gT[14] = 0x000000C0u;          /* rest of the previous command in TCS0 cmd0 (ADDR / DATA) */
        PaInit(&S, &kIo, 0);
        (void)PaRailsScan(&S, gHdr, gRec);
        rd = gRdN;
        PaDryPlan(&S, 0);
        CHECK(S.P.TPreAddr == 0x00030010u && S.P.TPreData == 0x000000C0u && gT[13] == 0x00030010u && gT[14] == 0x000000C0u,
              "dry: leftover ADDR / DATA of TCS0 are read into the report (%x / %x)", S.P.TPreAddr, S.P.TPreData);
        CHECK(sizeof(PA_PUB) == 1256 && (char *)&S.P.TPreAddr - (char *)&S.P == 1248 && (char *)&S.P.RingBy[0] - (char *)&S.P == 1216,
              "PA_PUB: 1256 bytes, new fields at the very end (%u)", (unsigned int)sizeof(PA_PUB));
        CHECK(gWlN == 0 && gKickN == 0 && gTxN == 0 && gMsgN == 0, "dry: not a single write reached the world (%u)", gWlN);
        CHECK(gRdN > rd && S.P.NWr[1] + S.P.NWr[2] + S.P.NWr[3] == 0, "dry reads, never writes");
        CHECK(S.P.PlanN == n && n == 45, "plan has as many writes as the live run (%u vs %u)", S.P.PlanN, n);
        for (i = 0; i < n && i < 64; i++) {
            if (kBase[S.P.Plan[i].At >> 28] + (S.P.Plan[i].At & 0xFFFFFFF) != ref[i].pa || S.P.Plan[i].Val != ref[i].val) ok = 0;
        }
        CHECK(ok, "plan equals the live write log");
        CHECK(PaDryClean(&S.P, 0) == 1 && S.P.QState == PA_QS_FREE && S.P.Hw[0] == PA_HW_NONE, "dry is clean");
        CHECK(PaDryClean(&L.P, 0) == 0, "a live instance is never a dry result");
    }
    for (i = Q_UP; i <= Q_FOREIGN; i++) {
        WorldReset((int)i);
        PaInit(&S, &kIo, 0);
        (void)PaRailsScan(&S, gHdr, gRec);
        PaDryPlan(&S, 0);
        CHECK(PaDryClean(&S.P, 0) == 0 && gWlN == 0, "state %u must not be clean", i);
        CHECK(PaDryClean(&S.P, 1) == 0, "the result of a dry without UpOk does not become clean later");
    }
    WorldReset(Q_UP);
    PaInit(&S, &kIo, 0);
    (void)PaRailsScan(&S, gHdr, gRec);
    PaDryPlan(&S, 1);
    CHECK(PaDryClean(&S.P, 1) == 1 && PaDryClean(&S.P, 0) == 0 && gWlN == 0, "all-UP is clean only with UpOk");
    WorldReset(Q_FREE);
    gT[7] = 2;                                               /* TCS0 not empty */
    PaInit(&S, &kIo, 0);
    (void)PaRailsScan(&S, gHdr, gRec);
    PaDryPlan(&S, 0);
    CHECK(PaDryClean(&S.P, 0) == 0 && S.P.ErrT == PA_E_TBUSY, "busy TCS in dry");
    WorldReset(Q_FREE);                                      /* wrong RSC version: the TCS is not touched, not even for the rest */
    gRscId = 0x00030000u; gT[13] = 0x1234;
    PaInit(&S, &kIo, 0);
    (void)PaRailsScan(&S, gHdr, gRec);
    PaDryPlan(&S, 0);
    CHECK(S.P.RscOk == 0 && S.P.TPreAddr == 0 && S.P.NRd[PA_W_TCS] == 0, "wrong RSC major: no TCS read at all (%u)", S.P.NRd[PA_W_TCS]);
    Start(Q_FREE, 1);                                        /* a live instance does not read the rest: the sequence of reads is unchanged */
    gT[13] = 0x1234;
    PaDryPlan(&S, 0);
    CHECK(S.P.TPreAddr == 0 && S.P.TPreData == 0, "live instance: leftover fields stay 0");
    WorldReset(Q_FREE);
    BuildDb(DB_NO_LMX, kLcx, 8, 32);
    PaInit(&S, &kIo, 0);
    (void)PaRailsScan(&S, gHdr, gRec);
    PaDryPlan(&S, 0);
    CHECK(PaDryClean(&S.P, 0) == 0, "missing rail in dry");
    NOVIOL();
}

/* ---- diagnostics of boot C: IRQ_EN, STATUS on a time-out, ring, late reads, QMP ack; all ONLY reads ---- */
static void TestDiag(void)
{
    static PA_ST D;
    unsigned int i, w0, nwr, nrd;

    /* 1. IRQ_EN in TPre (live) and in the ring; kind/time/CMD_STATUS/STATUS/result of every transaction */
    WorldReset(Q_FREE);
    gT[0] = 3;
    PaInit(&S, &kIo, 1);
    (void)PaRailsScan(&S, gHdr, gRec);
    (void)PaRscCheck(&S);
    gTxnUs = 2000;
    CHECK(PaVote(&S, 0, PA_LVL_TOP, PA_LVL_TOP) == PA_R_OK, "diag: vote");
    CHECK(S.P.TIrqEn == 3 && S.P.RingN == 2 && S.P.Ring[0].IrqEn == 3 && S.P.Ring[1].IrqEn == 3, "diag: IRQ_EN %u in TPre and ring", S.P.TIrqEn);
    CHECK(S.P.Ring[0].Type == PA_RT_LCX && S.P.Ring[1].Type == PA_RT_LMX && S.P.Ring[0].Res == 0 && S.P.Ring[1].Res == 0, "diag: ring type/result");
    CHECK((S.P.Ring[0].CmdSt & COMPL) != 0 && (S.P.Ring[0].St & 1u) == 1 && S.P.Ring[0].Aux > 0, "diag: ring CMD_STATUS COMPL, STATUS idle, polls");
    CHECK(S.P.Ring[0].Ms == 1000u && S.P.Ring[1].Ms > S.P.Ring[0].Ms && S.P.Ring[1].Ms <= 1010u, "diag: ring times %u %u", S.P.Ring[0].Ms, S.P.Ring[1].Ms);
    CHECK(S.P.TLateOn == 0 && S.P.TTmoSt == 0 && S.P.TTmoOp == 0, "diag: no timeout, no late arming");
    NOVIOL();

    /* 1b. IRQ_EN in dry (+ ring in dry, not a single write) */
    WorldReset(Q_FREE);
    gT[0] = 3;
    PaInit(&S, &kIo, 0);
    (void)PaRailsScan(&S, gHdr, gRec);
    PaDryPlan(&S, 0);
    CHECK(S.P.TIrqEn == 3 && S.P.RingN == 3 && gWlN == 0, "diag: dry IRQ_EN %u, ring %u", S.P.TIrqEn, S.P.RingN);
    CHECK(S.P.Ring[0].Type == PA_RT_QON && S.P.Ring[1].Type == PA_RT_LCX && S.P.Ring[2].Type == PA_RT_LMX && S.P.Ring[1].IrqEn == 3 &&
          S.P.Ring[2].IrqEn == 3 && S.P.Ring[0].Res == 0 && S.P.Ring[1].Res == 0 && S.P.QAckMs == 0, "diag: dry ring");
    CHECK((S.P.Ring[1].CmdSt & COMPL) == 0 && (S.P.Ring[1].St & 1u) == 1, "diag: dry ring holds the pre-write snapshot");
    NOVIOL();
    WorldReset(Q_FREE);                                      /* IRQ_EN is not part of the TBUSY test */
    gT[0] = 0xFFFFFFFFu;
    PaInit(&S, &kIo, 1);
    (void)PaRailsScan(&S, gHdr, gRec);
    (void)PaRscCheck(&S);
    CHECK(PaVote(&S, 0, PA_LVL_TOP, PA_LVL_TOP) == PA_R_OK && S.P.TIrqEn == 0xFFFFFFFFu && WrIn(W_TCS + 0x00, 4) == 0, "diag: IRQ_EN never gates and is never written");

    /* 2. STATUS at the moment of the time-out apart from ErrVal; kind and time; ring */
    WorldReset(Q_FREE);
    PaInit(&S, &kIo, 1);
    (void)PaRailsScan(&S, gHdr, gRec);
    (void)PaRscCheck(&S);
    gTxnDead = 1;
    gBusyLag = 1000000;                                      /* STATUS shows 1 at the moment of the time-out; CMD_STATUS = ISSUED */
    CHECK(PaVote(&S, 0, PA_LVL_TOP, PA_LVL_TOP) == PA_R_FAIL && S.P.ErrT == PA_E_TTMO, "diag: timeout");
    CHECK(S.P.ErrVal == ISSUED && S.P.TTmoSt == 1 && S.P.TTmoOp == PA_RT_LCX && S.P.TLateOn == 1 && S.P.TTmoMs >= 1100u && S.P.TTmoMs < 1110u,
          "diag: ErrVal %x TTmoSt %x TTmoOp %u TTmoMs %u", S.P.ErrVal, S.P.TTmoSt, S.P.TTmoOp, S.P.TTmoMs);
    CHECK(S.P.RingN == 1 && S.P.Ring[0].Type == PA_RT_LCX && S.P.Ring[0].Res == PA_E_TTMO && S.P.Ring[0].CmdSt == ISSUED && S.P.Ring[0].St == 1 &&
          S.P.Ring[0].Aux >= 400u, "diag: timeout in the ring (%u polls)", S.P.Ring[0].Aux);
    {                                                        /* LMX: the kind in TTmoOp */
        static PA_ST M;
        Start(Q_FREE, 1);
        gTxnUs = 300;
        CHECK(PaVote(&S, 1, 2, 0) == PA_R_OK, "diag: lcx ok");
        gTxnDead = 1;
        CHECK(PaVote(&S, 1, 2, 3) == PA_R_FAIL && S.P.TTmoOp == PA_RT_LMX && S.P.RingN == 2 && S.P.Ring[1].Type == PA_RT_LMX && S.P.Ring[1].Res == PA_E_TTMO,
              "diag: LMX timeout op %u", S.P.TTmoOp);
        (void)M;
    }
    NOVIOL();

    /* 2b. the main sign is IRQ_STATUS b0: COMPL/STATUS only go to the log; differences are separate states */
    Start(Q_FREE, 1);                                        /* IRQ_STATUS = 1, COMPL = 0 => success */
    gNoCompl = 1;
    CHECK(PaVote(&S, 0, PA_LVL_TOP, PA_LVL_TOP) == PA_R_OK && S.P.ErrT == 0 && S.P.RingN == 2, "diag: IRQ_ST b0 without COMPL completes");
    CHECK(S.P.Ring[0].Irq == 1 && S.P.Ring[0].CmdSt == ISSUED && (S.P.Ring[0].St & 1u) == 1 && S.P.Ring[0].Res == 0, "diag: state IRQ=1 COMPL=0 in the ring");
    NOVIOL();
    /* 2c. condition of the end: IRQ (main) / COMPL (spare, only if COMPL = 0 in TPre) / time-out; TDoneBy, TComplStale, Ring */
    Start(Q_FREE, 1);                                        /* IRQ branch: IRQ_STATUS b0 = 1 (COMPL is there too); the second transaction sees the old COMPL and waits PA_T_STALE_US */
    CHECK(PaVote(&S, 0, PA_LVL_TOP, PA_LVL_TOP) == PA_R_OK && S.P.TDoneBy == PA_DB_IRQ && S.P.TComplStale == 1 && S.P.RingN == 2 &&
          S.P.RingBy[0] == PA_DB_IRQ && S.P.RingBy[1] == PA_DB_IRQ, "done-by IRQ branch (%u)", S.P.TDoneBy);
    CHECK(S.P.Ring[0].Aux >= 1u && S.P.Ring[1].Aux == 0u && S.P.TStaleN == 1, "stale COMPL waits PA_T_STALE_US before the first poll (polls %u / %u)", S.P.Ring[0].Aux, S.P.Ring[1].Aux);
    Start(Q_FREE, 1);                                        /* IRQ branch with IRQ = 1, COMPL = 0 */
    gNoCompl = 1;
    CHECK(PaVote(&S, 0, PA_LVL_TOP, PA_LVL_TOP) == PA_R_OK && S.P.TDoneBy == PA_DB_IRQ && S.P.TComplStale == 0 && S.P.RingBy[0] == PA_DB_IRQ, "done-by IRQ without COMPL");
    Start(Q_FREE, 1);                                        /* COMPL branch: one transaction, no IRQ, COMPL comes, STATUS idle, COMPL = 0 in TPre */
    gNoIrq = 1;
    CHECK(PaTcsSend(&S, PA_RT_LCX, S.P.RAddr[0], S.P.Agg[0]) == 1 && S.P.ErrT == 0 && S.P.TDoneBy == PA_DB_COMPL && S.P.TComplStale == 0 && S.P.TLateOn == 0 &&
          S.P.RingN == 1 && S.P.RingBy[0] == PA_DB_COMPL && S.P.Ring[0].Irq == 0 && (S.P.Ring[0].CmdSt & COMPL) != 0 && S.P.Ring[0].Res == 0 &&
          S.P.TcsN == 1 && S.P.Ring[0].Ms - 1000u < PA_T_TMO_MS, "done-by COMPL branch (%u)", S.P.TDoneBy);
    NOVIOL();
    CHECK(PaTcsSend(&S, PA_RT_LMX, S.P.RAddr[0], S.P.Agg[0]) == 0 && S.P.ErrT == PA_E_TTMO && S.P.TDoneBy == PA_DB_TMO && S.P.TComplStale == 1 && S.P.TLateOn == 1 &&
          S.P.TTmoIrq == 0 && (S.P.ErrVal & COMPL) != 0 && S.P.TTmoMs - S.P.Ring[1].Ms >= PA_T_TMO_MS && S.P.Ring[1].Res == PA_E_TTMO && S.P.RingBy[1] == PA_DB_TMO &&
          S.P.Ring[1].Irq == 0 && (S.P.Ring[1].CmdSt & COMPL) != 0,
          "stale COMPL (TPre COMPL = 1), no IRQ => timeout, COMPL branch off (done %u stale %u)", S.P.TDoneBy, S.P.TComplStale);
    NOVIOL();
    Start(Q_FREE, 1);                                        /* COMPL without idle: STATUS not idle, no IRQ => time-out and not COMPL */
    gNoIrq = 1;
    gNoIdle = 1;
    CHECK(PaTcsSend(&S, PA_RT_LCX, S.P.RAddr[0], S.P.Agg[0]) == 0 && S.P.ErrT == PA_E_TTMO && S.P.TDoneBy == PA_DB_TMO && S.P.TComplStale == 0 && (S.P.ErrVal & COMPL) != 0 &&
          S.P.TTmoSt == 0 && S.P.TTmoMs - 1000u >= PA_T_TMO_MS && S.P.Ring[0].St == 0 && S.P.Ring[0].CmdSt == (ISSUED | COMPL),
          "COMPL without idle is a timeout (ErrVal %x TTmoSt %x)", S.P.ErrVal, S.P.TTmoSt);
    Start(Q_FREE, 1);                                        /* the IRQ goes before the spare sign even with an old COMPL and not idle */
    gNoIdle = 1;
    CHECK(PaTcsSend(&S, PA_RT_LCX, S.P.RAddr[0], S.P.Agg[0]) == 1 && S.P.TDoneBy == PA_DB_IRQ, "IRQ wins without idle");
    Start(Q_FREE, 1);                                        /* nothing comes */
    gTxnDead = 1;
    CHECK(PaVote(&S, 0, PA_LVL_TOP, PA_LVL_TOP) == PA_R_FAIL && S.P.ErrT == PA_E_TTMO && S.P.TDoneBy == PA_DB_TMO && S.P.TComplStale == 0 &&
          S.P.TTmoIrq == 0 && S.P.ErrVal == ISSUED && S.P.RingBy[0] == PA_DB_TMO && S.P.TTmoMs - 1000u >= PA_T_TMO_MS && S.P.TTmoMs - 1000u < 120u,
          "nothing arrives: timeout (done %u)", S.P.TDoneBy);
    Start(Q_FREE, 1);                                        /* QMP record of the ring: TDoneBy = 0; TBUSY before the trigger: TDoneBy = 0 */
    CHECK(PaLoad(&S, 0, 1, 0) == PA_R_OK && S.P.RingBy[0] == 0 && S.P.TDoneBy == 0, "QMP ring entry has no done-by");
    Start(Q_FREE, 1);
    gT[1] = 1;
    CHECK(PaVote(&S, 0, PA_LVL_TOP, PA_LVL_TOP) == PA_R_FAIL && S.P.ErrT == PA_E_TBUSY && S.P.TDoneBy == 0 && S.P.RingBy[0] == 0, "TBUSY: nothing awaited");
    NOVIOL();
    Start(Q_FREE, 1);                                        /* IRQ_STATUS b1 (not b0) on a time-out: TTmoIrq and Ring.Irq carry the raw value */
    gTxnDead = 1;
    gT[1] = 2;
    CHECK(PaVote(&S, 0, PA_LVL_TOP, PA_LVL_TOP) == PA_R_FAIL && S.P.ErrT == PA_E_TTMO && S.P.TTmoIrq == 2 && S.P.Ring[0].Irq == 2, "diag: raw IRQ_STATUS %x at the timeout", S.P.TTmoIrq);
    Start(Q_FREE, 1);                                        /* I/O refused inside a transaction: Res = 0x80 | ErrAll */
    gRdFailAt = gRdN + 1;
    CHECK(PaVote(&S, 0, PA_LVL_TOP, PA_LVL_TOP) == PA_R_FAIL && S.P.ErrAll == PA_E_IO && S.P.RingN == 1 && S.P.Ring[0].Res == (0x80u | PA_E_IO), "diag: I/O refusal in the ring (%x)", S.P.Ring[0].Res);
    gRdFailAt = 0;
    Start(Q_FREE, 1);                                        /* IRQ_STATUS before the trigger => TBUSY, no transaction */
    gT[1] = 1;
    gT[15] = 0x5A5u;
    CHECK(PaVote(&S, 0, PA_LVL_TOP, PA_LVL_TOP) == PA_R_FAIL && S.P.ErrT == PA_E_TBUSY && gTxN == 0 && TWr() == 0 && S.P.Ring[0].Irq == 1 && S.P.Ring[0].Res == PA_E_TBUSY,
          "diag: IRQ_ST b0 before the trigger refuses the transaction");
    CHECK(S.P.Ring[0].CmdSt == 0x5A5u && S.P.Ring[0].St == gT[6] && S.P.Ring[0].Aux == 0, "diag: TBUSY ring keeps the pre-write CMD_STATUS %x / STATUS %x", S.P.Ring[0].CmdSt, S.P.Ring[0].St);
    gViol = 0;

    /* 3. late reads +1/+10/+60 s: only reads, whatever the latch says */
    Start(Q_FREE, 1);
    gT[0] = 3;
    gTxnDead = 1;
    gBusyLag = 1000000;
    CHECK(PaVote(&S, 0, PA_LVL_TOP, PA_LVL_TOP) == PA_R_FAIL && S.P.TLateOn == 1, "diag: late armed");
    gBusyLag = 0;
    gUs += 500000;
    CHECK(PaLateDue(&S) == 0 && PaLate(&S) == 0 && S.P.TLateN == 0, "diag: nothing at +0.5 s");
    w0 = gWlN;
    nwr = S.P.NWr[PA_W_TCS] + S.P.NWr[PA_W_MSGRAM] + S.P.NWr[PA_W_IPCC];
    nrd = S.P.NRd[PA_W_TCS];
    gT[6] = 0x5; gT[15] = ISSUED | COMPL; gT[1] = 1;
    gUs += 600000;                                           /* ~+1.1 s */
    CHECK(PaLateDue(&S) == 1 && PaLate(&S) == 1 && S.P.TLateN == 1, "diag: first late read");
    CHECK(S.P.TLate[0][0] == 0x5 && S.P.TLate[0][1] == (ISSUED | COMPL) && S.P.TLate[0][2] == 1 && S.P.TLateMs[0] >= 1000u && S.P.TLateMs[0] < 1200u,
          "diag: late[0] %x %x %x at %u", S.P.TLate[0][0], S.P.TLate[0][1], S.P.TLate[0][2], S.P.TLateMs[0]);
    CHECK(PaLate(&S) == 0 && S.P.TLateN == 1, "diag: the second is not due yet");
    gT[6] = 0x9; gT[15] = COMPL; gT[1] = 0;
    gUs += 5000000;                                          /* ~+6.1 s: the second one is not due yet (neither PaLate nor PaLateDue) */
    CHECK(PaLateDue(&S) == 0 && PaLate(&S) == 0 && S.P.TLateN == 1, "diag: +6 s is not +10 s");
    gUs += 4000000;
    CHECK(PaLate(&S) == 1 && S.P.TLateN == 2 && S.P.TLate[1][0] == 9 && S.P.TLate[1][1] == COMPL && S.P.TLate[1][2] == 0 && S.P.TLateMs[1] >= 10000u,
          "diag: late[1] at %u", S.P.TLateMs[1]);
    gT[6] = 0x11; gT[15] = 0; gT[1] = 1;
    gUs += 49000000;
    CHECK(PaLateDue(&S) == 0 && PaLate(&S) == 0 && S.P.TLateN == 2, "diag: +58 s is not +60 s");
    CHECK(PaLateDue(&S) == 0, "diag: due[2] is 60 s");
    gUs += 3000000;
    CHECK(PaLate(&S) == 1 && S.P.TLateN == 3 && S.P.TLate[2][0] == 0x11 && S.P.TLate[2][1] == 0 && S.P.TLate[2][2] == 1 && S.P.TLateMs[2] >= 60000u,
          "diag: late[2] at %u", S.P.TLateMs[2]);
    CHECK(PaLate(&S) == 0 && PaLateDue(&S) == 0 && S.P.TLateN == 3, "diag: only three late reads");
    CHECK(gWlN == w0 && S.P.NWr[PA_W_TCS] + S.P.NWr[PA_W_MSGRAM] + S.P.NWr[PA_W_IPCC] == nwr && S.P.NRd[PA_W_TCS] == nrd + 9 && gT[5] == (EN | TRIG),
          "diag: late reads wrote nothing (%u writes, %u reads)", gWlN - w0, S.P.NRd[PA_W_TCS] - nrd);
    NOVIOL();
    {                                                        /* ErrAll stops the late reads; PaRd against the whitelist */
        D = S;
        D.P.TLateN = 0;
        D.P.ErrAll = PA_E_IO;
        CHECK(PaLate(&D) == 0 && PaLateDue(&D) == 0, "diag: ErrAll stops late reads");
        D = S;
        D.P.TLateN = 0;
        gRdFailAt = gRdN + 2;
        CHECK(PaLate(&D) == 0 && D.P.ErrAll == PA_E_IO && D.P.TLateN == 0, "diag: refused read => no data, latch");
        gRdFailAt = 0;
    }

    /* 4. ring: fixed size, the last PA_RING_N of RingN transactions */
    Start(Q_FREE, 1);
    gTxnUs = 300;
    for (i = 0; i < 3; i++) {
        CHECK(PaVote(&S, 0, PA_LVL_TOP, PA_LVL_TOP) == PA_R_OK && PaDrop(&S, 0, PA_DR_PREAUTH) == PA_R_OK, "diag: cycle %u", i);
    }
    CHECK(S.P.RingN == 12 && S.P.Ring[0].Type == PA_RT_LCX && S.P.Ring[3].Type == PA_RT_LMX && S.P.Ring[7].Type == PA_RT_LMX, "diag: ring wraps (%u)", S.P.RingN);
    CHECK(S.P.Ring[3].Ms > S.P.Ring[0].Ms && S.P.Ring[4].Ms < S.P.Ring[0].Ms && S.P.Ring[7].Ms < S.P.Ring[0].Ms, "diag: wrapped slots hold newer transactions");
    NOVIOL();

    /* 5. QMP: ring record and time of the ack */
    Start(Q_FREE, 1);
    gMsgLagUs = 5000;
    CHECK(PaLoad(&S, 0, 1, 0) == PA_R_OK && S.P.RingN == 1 && S.P.Ring[0].Type == PA_RT_QON && S.P.Ring[0].Res == 0 && S.P.Ring[0].Ms >= 1000u && S.P.Ring[0].Ms < 1100u,
          "diag: QMP on in the ring (at %u ms)", S.P.Ring[0].Ms);
    CHECK(S.P.QAckMs >= 5u && S.P.QAckMs <= 7u && S.P.Ring[0].Aux == S.P.QAckMs && S.P.Ring[0].CmdSt == 0 && S.P.Ring[0].St == 0, "diag: ack %u ms", S.P.QAckMs);
    gMsgLagUs = 0;
    CHECK(PaLoad(&S, 0, 0, 0) == PA_R_OK && S.P.RingN == 2 && S.P.Ring[1].Type == PA_RT_QOFF && S.P.QAckMs == 0 && S.P.Ring[1].Aux == 0, "diag: instant ack => 0 ms");
    NOVIOL();
    Start(Q_FREE, 1);                                        /* the AOP does not take it: QMP time-out, ack = how long we waited */
    CHECK(PaQmpOpen(&S, 0) == 1, "diag: open");
    gAopDead = 8;
    CHECK(PaQmpSend(&S, 1) == 0 && S.P.ErrQ == PA_E_QTMO_MSG && S.P.RingN == 1 && S.P.Ring[0].Type == PA_RT_QON && S.P.Ring[0].Res == PA_E_QTMO_MSG &&
          S.P.QAckMs >= 1000u && S.P.Ring[0].Aux == S.P.QAckMs, "diag: QMP timeout in the ring (%u ms)", S.P.QAckMs);
    NOVIOL();
}

static void TestQmpFail(void)
{
    unsigned int step, t0;

    for (step = 1; step <= 3; step++) {                      /* the AOP is silent at a handshake step */
        Start(Q_FREE, 1);
        gAopDead = 1u << (step - 1);
        t0 = SimNow(0);
        CHECK(PaLoad(&S, 0, 1, 0) == PA_R_FAIL && S.P.ErrQ == PA_E_QTMO && S.P.QStep == step && S.P.QOpen == 0, "step %u timeout", step);
        CHECK(SimNow(0) - t0 >= 1000 && SimNow(0) - t0 < 1100, "one second per step (%u)", SimNow(0) - t0);
        CHECK(gCloseN == 1 && gMs[0x24 / 4] == DOWN && gMs[0x2C / 4] == ((step >= 2) ? DOWN : 0u) && gMsgN == 0, "step %u: closed once", step);
        QUIET(PaLoad(&S, 0, 1, 0), PA_R_FAIL, "latched after a handshake timeout");
        CHECK(PaVote(&S, 0, PA_LVL_TOP, PA_LVL_TOP) == PA_R_OK, "QMP latch does not block the rails");
        NOVIOL();
    }
    Start(Q_FREE, 1);                                        /* the AOP does not take the message */
    gAopDead = 8;
    CHECK(PaLoad(&S, 0, 1, 0) == PA_R_FAIL && S.P.ErrQ == PA_E_QTMO_MSG && S.P.QLoad == 0 && S.P.QMsgN == 0, "message timeout");
    CHECK(gMs[0x100 / 4] == 0 && gWlN == 26 && gWl[25].pa == W_MS + 0x100 && gWl[25].val == 0 && gKickN == 4 && gWl[24].pa == W_IPCC &&
          gMs[0x104 / 4] == 0x616C637Bu, "message timeout: length cleared once, no kick after it, text left (%u writes, %u kicks)", gWlN, gKickN);
    QUIET(PaLoad(&S, 0, 1, 0), PA_R_FAIL, "latched after a message timeout");
    QUIET(PaLoad(&S, 0, 0, 0), PA_R_OK, "off without on: nothing");
    NOVIOL();
    Start(Q_FREE, 1);                                        /* a slow AOP: it reached the mailbox after the time-out -- the message was already taken back */
    CHECK(PaQmpOpen(&S, 0) == 1, "open");
    gMsgLagUs = 2500000;
    CHECK(PaQmpSend(&S, 1) == 0 && S.P.ErrQ == PA_E_QTMO_MSG && gMs[0x100 / 4] == 0 && gMsgN == 0 && gMsgLate == 0, "slow AOP: timeout, message withdrawn");
    SimWait(0, 3000000);
    CHECK(gMsgN == 0 && gMsgLate == 1 && S.P.QLoad == 0, "slow AOP: finds an empty box, the withdrawn 'on' is never executed (%u)", gMsgN);
    QUIET(PaLoad(&S, 0, 0, 0), PA_R_OK, "nothing to take off after a withdrawn on");
    NOVIOL();
    Start(Q_FREE, 1);                                        /* I/O refused during the wait is no time-out: the mailbox is not touched */
    CHECK(PaQmpOpen(&S, 0) == 1, "open");
    gAopDead = 8;
    gRdFailAt = gRdN + 15 + 1 + 1 + 5;                       /* snapshot, length, read-back, 5th poll */
    CHECK(PaQmpSend(&S, 1) == 0 && S.P.ErrAll == PA_E_IO && S.P.ErrQ == 0 && gMs[0x100 / 4] == 64 && gWlN == 7 + 18, "I/O failure while waiting: box left as is (%u)", gWlN);
    gViol = 0;

    Start(Q_FREE, 1);
    gMs[0x100 / 4] = 12;
    QUIET(PaLoad(&S, 0, 1, 0), PA_R_FAIL, "foreign message in the box");
    CHECK(S.P.QState == PA_QS_BOXBUSY && S.P.ErrQ == PA_E_QSTATE, "box busy");
    Start(Q_PART, 1);
    QUIET(PaLoad(&S, 0, 1, 1), PA_R_FAIL, "partial channel");
    Start(Q_FOREIGN, 1);
    QUIET(PaLoad(&S, 0, 1, 1), PA_R_FAIL, "foreign channel");
    Start(Q_FREE, 1);
    gMs[0] = 0;
    QUIET(PaLoad(&S, 0, 1, 1), PA_R_FAIL, "bad magic");
    NOVIOL();

    Start(Q_FREE, 1);                                        /* read-back */
    gCorruptPa = W_MS + 0x24;
    CHECK(PaLoad(&S, 0, 1, 0) == PA_R_FAIL && S.P.ErrQ == PA_E_RB && gWlN == 2 && gKickN == 0, "readback mismatch: nothing more, no kick");
    NOVIOL();

    Start(Q_FREE, 1);                                        /* the descriptor changed after the opening */
    CHECK(PaQmpOpen(&S, 0) == 1, "open");
    gMs[0x38 / 4] = 0x200;
    QUIET((unsigned int)PaQmpSend(&S, 1), 0u, "geometry changed");
    CHECK(S.P.ErrQ == PA_E_QSTATE, "geometry latch");
    Start(Q_FREE, 1);
    CHECK(PaQmpOpen(&S, 0) == 1, "open");
    gMs[0x30 / 4] = DOWN;
    QUIET((unsigned int)PaQmpSend(&S, 1), 0u, "channel went down");
    gMs[0x30 / 4] = UP;
    QUIET((unsigned int)PaQmpSend(&S, 1), 0u, "QMP latch holds after the channel recovers");
    Start(Q_FREE, 1);
    CHECK(PaQmpOpen(&S, 0) == 1, "open");
    gMs[0x100 / 4] = 4;
    QUIET((unsigned int)PaQmpSend(&S, 1), 0u, "box busy at send");
    CHECK(S.P.ErrQ == PA_E_QBUSY, "busy latch");
    gViol = 0;                                               /* a world with a broken descriptor is no model itself */

    Start(Q_FREE, 1);                                        /* input/output refused */
    gRdFailAt = gRdN + 5;
    CHECK(PaLoad(&S, 0, 1, 0) == PA_R_FAIL && S.P.ErrAll == PA_E_IO, "io refusal");
    gRdFailAt = 0;
    QUIET(PaVote(&S, 0, PA_LVL_TOP, PA_LVL_TOP), PA_R_FAIL, "io latch blocks everything");
    QUIET(PaDrop(&S, 0, PA_DR_PREAUTH), PA_R_OK, "drop with nothing voted after io latch");
    NOVIOL();
}

static void TestTcsFail(void)
{
    static const unsigned int pre[5][2] = { { 6, 0 }, { 5, EN }, { 7, 1 }, { 4, 1 }, { 1, 1 } };
    unsigned int i, w0;

    for (i = 0; i < 5; i++) {
        Start(Q_FREE, 1);
        gT[pre[i][0]] = pre[i][1];
        QUIET(PaVote(&S, 0, PA_LVL_TOP, PA_LVL_TOP), PA_R_FAIL, "TCS0 not ours");
        CHECK(S.P.ErrT == PA_E_TBUSY && S.P.Lvl[0][0] == 0, "precheck %u", i);
        gViol = 0;
    }
    Start(Q_FREE, 1);                                        /* no COMPL: the TCS is not touched */
    gTxnDead = 1;
    CHECK(PaVote(&S, 0, PA_LVL_TOP, PA_LVL_TOP) == PA_R_FAIL && S.P.ErrT == PA_E_TTMO, "tcs timeout");
    CHECK(gT[5] == (EN | TRIG) && gT[7] == 1 && gWlN == 7 && S.P.Hw[0] == PA_HW_NONE && S.P.Lvl[0][0] == 0, "no cleanup after a timeout");
    QUIET(PaVote(&S, 0, PA_LVL_TOP, PA_LVL_TOP), PA_R_FAIL, "latched after a TCS timeout");
    QUIET(PaDrop(&S, 0, PA_DR_PREAUTH), PA_R_OK, "nothing of ours to drop");
    CHECK(PaLoad(&S, 0, 1, 0) == PA_R_OK, "TCS latch does not block QMP");
    NOVIOL();

    Start(Q_FREE, 1);                                        /* lcx passed, lmx hung */
    gTxnUs = 300;
    CHECK(PaVote(&S, 1, 2, 0) == PA_R_OK && gTxN == 1, "lcx only");
    gTxnDead = 1;
    CHECK(PaVote(&S, 1, 2, 3) == PA_R_FAIL && S.P.Hw[0] == 2 && S.P.Hw[1] == PA_HW_NONE && S.P.Lvl[1][1] == 0, "second rail fails");
    NOVIOL();

    Start(Q_FREE, 1);                                        /* a slow rail within the limit */
    gTxnUs = 60000;
    CHECK(PaVote(&S, 0, PA_LVL_TOP, PA_LVL_TOP) == PA_R_OK && gTxN == 2 && S.P.TPolls > 100, "60 ms transaction (%u polls)", S.P.TPolls);
    gTxnUs = 150000;
    CHECK(PaDrop(&S, 0, PA_DR_PREAUTH) == PA_R_FAIL && S.P.ErrT == PA_E_TTMO, "150 ms is over the ceiling");
    NOVIOL();

    Start(Q_FREE, 1);                                        /* the old COMPL is not cleared by the trigger */
    gStaleClr = 0;
    gTxnUs = 3000;
    CHECK(PaVote(&S, 0, PA_LVL_TOP, PA_LVL_TOP) == PA_R_OK && gTxN == 2 && S.P.TStaleN == 1, "stale COMPL: no cleanup in flight (%u)", S.P.TStaleN);
    NOVIOL();
    gTxnUs = 8000;                                           /* longer than PA_T_STALE_US: STATUS "busy" saves us */
    CHECK(PaDrop(&S, 0, PA_DR_PREAUTH) == PA_R_OK && gTxN == 4 && S.P.TStaleN == 3, "stale COMPL, 8 ms transaction");
    NOVIOL();
    gTxnUs = 3000;                                           /* STATUS comes late: the pause PA_T_STALE_US saves us */
    gBusyLag = 1000;
    CHECK(PaVote(&S, 0, PA_LVL_TOP, PA_LVL_TOP) == PA_R_OK && gTxN == 6, "stale COMPL, late busy status");
    NOVIOL();

    Start(Q_FREE, 1);                                        /* STATUS comes late, COMPL is fresh: we wait for COMPL */
    gBusyLag = 1000;
    gTxnUs = 3000;
    CHECK(PaVote(&S, 0, PA_LVL_TOP, PA_LVL_TOP) == PA_R_OK && gTxN == 2, "late busy status, fresh COMPL");
    NOVIOL();

    Start(Q_FREE, 1);                                        /* the register "arrives" with a delay */
    gLag = 3;
    CHECK(PaVote(&S, 0, PA_LVL_TOP, PA_LVL_TOP) == PA_R_OK && gTxN == 2, "lagging readback");
    gLag = 0;
    NOVIOL();

    for (i = 0; i < 3; i++) {                                /* read-back before the trigger */
        static const unsigned int off[3] = { 0x34, 0x38, 0x1C };
        Start(Q_FREE, 1);
        gCorruptPa = W_TCS + off[i];
        w0 = gWlN;
        CHECK(PaVote(&S, 0, PA_LVL_TOP, PA_LVL_TOP) == PA_R_FAIL && S.P.ErrT == PA_E_RB && gTxN == 0 && gBusy == 0, "readback %x: no trigger", off[i]);
        CHECK(gWlN - w0 == i + 2 && (gT[5] & TRIG) == 0, "readback %x: stopped right there", off[i]);
        gCorruptPa = 0;
        gT[7] = 0;
        QUIET(PaVote(&S, 0, PA_LVL_TOP, PA_LVL_TOP), PA_R_FAIL, "TCS latch holds after a readback error");
        gViol = 0;
    }
    Start(Q_FREE, 1);
    gWrFailAt = 3;
    CHECK(PaVote(&S, 0, PA_LVL_TOP, PA_LVL_TOP) == PA_R_FAIL && S.P.ErrAll == PA_E_IO && gTxN == 0, "write refused");
    NOVIOL();
}

/* ================================================================== 2. the driver: pipapep_adsp.h with stand-ins for the WDK */
typedef unsigned int ULONG, *PULONG;
typedef unsigned short USHORT;
typedef int LONG, NTSTATUS;
typedef long long LONG64, LONGLONG;
typedef unsigned long long ULONG64;
typedef unsigned char BOOLEAN, UCHAR, *PUCHAR, KIRQL;
typedef void VOID, *PVOID;
typedef const wchar_t *PCWSTR;
typedef int WDFKEY;
typedef struct { const wchar_t *s; } UNICODE_STRING;
typedef union { LONGLONG QuadPart; } LARGE_INTEGER, PHYSICAL_ADDRESS;
typedef struct { unsigned int Data1; unsigned short Data2, Data3; unsigned char Data4[8]; } GUID;
typedef struct { int locked; } KMUTEX;
typedef VOID (*PINTERFACE_REFERENCE)(PVOID);
typedef VOID (*PINTERFACE_DEREFERENCE)(PVOID);
typedef struct { struct { struct { const GUID *InterfaceType; USHORT Size, Version; PVOID Interface; } QueryInterface; } Parameters; }
    IO_STACK_LOCATION, *PIO_STACK_LOCATION;
#define _In_
#define _Out_
#define TRUE 1
#define FALSE 0
#define C_ASSERT(e) _Static_assert(e, #e)
#define NT_SUCCESS(s) ((s) >= 0)
#define UNREFERENCED_PARAMETER(x) ((void)(x))
#define DECLARE_CONST_UNICODE_STRING(v, x) const UNICODE_STRING v = { x }
#define PEP_NOT_TRIED ((NTSTATUS)0xFFFFFFFF)
#define STATUS_SUCCESS 0
#define STATUS_NOT_SUPPORTED ((NTSTATUS)0xC00000BB)
#define STATUS_DEVICE_NOT_READY ((NTSTATUS)0xC00000A3)
#define STATUS_ACCESS_DENIED ((NTSTATUS)0xC0000022)
#define STATUS_INVALID_PARAMETER ((NTSTATUS)0xC000000D)
#define STATUS_NOT_FOUND ((NTSTATUS)0xC0000225)
#define STATUS_INVALID_DEVICE_STATE ((NTSTATUS)0xC0000184)
#define STATUS_IO_DEVICE_ERROR ((NTSTATUS)0xC0000185)
#define REG_DWORD 4
#define POOL_FLAG_NON_PAGED 1
#define PAGE_READONLY 2
#define M_RW 4                                               /* the value of PAGE_READWRITE for the world */
#if ADSP_WR_ALLOWED
#define PAGE_READWRITE M_RW                                  /* without the permission there is no macro: using it does not compile */
#endif
#define PAGE_NOCACHE 0x200
#define PASSIVE_LEVEL 0
#define Executive 0
#define KernelMode 0
#define EXCEPTION_EXECUTE_HANDLER 1
#define FS_TSENS    0x0001u
#define FS_D0EXIT   0x0010u
#define FS_UNLOAD   0x0020u
#define FS_SYSSTATE 0x0080u
#define FS_SPIN     0x8000u
#define RP_RC_RAM   0x80u
#define RP_RC_MAP   0x82u
#define RP_RC_POOL  0x83u
static jmp_buf gJb;
#define __try if (setjmp(gJb) == 0)
#define __except(x) else
#define GetExceptionCode() 0xC0000005u
#define InterlockedExchange(p, v) (*(p) = (v))
#define InterlockedDecrement(p) (--*(p))
#define InterlockedCompareExchange(p, a, b) (*(p))
#define IsEqualGUID(a, b) (memcmp((a), (b), sizeof(GUID)) == 0)
#define RtlZeroMemory(p, n) memset((p), 0, (n))

static struct { wchar_t n[32]; ULONG v; } gReg[24];          /* Parameters (survives a boot) */
static ULONG gRegN;
static const wchar_t *gFailName;                             /* this value is not written to the disk */
static int gRegWr, gPuts, gPools, gSehAt, gRegRd, gRamHit, gMapFail, gIrql, gMxDepth, gMxBad;
static int gPendAtMap, gKeyAtWr, gPendAtWr;
static LONG64 gNow, gDrvStart;
static volatile LONG gFlushNow, gFailSafe, gClean, gNoMmio;
static ULONG gRpMode, gEpsMode;
static struct { unsigned int pa, n, prot, live; unsigned char *p; } gMapT[64];
static unsigned int gMapN, gMapLive, gRoWr, gIpccMaps, gRwMaps;
static void (*gOnLock)(void);                                /* "another thread" took gAdMx first: runs before the lock is taken */
static unsigned int gHookN;

static ULONG *RegF(const wchar_t *n, int add)
{
    ULONG i;
    for (i = 0; i < gRegN; i++) if (wcscmp(gReg[i].n, n) == 0) return &gReg[i].v;
    if (!add || gRegN == 24) return NULL;
    wcscpy(gReg[gRegN].n, n);
    return &gReg[gRegN++].v;
}
static ULONG RegG(const wchar_t *n) { ULONG *p = RegF(n, 0); return p ? *p : 0; }
static void RegS(const wchar_t *n, ULONG v) { *RegF(n, 1) = v; }
static NTSTATUS WdfRegistryQueryULong(WDFKEY k, const UNICODE_STRING *n, ULONG *v)
{
    ULONG *p = RegF(n->s, 0);
    (void)k;
    gRegRd++;
    if (!p) return (NTSTATUS)0xC0000034;
    *v = *p;
    return 0;
}
static NTSTATUS PepParamPutEx(PCWSTR n, ULONG t, const VOID *b, ULONG l, BOOLEAN pend)
{
    (void)t; (void)l; (void)pend;
    gRegWr++;
    if (gFailName && wcscmp(n, gFailName) == 0) return (NTSTATUS)0xC000014D;
    RegS(n, *(const ULONG *)b);
    return 0;
}
static NTSTATUS PepParamPut(PCWSTR n, ULONG t, const VOID *b, ULONG l) { return PepParamPutEx(n, t, b, l, FALSE); }
static int gDiPutN;                                          /* 3.0.0.30: how often Adsp_DiSt was written and its last value */
static ULONG gDiPutV;
static VOID PutU(WDFKEY k, PCWSTR n, ULONG v) { (void)k; gPuts++; if (wcscmp(n, L"Adsp_DiSt") == 0) { gDiPutN++; gDiPutV = v; } }
static VOID PutB(WDFKEY k, PCWSTR n, const VOID *b, ULONG l) { (void)k; (void)n; (void)b; (void)l; gPuts++; }
static ULONG PepNowMs(VOID) { return (ULONG)((gNow + (LONG64)(gUs - 1000000) * 10) / 10000); }
static ULONG64 KeQueryInterruptTime(VOID) { return (ULONG64)gNow; }
static KIRQL KeGetCurrentIrql(VOID) { return (KIRQL)gIrql; }
static VOID KeInitializeMutex(KMUTEX *m, ULONG l) { (void)l; m->locked = 0; }
static NTSTATUS KeWaitForSingleObject(KMUTEX *m, int a, int b, int c, PVOID d)
{
    (void)a; (void)b; (void)c; (void)d;
    if (gOnLock && m->locked == 0) {                         /* our thread has passed the checks without the lock and waits; the other one works and releases */
        void (*f)(void) = gOnLock;
        gOnLock = NULL;
        gHookN++;
        f();
    }
    if (m->locked++ != 0) gMxBad++;                          /* the model has one thread: a nested lock is a bug in the code */
    gMxDepth++;
    return 0;
}
static LONG KeReleaseMutex(KMUTEX *m, BOOLEAN w) { (void)w; if (--m->locked != 0) gMxBad++; return 0; }
static NTSTATUS KeDelayExecutionThread(int m, BOOLEAN a, LARGE_INTEGER *d) { (void)m; (void)a; gUs += (unsigned long long)(-d->QuadPart / 10); Adv(); return 0; }
static VOID KeStallExecutionProcessor(ULONG us) { gUs += us; Adv(); }
static ULONG RpRamCheck(VOID) { return gRamHit ? RP_RC_RAM : 0; }
static PVOID ExAllocatePool2(ULONG f, size_t n, ULONG t) { (void)f; (void)t; gPools++; return calloc(1, n); }
static VOID ExFreePool(PVOID p) { gPools--; free(p); }
static PVOID MmMapIoSpaceEx(PHYSICAL_ADDRESS pa, size_t n, ULONG prot)
{
    unsigned int a = (unsigned int)pa.QuadPart;
    if (gMapN == 0) gPendAtMap = (int)RegG(L"Adsp_Pend");
    if (!((a == W_DB && n == 0x20000) || ((a == W_MS || a == W_RSC || a == (W_IPCC & ~0xFFFu)) && n == 0x1000))) Viol("map of a foreign range");
    if (!(prot & PAGE_NOCACHE)) Viol("cached map");
    if (a == W_DB && (prot & M_RW)) Viol("cmd-db mapped writable");
    {                                                        /* the forbidden addresses are not even inside the mapped pages */
        static const unsigned int forb[3][2] = { { 0x03DA0000u, 4 }, { 0x03DA2000u, 0x6000 }, { 0x0B295500u, 4 } };
        unsigned int k;
        for (k = 0; k < 3; k++) if (a < forb[k][0] + forb[k][1] && forb[k][0] < a + (unsigned int)n) Viol("map covers a forbidden address");
    }
    if (gMapFail || gMapN == 64) return NULL;
    if (a == (W_IPCC & ~0xFFFu)) gIpccMaps++;
    if (prot & M_RW) gRwMaps++;
    gMapT[gMapN].pa = a; gMapT[gMapN].n = (unsigned int)n; gMapT[gMapN].prot = prot; gMapT[gMapN].live = 1;
    gMapT[gMapN].p = malloc(n);
    gMapLive++;
    return gMapT[gMapN++].p;
}
static VOID MmUnmapIoSpace(PVOID p, size_t n)
{
    unsigned int i;
    for (i = 0; i < gMapN; i++) {
        if (gMapT[i].p == (unsigned char *)p && gMapT[i].live && gMapT[i].n == n) { gMapT[i].live = 0; gMapLive--; return; }
    }
    Viol("unmap of something not mapped");
}
static int MapFind(volatile ULONG *p, unsigned int *pa, unsigned int *prot)
{
    unsigned int i;
    for (i = 0; i < gMapN; i++) {
        if (gMapT[i].live && (unsigned char *)p >= gMapT[i].p && (unsigned char *)p < gMapT[i].p + gMapT[i].n) {
            *pa = gMapT[i].pa + (unsigned int)((unsigned char *)p - gMapT[i].p);
            *prot = gMapT[i].prot;
            return 1;
        }
    }
    Viol("register access through a dead mapping");
    return 0;
}
static ULONG READ_REGISTER_ULONG(volatile ULONG *p)
{
    unsigned int pa, prot, v = 0;
    if (gSehAt && --gSehAt == 0) longjmp(gJb, 1);
    if (MapFind(p, &pa, &prot)) (void)WorldRd(pa, &v);
    return v;
}
#if ADSP_WR_ALLOWED                                          /* without the permission there is no stand-in for a write: the driver has nothing to refer to */
static VOID WRITE_REGISTER_ULONG(volatile ULONG *p, ULONG v)
{
    unsigned int pa, prot;
    if (!MapFind(p, &pa, &prot)) return;
    if (!(prot & M_RW)) { gRoWr++; Viol("write through a read-only mapping"); return; }
    if (gWlN == 0) { gKeyAtWr = (int)(RegG(L"AdspTestKey") | RegG(L"AdspSvcKey")); gPendAtWr = (int)RegG(L"Adsp_Pend"); }
    (void)WorldWr(pa, v);
}
#endif

/* Keys: the driver gets them only from outside (they are not in git), here they are test keys. T_KEY / S_KEY -- what the test puts into the registry;
 * ADSP_*_KEY -- what the "driver" was built with. Variants: both keys (default), ADSP_BUILD_C -- only the test key (as the build for boot C),
 * ADSP_BUILD_E -- only the service key, ADSP_NO_KEYS -- none (must not compile with the permission to write). */
#define T_KEY 0x0A0A0A0AUL
#define S_KEY 0x0B0B0B0BUL
#if defined(ADSP_NO_KEYS)
#elif defined(ADSP_BUILD_C)
#define ADSP_TEST_KEY T_KEY
#elif defined(ADSP_BUILD_E)
#define ADSP_SVC_KEY S_KEY
#else
#define ADSP_TEST_KEY T_KEY
#define ADSP_SVC_KEY S_KEY
#endif

/* 3.0.0.30: AdDeviceAdd. The stand-in WdfDeviceCreateDeviceInterface exists ONLY in "build E" (permission + service key): in the default build and
 * in the build for boot C any use of it in pipapep_adsp.h does not compile (like WRITE_REGISTER_ULONG without the permission). */
typedef struct WDFDEVICE__ *WDFDEVICE;
static int gDiN;                                             /* calls of WdfDeviceCreateDeviceInterface */
static WDFDEVICE gDiDev;
static GUID gDiGuid;
static const void *gDiRef;
static NTSTATUS gDiRet;                                      /* what the stand-in returns */
static int gDiWorld;                                         /* the world (writes / mappings / reads) at the moment of the call */
#if ADSP_WR_ALLOWED && defined(ADSP_SVC_KEY)
static NTSTATUS WdfDeviceCreateDeviceInterface(WDFDEVICE d, const GUID *g, const UNICODE_STRING *ref)
{
    gDiN++;
    gDiDev = d;
    gDiGuid = *g;
    gDiRef = ref;
    gDiWorld = (int)(gRegWr + gMapN + gRdN + gWlN);
    return gDiRet;
}
#endif

#include "../pipapep_adsp.h"
#if defined(ADSP_EXPECT_OFF) && ADSP_WR_ALLOWED
#error "pipapep_adsp.h must default to ADSP_WR_ALLOWED 0 (the driver build)"
#endif
#define HAVE_SELF (ADSP_WR_ALLOWED && (ADSP_TEST_KEY) != 0)
#define HAVE_SVC  (ADSP_WR_ALLOWED && (ADSP_SVC_KEY) != 0)

static AD_PEPIF gIf;
static const GUID kOther = { 0xa0e1dd36, 0xdfb9, 0x4c0e, { 0xbb, 0xaa, 0x78, 0xf0, 0x74, 0x6b, 0xe1, 0x81 } };

static void Boot(int q)                                      /* new static variables and a new world, the old registry */
{
    unsigned int i;
    WorldReset(q);
    for (i = 0; i < gMapN; i++) free(gMapT[i].p);
    gMapN = gMapLive = gRoWr = gIpccMaps = gRwMaps = 0;
    gAdMode = gAdKeyT = gAdKeyS = gAdUpOk = gAdKillPar = gAdPendPrev = gAdFails = 0;
    gAdWhy = AD_W_OFF; gAdPhase = gAdSeh = gAdMapRc = gAdDryMs = gAdWrMs = gAdHoldMs = 0;
    memset(gAdIfN, 0, sizeof(gAdIfN)); gAdIfLast = gAdQiN = gAdAutoN = 0;
    gAdEver = gAdKillNow = gAdDryDone = gAdLive = gAdPend = gAdStop = gAdDropped = gAdMxOk = FALSE;
    gAdPendSt = gAdClrSt = gAdKillSt = gAdKeySt = PEP_NOT_TRIED;
    gAdDirty = 0;
    memset(gAdMap, 0, sizeof(gAdMap)); memset(gAdPage, 0, sizeof(gAdPage));
    memset(&gAdDry, 0, sizeof(gAdDry)); memset(&gAd, 0, sizeof(gAd));
    gFlushNow = gFailSafe = gClean = gNoMmio = 0;
    gRpMode = gEpsMode = 0;
    gFailName = NULL;
    gRegWr = gPuts = gPools = gSehAt = gRegRd = gRamHit = gMapFail = gIrql = gMxDepth = gMxBad = 0;
    gPendAtMap = gKeyAtWr = gPendAtWr = -1;
    gOnLock = NULL; gHookN = 0;
#if AD_SVC_BUILD
    gAdDiSt = PEP_NOT_TRIED;
#endif
    gDiN = gDiPutN = gDiWorld = 0; gDiPutV = 0; gDiDev = NULL; gDiRef = NULL; gDiRet = 0; memset(&gDiGuid, 0, sizeof(gDiGuid));
    gNow = gDrvStart = 50000000;
    AdReadParameters(0);
    AdEntry();
}
static void Sec(int s) { while (s-- > 0) { gNow += 10000000; AdTick(); AdFlush(0); } }
static void RegClear(void) { gRegN = 0; }
static int Qi(const GUID *g, USHORT size, USHORT ver, NTSTATUS *st)
{
    IO_STACK_LOCATION s;
    memset(&gIf, 0, sizeof(gIf));
    s.Parameters.QueryInterface.InterfaceType = g;
    s.Parameters.QueryInterface.Size = size;
    s.Parameters.QueryInterface.Version = ver;
    s.Parameters.QueryInterface.Interface = &gIf;
    return AdQueryInterface(&s, st);
}
#define WORLD_UNTOUCHED(what) CHECK(gWlN == 0 && gKickN == 0 && gTxN == 0 && gMsgN == 0 && gRoWr == 0, "%s: the world was written (%u)", what, gWlN)

static void TestOff(void)
{
    NTSTATUS st = 1;
    unsigned int k;

    for (k = 0; k < 2; k++) {                                /* no value / 0, even with keys */
        RegClear();
        if (k) { RegS(L"AdspMode", 0); RegS(L"AdspTestKey", T_KEY); RegS(L"AdspSvcKey", S_KEY); RegS(L"AdspUpOk", 1); }
        Boot(Q_FREE);
        Sec(400);
        CHECK(Qi(&GUID_PIPADSP_PEPIF, sizeof(AD_PEPIF), 2, &st) == FALSE && gIf.Vote == NULL, "off: no pepif");
        CHECK(Qi(&kOther, sizeof(AD_PEPIF), 2, &st) == FALSE, "off: foreign GUID goes down the stack");
        gFailSafe = FS_TSENS;
        Sec(3);
        AdD0Exit();
        AdShutdown();
        CHECK(gMapN == 0 && gRdN == 0 && gRegWr == 0 && gPuts == 0 && gPools == 0 && gFlushNow == 0 && gMxDepth == 0, "off: inert (%u maps, %u reads, %d reg writes)", gMapN, gRdN, gRegWr);
        CHECK(gRegRd == 2 && gAdWhy == AD_W_OFF, "off: only Adsp_Pend and AdspMode are read (%d)", gRegRd);
        WORLD_UNTOUCHED("off");
    }
    RegClear();
    RegS(L"AdspMode", 7);
    Boot(Q_FREE);
    Sec(200);
    CHECK(gAdWhy == AD_W_MODE && gMapN == 0 && gRdN == 0, "unknown mode");
    NOVIOL();
}

static void TestDryDrv(void)
{
    NTSTATUS st;
    unsigned int i, ro = 1;

    RegClear();
    RegS(L"AdspMode", 1);
    Boot(Q_FREE);
    gT[0] = 3;                                               /* IRQ_ENABLE as the firmware left it: dry must see it */
    Sec(119);
    CHECK(gMapN == 0 && gRdN == 0 && gRegWr == 0 && gAdWhy == AD_W_WAIT, "nothing before 120 s");
    Sec(2);
    CHECK(gAdDryDone && gPendAtMap == 1 && gMapN == 3 && gMapLive == 0 && gPools == 0, "marker before the first map; all unmapped (%u/%u)", gMapN, gMapLive);
    for (i = 0; i < gMapN; i++) if (gMapT[i].prot != (PAGE_READONLY | PAGE_NOCACHE)) ro = 0;
    CHECK(ro && gIpccMaps == 0 && gRwMaps == 0, "dry maps are read-only, IPCC is not mapped");
    CHECK(gAdWhy == AD_W_DRY && PaDryClean(&gAdDry.P, 0) && gAdDry.P.PlanN == 45 && gAdDry.P.RTop[0] == 7 && gAdDry.P.RTop[1] == 5, "dry result");
    CHECK(!gAdLive && gPuts > 0 && RegG(L"Adsp_Pend") == 1, "pending until confirmed");
    CHECK(gAdDry.P.TPreAddr == 0 && gAdDry.P.TPreData == 0 && gAdDry.P.NRd[PA_W_TCS] == 2 + 2 * 8, "driver dry: leftover ADDR / DATA read once (%u TCS reads)", gAdDry.P.NRd[PA_W_TCS]);
    CHECK(gAdDry.P.TIrqEn == 3 && gAdDry.P.RingN == 3 && gAdDry.P.Ring[1].IrqEn == 3 && gAdDry.P.TLateOn == 0 && gWlN == 0 && gT[0] == 3,
          "driver dry: IRQ_EN %u read, ring %u, nothing written", gAdDry.P.TIrqEn, gAdDry.P.RingN);
    Sec(58);
    CHECK(RegG(L"Adsp_Pend") == 1, "still pending");
    Sec(3);
    CHECK(RegG(L"Adsp_Pend") == 0 && RegG(L"Adsp_AutoKill") == 0, "marker cleared 60 s after dry");
    i = gRdN;
    Sec(300);
    CHECK(gRdN == i && gMapN == 3, "dry happens once");
    CHECK(Qi(&GUID_PIPADSP_PEPIF, sizeof(AD_PEPIF), 2, &st) == FALSE, "mode 1: no pepif");
    AdD0Exit();
    AdShutdown();
    WORLD_UNTOUCHED("mode 1");
    NOVIOL();

    RegClear();                                              /* the marker was not written => no mapping at all, again later */
    RegS(L"AdspMode", 1);
    Boot(Q_FREE);
    gFailName = L"Adsp_Pend";
    Sec(125);
    CHECK(gMapN == 0 && gRdN == 0 && gAdWhy == AD_W_PEND && !gAdDryDone, "no marker, no map");
    gFailName = NULL;
    Sec(1);
    CHECK(gAdDryDone && gPendAtMap == 1, "retried");
    AdShutdown();
    CHECK(RegG(L"Adsp_Pend") == 0, "clean shutdown clears the marker");
    WORLD_UNTOUCHED("marker retry");

    Boot(Q_FREE);                                            /* a shutdown in the middle of a boot with the marker => clean */
    Sec(125);
    RegS(L"Adsp_Pend", 1);                                   /* as if the boot had crashed with the marker */
    RegS(L"AdspMode", 2); RegS(L"AdspTestKey", T_KEY);
    Boot(Q_FREE);
    CHECK(gAdKillNow && RegG(L"Adsp_AutoKill") == 1 && RegG(L"Adsp_Fails") == 1 && RegG(L"Adsp_Pend") == 0, "crash marker => auto-kill");
    Sec(400);
    CHECK(gMapN == 0 && gRdN == 0, "killed: no map");
    Boot(Q_FREE);
    Sec(400);
    CHECK(gMapN == 0 && gRdN == 0 && gAdWhy == AD_W_KILL && RegG(L"Adsp_Fails") == 1, "Adsp_AutoKill=1 keeps the module off");
    WORLD_UNTOUCHED("auto-kill");

    RegClear();                                              /* kill was not written => the marker stays, again from the tick */
    RegS(L"AdspMode", 1); RegS(L"Adsp_Pend", 1);
    gFailName = NULL;
    Boot(Q_FREE);
    RegS(L"Adsp_AutoKill", 0); RegS(L"Adsp_Pend", 1); gAdKillSt = (NTSTATUS)0xC000014D; gAdPend = TRUE;
    Sec(1);
    CHECK(RegG(L"Adsp_AutoKill") == 1 && RegG(L"Adsp_Pend") == 0, "kill retried from the tick");

    RegClear();                                              /* another risky module */
    RegS(L"AdspMode", 1);
    Boot(Q_FREE);
    gRpMode = 1;
    Sec(300);
    CHECK(gMapN == 0 && gAdWhy == AD_W_ONE, "RpmhMode on: wait");
    gRpMode = 0; gEpsMode = 1;
    Sec(5);
    CHECK(gMapN == 0 && gAdWhy == AD_W_ONE, "EpssMode on: wait");

    RegClear();                                              /* an exception while reading */
    RegS(L"AdspMode", 1);
    Boot(Q_FREE);
    gSehAt = 40;
    Sec(125);
    CHECK(gAdKillNow && gAdWhy == AD_W_ERR && RegG(L"Adsp_AutoKill") == 1 && gMapLive == 0 && gPools == 0, "SEH => auto-kill, unmapped");
    WORLD_UNTOUCHED("seh");

    RegClear();
    RegS(L"AdspMode", 1);
    Boot(Q_FREE);
    gRamHit = 1;
    Sec(125);
    CHECK(gMapN == 0 && gAdWhy == AD_W_MAP && gAdMapRc == RP_RC_RAM, "cmd-db inside Windows RAM: no map");
    RegClear();
    RegS(L"AdspMode", 1);
    Boot(Q_FREE);
    gMapFail = 1;
    Sec(125);
    CHECK(gMapLive == 0 && gPools == 0 && gAdWhy == AD_W_MAP, "map failure");
    gViol = 0;

    RegClear();                                              /* sleep before dry */
    RegS(L"AdspMode", 1);
    Boot(Q_FREE);
    gNoMmio = FS_D0EXIT;
    Sec(200);
    CHECK(gMapN == 0, "no MMIO from the tick while out of D0");
}

/* ---- "two threads": another thread takes gAdMx between the check without the lock and the lock (gOnLock) ---- */
static void HookD0Exit(void) { AdD0Exit(); }
static void HookClean(void) { gClean = 1; }
static void HookNoMmio(void) { gNoMmio = FS_D0EXIT; }

static void TestRace(void)
{
    RegClear();                                              /* D0Exit comes before dry: no dry, no mapping */
    RegS(L"AdspMode", 1);
    Boot(Q_FREE);
    gOnLock = HookD0Exit;
    Sec(125);
    CHECK(gHookN == 1 && gAdStop && !gAdDryDone && gMapN == 0 && gRdN == 0 && RegG(L"Adsp_Pend") == 0 && gAdWhy == AD_W_STOP, "stop wins the lock before dry: no dry (%u maps)", gMapN);

    RegClear();                                              /* D0Exit comes before the marker is removed: the marker stays until AdShutdown */
    RegS(L"AdspMode", 1);
    Boot(Q_FREE);
    Sec(125);
    CHECK(gAdDryDone && RegG(L"Adsp_Pend") == 1 && gHookN == 0, "dry done, marker set");
    gOnLock = HookD0Exit;
    Sec(70);
    CHECK(gHookN == 1 && gAdStop && RegG(L"Adsp_Pend") == 1, "stop wins the lock before the marker is cleared: marker stays");
    Sec(400);
    CHECK(RegG(L"Adsp_Pend") == 1 && gAdWhy == AD_W_STOP, "stopped: the timer never clears the marker");
    AdShutdown();
    CHECK(RegG(L"Adsp_Pend") == 0 && gMxBad == 0, "clean shutdown clears it");
    WORLD_UNTOUCHED("race, mode 1");
    NOVIOL();
}

#if HAVE_SELF
static void TestSelf(void)
{
    unsigned int t;

    RegClear();
    RegS(L"AdspMode", 2); RegS(L"AdspTestKey", T_KEY);
    Boot(Q_FREE);
    Sec(120);
    CHECK(gAdDryDone && gWlN == 0 && RegG(L"AdspTestKey") == T_KEY, "dry first, key untouched");
    Sec(1);
    CHECK(gAdLive && gAdPhase == 1 && gAdWhy == AD_W_T_ON && gMsgN == 1 && strstr(gMsg[0], "val: on}") && gTxN == 0, "on sent (%u)", gAdPhase);
    CHECK(gKeyAtWr == 0 && gPendAtWr == 1 && RegG(L"AdspTestKey") == 0, "key erased and marker set before the first write");
    CHECK(gIpccMaps == 1 && gRwMaps == 3 && gMapLive == 3, "three RW pages");
    Sec(9);
    CHECK(gMsgN == 1, "held for 10 s");
    Sec(2);
    CHECK(gMsgN == 2 && strstr(gMsg[1], "val: off}") && gAdPhase >= 2, "off sent");
    CHECK(gTxN == 2 && gTx[0].addr == LCX_A && gTx[0].data == 7 && gTx[1].addr == LMX_A && gTx[1].data == 5 && gAdWhy == AD_W_T_VOTE, "vote top/top");
    Sec(9);
    CHECK(gTxN == 2, "vote held for 10 s");
    Sec(2);
    CHECK(gTxN == 4 && gTx[2].data == 0 && gTx[3].data == 0 && gAdPhase == 4 && gAdWhy == AD_W_T_PASS && gMsgN == 2, "drop; pass");
    /* boot C without PAS: at the end load_state off was sent and taken by the AOP, both rails went to 0, no Pin / Hold */
    CHECK(gAd.P.QLoad == 2 && gAd.P.QMsgN == 2 && strcmp(gMsg[0], "{class: image, res: load_state, name: adsp, val: on}") == 0 &&
          strcmp(gMsg[1], "{class: image, res: load_state, name: adsp, val: off}") == 0 && gMs[BoxOff() / 4] == 0, "end of C: off sent and taken (QLoad %u, '%s')", gAd.P.QLoad, gMsg[1]);
    CHECK(gAd.P.Agg[0] == 0 && gAd.P.Agg[1] == 0 && gAd.P.Hw[0] == 0 && gAd.P.Hw[1] == 0 && gAd.P.Lvl[0][0] == 0 && gAd.P.Lvl[0][1] == 0 &&
          gAd.P.Lvl[1][0] == 0 && gAd.P.Lvl[1][1] == 0 && gTx[2].addr == LCX_A && gTx[3].addr == LMX_A, "end of C: both rails voted back to 0 (Hw %u/%u)", gAd.P.Hw[0], gAd.P.Hw[1]);
    CHECK(gAd.P.Pin == 0 && gAd.P.Hold == 0 && gAd.P.PinSkipN == 0 && gAd.P.ErrAll == 0 && gAd.P.ErrQ == 0 && gAd.P.ErrT == 0 && gT[5] == 0 && gT[7] == 0 &&
          gT[6] == 1 && gT[1] == 0, "end of C: no pin, no latch, TCS0 left clean and idle");
    CHECK(gWlN == 25 + 18 + 22 + 22 && WrIn(W_IPCC, 4) == 5 && WrIn(W_MS, 0x400) == 38 && WrIn(W_TCS, 0x40) == 44, "boot C: 87 writes in all (%u)", gWlN);
    CHECK(gAd.P.RingN == 6 && gAd.P.Ring[0].Type == PA_RT_QON && gAd.P.Ring[1].Type == PA_RT_QOFF && gAd.P.Ring[2].Type == PA_RT_LCX &&
          gAd.P.Ring[3].Type == PA_RT_LMX && gAd.P.Ring[4].Type == PA_RT_LCX && gAd.P.Ring[5].Type == PA_RT_LMX &&
          (gAd.P.Ring[0].Res | gAd.P.Ring[1].Res | gAd.P.Ring[2].Res | gAd.P.Ring[3].Res | gAd.P.Ring[4].Res | gAd.P.Ring[5].Res) == 0,
          "boot C ring: on, off, LCX, LMX, LCX, LMX, all Res 0 (%u)", gAd.P.RingN);
    t = gWlN;
    Sec(290);
    CHECK(RegG(L"Adsp_Pend") == 1, "marker stays 5 min after the last write");
    Sec(15);
    CHECK(RegG(L"Adsp_Pend") == 0 && gWlN == t && RegG(L"Adsp_AutoKill") == 0, "marker cleared; nothing more written");
    AdD0Exit();
    AdShutdown();
    CHECK(gWlN == t && gMxBad == 0, "D0Exit after a finished test: nothing");
    NOVIOL();

    {                                                        /* no key / wrong key / dirty dry / the key cannot be erased */
        static const wchar_t *nm[4] = { L"no key", L"wrong key", L"dirty dry", L"key not erased" };
        static const ULONG why[4] = { AD_W_NOWR, AD_W_NOWR, AD_W_DIRTY, AD_W_KEY };
        unsigned int k;
        for (k = 0; k < 4; k++) {
            RegClear();
            RegS(L"AdspMode", 2);
            if (k != 0) RegS(L"AdspTestKey", (k == 1) ? T_KEY + 1 : T_KEY);
            if (k == 1) RegS(L"AdspSvcKey", S_KEY);
            Boot((k == 2) ? Q_PART : Q_FREE);
            if (k == 3) gFailName = L"AdspTestKey";
            Sec(200);
            CHECK(gAdWhy == why[k] && !gAdLive && gRwMaps == 0 && gIpccMaps == 0, "%ls: why %u", nm[k], gAdWhy);
            WORLD_UNTOUCHED("self-test gate");
            CHECK(!gAdKillNow && (k != 2 || RegG(L"AdspTestKey") == T_KEY), "%ls: no kill, key kept on a dirty dry", nm[k]);
        }
    }

    RegClear();                                              /* the AOP is silent => latch, AutoKill, the hardware is not touched any more */
    RegS(L"AdspMode", 2); RegS(L"AdspTestKey", T_KEY);
    Boot(Q_FREE);
    gAopDead = 2;
    Sec(123);
    CHECK(gAdKillNow && gAdWhy == AD_W_ERR && RegG(L"Adsp_AutoKill") == 1 && gAd.P.ErrQ == PA_E_QTMO && gCloseN == 1, "dead AOP => kill");
    t = gWlN;
    Sec(60);
    AdD0Exit();
    CHECK(gWlN == t && gTxN == 0, "after the kill: no vote, no further writes");
    NOVIOL();

    RegClear();                                              /* a hung TCS transaction */
    RegS(L"AdspMode", 2); RegS(L"AdspTestKey", T_KEY);
    Boot(Q_FREE);
    gTxnDead = 1;
    Sec(140);
    CHECK(gAdKillNow && gAd.P.ErrT == PA_E_TTMO && gMsgN == 2 && gT[5] == (EN | TRIG), "stuck TCS => kill, TCS untouched");
    t = gWlN;
    AdD0Exit();
    CHECK(gWlN == t, "D0Exit after a TCS latch writes nothing");
    NOVIOL();
    CHECK(gAd.P.TLateOn == 1 && gAd.P.TLateN >= 1 && gAd.P.TTmoOp == PA_RT_LCX && gAd.P.TTmoSt == 0 && gAd.P.RingN >= 3 && gAd.P.QAckMs == 0,
          "driver: timeout armed late reads (%u done)", gAd.P.TLateN);
    gT[6] = 0x7; gT[15] = ISSUED | COMPL; gT[1] = 1;
    Sec(120);                                                /* late reads from the tick even after kill and D0Exit (gClean = 0 in the model) */
    CHECK(gAd.P.TLateN == 3 && gAd.P.TLate[2][0] == 7 && gAd.P.TLate[2][1] == (ISSUED | COMPL) && gAd.P.TLate[2][2] == 1 && gAd.P.TLateMs[2] >= 60000u &&
          gWlN == t && gAdKillNow, "driver: late reads +1/+10/+60 s after the kill, no writes (%u)", gAd.P.TLateN);

    RegClear();                                              /* late reads do not run during sleep / shutdown, then they catch up */
    RegS(L"AdspMode", 2); RegS(L"AdspTestKey", T_KEY);
    Boot(Q_FREE);
    gTxnDead = 1;
    for (t = 0; !gAdKillNow && t < 300; t++) Sec(1);
    CHECK(gAdKillNow && gAd.P.TLateOn == 1 && gAd.P.TLateN == 0, "driver: killed on the timeout tick");
    {
        unsigned int w = gWlN, r = gRdN;
        gClean = 1;
        Sec(100);
        CHECK(gRdN == r && gAd.P.TLateN == 0 && gWlN == w, "driver: no late reads while gClean");
        gClean = 0;
        gNoMmio = FS_D0EXIT;
        Sec(5);
        CHECK(gRdN == r && gAd.P.TLateN == 0, "driver: no late reads while gNoMmio");
        gNoMmio = 0;
        gFlushNow = 0;
        Sec(1);
        CHECK(gAd.P.TLateN == 1 && gAd.P.TLateMs[0] >= 100000u && gRdN == r + 3 && gFlushNow != 0, "driver: first late read is made as soon as MMIO is allowed and flushed (%u ms)", gAd.P.TLateMs[0]);
        Sec(2);
        CHECK(gAd.P.TLateN == 3 && gRdN == r + 9 && gWlN == w, "driver: the rest, still read-only");
    }
    NOVIOL();

    RegClear();                                              /* D0Exit in the middle: on was sent, there is no pin => off */
    RegS(L"AdspMode", 2); RegS(L"AdspTestKey", T_KEY);
    Boot(Q_FREE);
    Sec(125);
    AdD0Exit();
    CHECK(gMsgN == 2 && strstr(gMsg[1], "val: off}") && gAdStop && gAdAutoN == 1, "D0Exit mid-test sends off");
    t = gWlN;
    Sec(60);
    AdD0Exit();
    CHECK(gWlN == t && gAdWhy == AD_W_STOP, "stopped until reboot");
    Sec(400);
    CHECK(RegG(L"Adsp_Pend") == 1 && gWlN == t, "stopped after real writes: the timer does not clear the marker");
    AdShutdown();
    CHECK(RegG(L"Adsp_Pend") == 0 && gWlN == t, "the clean shutdown does");
    NOVIOL();

    RegClear();                                              /* D0Exit in the middle of a vote: both rails to 0 (off was there already) */
    RegS(L"AdspMode", 2); RegS(L"AdspTestKey", T_KEY);
    Boot(Q_FREE);
    Sec(136);
    CHECK(gAdPhase == 3 && gTxN == 2 && gMsgN == 2 && gAd.P.Hw[0] == 7, "vote is held");
    AdD0Exit();
    CHECK(gTxN == 4 && gTx[2].data == 0 && gTx[3].data == 0 && gMsgN == 2 && gAd.P.Hw[0] == 0 && gAd.P.Hw[1] == 0, "D0Exit during the vote drops both rails, no second off");
    NOVIOL();

    RegClear();                                              /* descriptor as on pipa: ULINK = UP, the rest DOWN => the same self test */
    RegS(L"AdspMode", 2); RegS(L"AdspTestKey", T_KEY);
    Boot(Q_PIPA);
    Sec(145);
    CHECK(gAdPhase == 4 && gAdWhy == AD_W_T_PASS && gAdDry.P.QState == PA_QS_FREE && gAd.P.QOpen == 1 && gMsgN == 2 && gTxN == 4 && gKickN == 5 && !gAdKillNow &&
          gAd.P.QLoad == 2 && gAd.P.Hw[0] == 0 && gAd.P.Hw[1] == 0, "pipa descriptor: self-test passes (phase %u, why %u)", gAdPhase, gAdWhy);
    NOVIOL();

    RegClear();                                              /* the channel became "all UP" between dry and the first step: without AdspUpOk a refusal without writes */
    RegS(L"AdspMode", 2); RegS(L"AdspTestKey", T_KEY);
    Boot(Q_FREE);
    Sec(120);
    CHECK(gAdDryDone && PaDryClean(&gAdDry.P, 0) && !gAdLive, "dry clean on a free channel");
    gMs[0x10 / 4] = gMs[0x14 / 4] = gMs[0x18 / 4] = gMs[0x24 / 4] = gMs[0x28 / 4] = gMs[0x2C / 4] = gMs[0x30 / 4] = UP;
    Sec(2);
    CHECK(gAdLive && gAd.P.ErrQ == PA_E_QSTATE && gAd.P.QState == PA_QS_UP && gAdKillNow && gAdWhy == AD_W_ERR && gWlN == 0 && gMsgN == 0 && gKickN == 0,
          "channel opened by someone else after the dry: refused, nothing written (%u)", gWlN);
    NOVIOL();

    {                                                        /* second barrier AdIoWr: without gAdLive no write even if the window is mapped */
        PHYSICAL_ADDRESS pa;
        PVOID pg;
        RegClear();
        RegS(L"AdspMode", 1);
        Boot(Q_FREE);
        pa.QuadPart = (LONGLONG)W_MS;
        pg = MmMapIoSpaceEx(pa, 0x1000, PAGE_READWRITE | PAGE_NOCACHE);
        gAdMap[PA_W_MSGRAM] = (volatile ULONG *)pg;
        CHECK(!gAdLive && AdIoWr(NULL, PA_W_MSGRAM, 0x24, UP) == 0 && gWlN == 0 && gMs[0x24 / 4] == 0 && gAdWrMs == 0, "AdIoWr refuses while not live");
        gAdLive = TRUE;
        CHECK(AdIoWr(NULL, PA_W_MSGRAM, 0x24, UP) == 1 && gWlN == 1 && gAdWrMs != 0 && AdIoWr(NULL, PA_W_IPCC, 0, 0) == 0 && AdIoWr(NULL, PA_W_N, 0, 0) == 0 && gWlN == 1,
              "AdIoWr writes only through a mapped window");
        {                                                    /* offset within the window: the mapped pages are wider than what may be written */
            PVOID rsc;
            pa.QuadPart = (LONGLONG)W_RSC;
            rsc = MmMapIoSpaceEx(pa, 0x1000, PAGE_READWRITE | PAGE_NOCACHE);
            gAdMap[PA_W_RSC] = (volatile ULONG *)rsc;
            gAdMap[PA_W_TCS] = (volatile ULONG *)((unsigned char *)rsc + 0xD00);
            gAdMap[PA_W_CMDDB] = (volatile ULONG *)pg;       /* any live mapping: cmd-db is not written at any offset */
            CHECK(AdIoWr(NULL, PA_W_MSGRAM, 0x400, 1) == 0 && AdIoWr(NULL, PA_W_MSGRAM, 0xFFC, 1) == 0 && AdIoWr(NULL, PA_W_MSGRAM, 0x26, 1) == 0 &&
                  AdIoWr(NULL, PA_W_TCS, 0x40, 1) == 0 && AdIoWr(NULL, PA_W_TCS, 0x2A0 + 0x14, 1) == 0 && AdIoWr(NULL, PA_W_RSC, 0, 1) == 0 &&
                  AdIoWr(NULL, PA_W_RSC, 0xD14, 1) == 0 && AdIoWr(NULL, PA_W_CMDDB, 0, 1) == 0 && gWlN == 1, "AdIoWr refuses offsets outside the window (%u)", gWlN);
            CHECK(AdIoWr(NULL, PA_W_MSGRAM, 0x3FC, 0) == 1 && AdIoWr(NULL, PA_W_TCS, 0x3C, 0) == 1 && gWlN == 1 && gViol == 2,
                  "the last word of a window still reaches the world (which refuses it by its own list)");
            gViol = 0;
            gAdMap[PA_W_RSC] = gAdMap[PA_W_TCS] = gAdMap[PA_W_CMDDB] = NULL;
            MmUnmapIoSpace(rsc, 0x1000);
        }
        gAdLive = FALSE;
        gAdMap[PA_W_MSGRAM] = NULL;
        MmUnmapIoSpace(pg, 0x1000);
        NOVIOL();
    }

    RegClear();                                              /* between dry and arming the marker was already removed (sleep > 60 s) => back on the disk BEFORE the first write */
    RegS(L"AdspMode", 2); RegS(L"AdspTestKey", T_KEY);
    Boot(Q_FREE);
    Sec(120);
    gNoMmio = FS_D0EXIT;
    Sec(70);
    CHECK(gAdDryDone && !gAdLive && gWlN == 0 && RegG(L"Adsp_Pend") == 0 && !gAdPend, "out of D0 past the confirm time: marker cleared, nothing armed");
    gNoMmio = 0;
    Sec(1);
    CHECK(gAdLive && gMsgN == 1 && gPendAtWr == 1 && gKeyAtWr == 0 && RegG(L"Adsp_Pend") == 1 && gAdPend, "late arming: marker is back on disk before the first write (%d)", gPendAtWr);
    Sec(30);
    CHECK(gAdPhase == 4 && gAdWhy == AD_W_T_PASS && RegG(L"Adsp_Pend") == 1, "late arming: the test runs, marker held");
    Sec(320);
    CHECK(RegG(L"Adsp_Pend") == 0, "late arming: marker cleared 5 min after the last write");
    NOVIOL();

    RegClear();                                              /* the marker was not written at a late arming => no write at all, the key is whole */
    RegS(L"AdspMode", 2); RegS(L"AdspTestKey", T_KEY);
    Boot(Q_FREE);
    Sec(120);
    gNoMmio = FS_D0EXIT;
    Sec(70);
    gNoMmio = 0;
    gFailName = L"Adsp_Pend";
    Sec(5);
    CHECK(!gAdLive && gAdWhy == AD_W_PEND && gAdPhase == 9 && gRwMaps == 0 && gIpccMaps == 0 && RegG(L"AdspTestKey") == T_KEY && !gAdKillNow, "late arming without a marker on disk: refused (why %u)", gAdWhy);
    gFailName = NULL;
    Sec(100);
    WORLD_UNTOUCHED("no marker, no write");

    RegClear();                                              /* the AOP does not take on: the length was taken back, kill, no off and no votes */
    RegS(L"AdspMode", 2); RegS(L"AdspTestKey", T_KEY);
    Boot(Q_FREE);
    gAopDead = 8;
    Sec(125);
    CHECK(gAdKillNow && gAdWhy == AD_W_ERR && gAd.P.ErrQ == PA_E_QTMO_MSG && gAd.P.QLoad == 0 && gMs[BoxOff() / 4] == 0 && gMsgN == 0 && gKickN == 4 && gTxN == 0,
          "driver: on not taken => length cleared, kill, no vote");
    t = gWlN;
    AdD0Exit();
    CHECK(gWlN == t && gMsgN == 0, "driver: nothing to take off after a withdrawn on");
    NOVIOL();

    RegClear();                                              /* "off not sent" cannot become a PASS: there was an on, and QLoad after off is not 2 */
    RegS(L"AdspMode", 2); RegS(L"AdspTestKey", T_KEY);
    Boot(Q_FREE);
    Sec(125);
    CHECK(gAdPhase == 1 && gAd.P.QLoad == 1 && gMsgN == 1, "on is held");
    gAd.P.QLoad = 0;                                         /* as if the logic had "forgotten" its on: PaLoad(off) returns OK without a message */
    Sec(10);
    CHECK(gMsgN == 1 && gAdPhase == 8 && gAdKillNow && gAdWhy == AD_W_ERR && gTxN == 0, "no off on the wire => not a pass, no vote (phase %u)", gAdPhase);
    NOVIOL();

    RegClear();                                              /* race: D0Exit takes the lock before the first step of the self test => no write at all */
    RegS(L"AdspMode", 2); RegS(L"AdspTestKey", T_KEY);
    Boot(Q_FREE);
    Sec(120);
    CHECK(gAdDryDone && gHookN == 0, "dry done");
    gOnLock = HookD0Exit;
    Sec(30);
    CHECK(gHookN == 1 && gAdStop && !gAdLive && gAdPhase == 0 && gRwMaps == 0 && gIpccMaps == 0 && RegG(L"AdspTestKey") == T_KEY, "stop wins the lock before 'on': not armed, key kept");
    WORLD_UNTOUCHED("race before on");

    RegClear();                                              /* race: D0Exit (without writes) takes the lock before the marker is removed after the test */
    RegS(L"AdspMode", 2); RegS(L"AdspTestKey", T_KEY);
    Boot(Q_FREE);
    Sec(145);
    CHECK(gAdPhase == 4 && RegG(L"Adsp_Pend") == 1, "passed, marker still set");
    t = gWlN;
    Sec(290);
    gOnLock = HookD0Exit;
    Sec(15);
    CHECK(gHookN == 1 && gAdStop && gWlN == t && RegG(L"Adsp_Pend") == 1, "stop wins the lock before the marker is cleared after writes: marker stays");
    NOVIOL();

    RegClear();                                              /* race: sleep / D0 exit comes while a late read waits for the lock */
    RegS(L"AdspMode", 2); RegS(L"AdspTestKey", T_KEY);
    Boot(Q_FREE);
    gTxnDead = 1;
    for (t = 0; !gAdKillNow && t < 300; t++) Sec(1);
    CHECK(gAdKillNow && gAd.P.TLateOn == 1 && gAd.P.TLateN == 0, "killed on the timeout tick");
    t = gRdN;
    gOnLock = HookClean;
    Sec(3);
    CHECK(gHookN == 1 && gRdN == t && gAd.P.TLateN == 0, "gClean set while the late read waits for the lock: no read");
    gClean = 0;
    gOnLock = HookNoMmio;
    Sec(3);
    CHECK(gHookN == 2 && gRdN == t && gAd.P.TLateN == 0, "gNoMmio set while the late read waits for the lock: no read");
    gNoMmio = 0;
    Sec(1);
    CHECK(gRdN == t + 3 && gAd.P.TLateN == 1 && gMxBad == 0, "late read resumes");
    NOVIOL();
}
#endif

#if HAVE_SVC
static unsigned int gHookRc;
static void HookVote(void) { gUs += 5000; gHookRc = (unsigned int)gIf.Vote(gIf.Context, 0, 3, 2); }

static void SvcBoot(int q)
{
    NTSTATUS st = 1;
    RegClear();
    RegS(L"AdspMode", 3); RegS(L"AdspSvcKey", S_KEY);
    Boot(q);
    CHECK(Qi(&GUID_PIPADSP_PEPIF, sizeof(AD_PEPIF), 2, &st) == TRUE && st == STATUS_SUCCESS && gIf.Vote && gIf.Drop && gIf.LoadState && gIf.Pin &&
          gIf.Size == 64 && gIf.Version == 2, "pepif v2 handed out");
}
static void SvcUp(void)                                      /* as pipadsp before AUTH */
{
    SvcBoot(Q_FREE);
    CHECK(gIf.LoadState(gIf.Context, 0, TRUE) == STATUS_SUCCESS && gIf.Vote(gIf.Context, 0, 0xFFFFFFFFu, 0xFFFFFFFFu) == STATUS_SUCCESS, "svc on + vote");
    CHECK(gMsgN == 1 && gTxN == 2 && gTx[0].data == 7 && gTx[1].data == 5, "svc: on, top/top");
}

static void TestSvc(void)
{
    NTSTATUS st = 1;
    unsigned int t;

    RegClear();                                              /* no key: the GUID is ours, but refused */
    RegS(L"AdspMode", 3);
    Boot(Q_FREE);
    CHECK(Qi(&GUID_PIPADSP_PEPIF, sizeof(AD_PEPIF), 2, &st) == TRUE && st == STATUS_NOT_SUPPORTED && gIf.Vote == NULL, "no key: refused");
    {                                                        /* wrong service key (not 0, foreign, the test key): refused, nothing is touched */
        static const ULONG bad[3] = { S_KEY + 1, T_KEY, 1 };
        for (t = 0; t < 3; t++) {
            RegS(L"AdspSvcKey", bad[t]); RegS(L"AdspTestKey", T_KEY);
            Boot(Q_FREE);
            CHECK(Qi(&GUID_PIPADSP_PEPIF, sizeof(AD_PEPIF), 2, &st) == TRUE && st == STATUS_NOT_SUPPORTED && gIf.Vote == NULL, "wrong service key %x: refused", bad[t]);
            CHECK(AdIfLoad(NULL, 0, TRUE) == STATUS_DEVICE_NOT_READY && AdIfVote(NULL, 0, 0xFFFFFFFFu, 0xFFFFFFFFu) == STATUS_DEVICE_NOT_READY && !gAdLive &&
                  gRwMaps == 0 && RegG(L"AdspSvcKey") == bad[t], "wrong service key %x: direct calls refused, key kept", bad[t]);
            WORLD_UNTOUCHED("wrong service key");
        }
        RegClear();
        RegS(L"AdspMode", 3);
    }
    RegS(L"AdspSvcKey", S_KEY);
    Boot(Q_FREE);
    CHECK(Qi(&GUID_PIPADSP_PEPIF, sizeof(AD_PEPIF), 1, &st) == TRUE && st == STATUS_NOT_SUPPORTED && gIf.Vote == NULL, "v1 refused");
    CHECK(Qi(&GUID_PIPADSP_PEPIF, sizeof(AD_PEPIF) - 8, 2, &st) == TRUE && st == STATUS_NOT_SUPPORTED, "short size refused");
    CHECK(Qi(&kOther, sizeof(AD_PEPIF), 2, &st) == FALSE, "foreign GUID is not ours");
    Sec(300);
    CHECK(gMapN == 0 && gRdN == 0, "service: nothing until the first call");
    RegS(L"Adsp_AutoKill", 1);
    Boot(Q_FREE);
    CHECK(Qi(&GUID_PIPADSP_PEPIF, sizeof(AD_PEPIF), 2, &st) == TRUE && st == STATUS_NOT_SUPPORTED, "killed: refused");

    /* boot E, success: on, vote, pin, HANDOVER => only the votes; a shutdown releases nothing */
    SvcUp();
    CHECK(gPendAtMap == 1 && gKeyAtWr == 0 && gPendAtWr == 1 && RegG(L"AdspSvcKey") == 0, "marker and key before the first write");
    CHECK(gIf.Pin(gIf.Context, 0) == STATUS_SUCCESS, "pin before AUTH");
    t = gWlN;
    CHECK(gIf.Drop(gIf.Context, 0, PA_DR_PREAUTH) == STATUS_INVALID_DEVICE_STATE && gIf.LoadState(gIf.Context, 0, FALSE) == STATUS_INVALID_DEVICE_STATE &&
          gWlN == t, "pinned: no drop, no off");
    CHECK(gIf.Drop(gIf.Context, 0, PA_DR_HANDOVER) == STATUS_SUCCESS && gTxN == 4 && gTx[3].data == 0 && gMsgN == 1, "handover drops votes only");
    t = gWlN;
    gFailSafe = FS_TSENS;
    Sec(2);
    AdD0Exit();
    AdShutdown();
    CHECK(gWlN == t && gMsgN == 1 && RegG(L"Adsp_Pend") == 0 && !gAdKillNow, "running ADSP: FailSafe, D0Exit and shutdown remove nothing");
    NOVIOL();

    /* pin, result unknown / time-out: everything is held until shutdown */
    for (t = PA_DR_TIMEOUT; t <= PA_DR_UNSURE; t++) {
        unsigned int w;
        SvcUp();
        (void)gIf.Pin(gIf.Context, 0);
        w = gWlN;
        CHECK(gIf.Drop(gIf.Context, 0, t) == STATUS_SUCCESS && gWlN == w, "Drop(%u) keeps", t);
        gFailSafe = FS_TSENS;
        Sec(2);
        AdD0Exit();
        AdShutdown();
        CHECK(gWlN == w && gTxN == 2 && gMsgN == 1 && gAd.P.Hw[0] == 7, "reason %u: votes and load_state survive FailSafe / D0Exit / shutdown", t);
        NOVIOL();
    }

    /* pin and D0Exit without any Drop (a shutdown in the middle of AUTH) */
    SvcUp();
    (void)gIf.Pin(gIf.Context, 0);
    t = gWlN;
    AdD0Exit();
    CHECK(gWlN == t && gAdAutoN == 1 && gAd.P.PinSkipN == 2, "pinned D0Exit removes nothing");
    CHECK(gIf.Vote(gIf.Context, 0, 0, 0) == STATUS_DEVICE_NOT_READY && gIf.Drop(gIf.Context, 0, PA_DR_AUTHFAIL) == STATUS_DEVICE_NOT_READY && gWlN == t,
          "after D0Exit the service is closed");
    NOVIOL();

    /* AUTH_DENIED: Drop, then a separate off */
    SvcUp();
    (void)gIf.Pin(gIf.Context, 0);
    CHECK(gIf.Drop(gIf.Context, 0, PA_DR_AUTHFAIL) == STATUS_SUCCESS && gTxN == 4 && gMsgN == 1, "denied: votes dropped, no off inside Drop");
    CHECK(gIf.LoadState(gIf.Context, 0, FALSE) == STATUS_SUCCESS && gMsgN == 2 && strstr(gMsg[1], "val: off}"), "denied: explicit off");
    NOVIOL();

    /* failure before AUTH, no pin: D0Exit releases both; FailSafe from the tick -- the same, once */
    SvcUp();
    AdD0Exit();
    CHECK(gTxN == 4 && gTx[2].data == 0 && gMsgN == 2 && gAdDropped, "unpinned D0Exit: votes, then off");
    NOVIOL();
    SvcUp();
    gFailSafe = FS_TSENS;
    Sec(1);
    CHECK(gTxN == 4 && gMsgN == 2 && gAdStop && gAdWhy == AD_W_STOP, "unpinned FailSafe: auto drop from the tick");
    t = gWlN;
    Sec(5);
    AdD0Exit();
    CHECK(gWlN == t && gAdAutoN == 1, "only once");
    NOVIOL();
    SvcUp();
    gFailSafe = FS_D0EXIT | FS_SYSSTATE;                     /* power is no FailSafe */
    t = gWlN;
    Sec(3);
    CHECK(gWlN == t && !gAdStop, "power reasons alone do not trigger the auto drop");
    AdShutdown();
    CHECK(gWlN == t && gAdStop, "IRP_MJ_SHUTDOWN touches no hardware");
    AdD0Exit();
    CHECK(gTxN == 4 && gMsgN == 2, "the D0Exit that follows does the unpinned drop");
    NOVIOL();

    /* refused calls */
    SvcUp();
    t = gWlN;
    gIrql = 2;
    CHECK(gIf.Vote(gIf.Context, 0, 0, 0) == STATUS_ACCESS_DENIED && gIf.Drop(gIf.Context, 0, 1) == STATUS_ACCESS_DENIED &&
          gIf.LoadState(gIf.Context, 0, FALSE) == STATUS_ACCESS_DENIED && gIf.Pin(gIf.Context, 0) == STATUS_ACCESS_DENIED && gWlN == t, "DISPATCH refused");
    gIrql = 0;
    CHECK(gIf.Vote(gIf.Context, 0, 8, 0) == STATUS_INVALID_PARAMETER && gIf.Vote(gIf.Context, 5, 0, 0) == STATUS_INVALID_PARAMETER &&
          gIf.LoadState(gIf.Context, 1, TRUE) == STATUS_INVALID_PARAMETER && gIf.Drop(gIf.Context, 0, 9) == STATUS_INVALID_PARAMETER && gWlN == t, "bad arguments");
    gClean = 1;
    CHECK(gIf.Vote(gIf.Context, 0, 0, 0) == STATUS_DEVICE_NOT_READY && gWlN == t, "out of D0");
    gClean = 0;
    gRpMode = 1;
    CHECK(gIf.Vote(gIf.Context, 0, 0, 0) == STATUS_DEVICE_NOT_READY && gWlN == t, "other module");
    gRpMode = 0;
    CHECK(gMxBad == 0, "mutex balanced");
    NOVIOL();

    SvcBoot(Q_PART);                                         /* dirty dry: the service is not armed, the key is whole */
    CHECK(gIf.LoadState(gIf.Context, 0, TRUE) == STATUS_DEVICE_NOT_READY && gIf.Vote(gIf.Context, 0, 0xFFFFFFFFu, 0xFFFFFFFFu) == STATUS_DEVICE_NOT_READY, "dirty dry");
    CHECK(gAdWhy == AD_W_DIRTY && RegG(L"AdspSvcKey") == S_KEY && gRwMaps == 0, "not armed");
    WORLD_UNTOUCHED("dirty service");

    SvcUp();                                                 /* AutoKill itself does not touch the hardware (even without a pin): off goes only from D0Exit */
    gTxnDead = 1;
    CHECK(gIf.Drop(gIf.Context, 0, PA_DR_PREAUTH) == STATUS_IO_DEVICE_ERROR && gAdKillNow && gMsgN == 1, "kill without pin sends nothing");
    CHECK(gIf.LoadState(gIf.Context, 0, FALSE) == STATUS_DEVICE_NOT_READY && gMsgN == 1, "killed service is closed");
    AdD0Exit();
    CHECK(gMsgN == 2 && strstr(gMsg[1], "val: off}") && gTxN == 2, "D0Exit: off still goes (QMP not latched), stuck TCS untouched");
    gViol = 0;

    SvcBoot(Q_FREE);                                         /* the first arming failed (the key was not erased), the marker was removed after 60 s, the second -- with the marker */
    gFailName = L"AdspSvcKey";
    CHECK(gIf.LoadState(gIf.Context, 0, TRUE) == STATUS_DEVICE_NOT_READY && gAdDryDone && !gAdLive && gAdWhy == AD_W_KEY && RegG(L"Adsp_Pend") == 1, "service: key not erased, not armed");
    gFailName = NULL;
    Sec(70);
    CHECK(RegG(L"Adsp_Pend") == 0 && gWlN == 0, "service: marker cleared 60 s after the dry");
    CHECK(gIf.LoadState(gIf.Context, 0, TRUE) == STATUS_SUCCESS && gAdLive && gPendAtWr == 1 && gKeyAtWr == 0 && RegG(L"Adsp_Pend") == 1 && gMsgN == 1,
          "service: armed on the retry with the marker back on disk (%d)", gPendAtWr);
    NOVIOL();

    SvcUp();                                                 /* race: a pepif call writes while the tick waits for the lock to remove the marker */
    Sec(295);
    CHECK(RegG(L"Adsp_Pend") == 1 && gHookN == 0, "service: marker is held 5 min after the last write");
    gOnLock = HookVote;
    gHookRc = 1;
    Sec(10);
    CHECK(gHookN == 1 && gHookRc == STATUS_SUCCESS && gTxN == 4 && gTx[2].data == 3 && gTx[3].data == 2, "a pepif vote got the lock first");
    CHECK(RegG(L"Adsp_Pend") == 1, "marker is not cleared right after a fresh write");
    Sec(280);
    CHECK(RegG(L"Adsp_Pend") == 1, "still held");
    Sec(25);
    CHECK(RegG(L"Adsp_Pend") == 0 && gMxBad == 0, "cleared 5 min after that write");
    NOVIOL();

    SvcBoot(Q_FREE);                                         /* hardware error in the service => AutoKill, but nothing is released while pinned */
    CHECK(gIf.LoadState(gIf.Context, 0, TRUE) == STATUS_SUCCESS && gIf.Vote(gIf.Context, 0, 0xFFFFFFFFu, 0xFFFFFFFFu) == STATUS_SUCCESS, "up");
    (void)gIf.Pin(gIf.Context, 0);
    gTxnDead = 1;
    CHECK(gIf.Drop(gIf.Context, 0, PA_DR_HANDOVER) == STATUS_IO_DEVICE_ERROR && gAdKillNow && RegG(L"Adsp_AutoKill") == 1, "stuck handover drop => kill");
    t = gWlN;
    AdD0Exit();
    CHECK(gWlN == t && gMsgN == 1, "auto-kill of the module removes nothing");
    NOVIOL();
}
#endif

#if ADSP_WR_ALLOWED && !HAVE_SVC
static void TestNoSvc(void)                                  /* build for boot C: no service key => mode 3 does not write with any value */
{
    static const ULONG k[5] = { 0, 0, S_KEY, T_KEY, 0xFFFFFFFFu };
    NTSTATUS st = 1;
    unsigned int i;

    for (i = 0; i < 5; i++) {
        RegClear();
        RegS(L"AdspMode", 3); RegS(L"AdspTestKey", T_KEY); RegS(L"AdspUpOk", 1);
        if (i != 0) RegS(L"AdspSvcKey", k[i]);
        Boot(Q_FREE);
        CHECK(Qi(&GUID_PIPADSP_PEPIF, sizeof(AD_PEPIF), 2, &st) == TRUE && st == STATUS_NOT_SUPPORTED && gIf.Vote == NULL, "build C, svc key %x: no pepif", k[i]);
        CHECK(AdIfVote(NULL, 0, 0xFFFFFFFFu, 0xFFFFFFFFu) == STATUS_DEVICE_NOT_READY && AdIfLoad(NULL, 0, TRUE) == STATUS_DEVICE_NOT_READY &&
              AdIfDrop(NULL, 0, 1) == STATUS_DEVICE_NOT_READY && AdIfPin(NULL, 0) == STATUS_DEVICE_NOT_READY, "build C, svc key %x: direct calls refused", k[i]);
        Sec(400);
        CHECK(!gAdLive && gRwMaps == 0 && gIpccMaps == 0 && RegG(L"AdspTestKey") == T_KEY, "build C, svc key %x: never armed", k[i]);
        WORLD_UNTOUCHED("build C, mode 3");
    }
    NOVIOL();
}
#endif

#if ADSP_WR_ALLOWED && !HAVE_SELF
static void TestNoSelf(void)                                 /* build with only the service key: mode 2 -- only dry with any value */
{
    static const ULONG k[5] = { 0, 0, T_KEY, S_KEY, 0xFFFFFFFFu };
    unsigned int i;

    for (i = 0; i < 5; i++) {
        RegClear();
        RegS(L"AdspMode", 2); RegS(L"AdspSvcKey", S_KEY);
        if (i != 0) RegS(L"AdspTestKey", k[i]);
        Boot(Q_FREE);
        Sec(400);
        CHECK(gAdDryDone && gAdWhy == AD_W_NOWR && !gAdLive && gRwMaps == 0 && gIpccMaps == 0 && RegG(L"AdspSvcKey") == S_KEY, "build E, test key %x: mode 2 is a dry", k[i]);
        WORLD_UNTOUCHED("build E, mode 2");
    }
    NOVIOL();
}
#endif

#if !ADSP_WR_ALLOWED
static void TestNoWr(void)                                   /* build as in the driver: ADSP_WR_ALLOWED 0 */
{
    NTSTATUS st = 1;

    CHECK(ADSP_WR_ALLOWED == 0, "default ADSP_WR_ALLOWED must be 0");
    RegClear();
    RegS(L"AdspMode", 2); RegS(L"AdspTestKey", T_KEY); RegS(L"AdspSvcKey", S_KEY); RegS(L"AdspUpOk", 1);
    Boot(Q_FREE);
    Sec(400);
    CHECK(gAdDryDone && gAdWhy == AD_W_NOWR && !gAdLive && gRwMaps == 0 && gIpccMaps == 0 && PaDryClean(&gAdDry.P, 0), "mode 2 + key acts as dry");
    CHECK(RegG(L"AdspTestKey") == T_KEY, "key not consumed");
    AdD0Exit();
    AdShutdown();
    WORLD_UNTOUCHED("no-write build, mode 2");
    RegS(L"AdspMode", 3);
    Boot(Q_FREE);
    CHECK(Qi(&GUID_PIPADSP_PEPIF, sizeof(AD_PEPIF), 2, &st) == TRUE && st == STATUS_NOT_SUPPORTED && gIf.Vote == NULL, "mode 3 + key: no pepif");
    Sec(400);
    CHECK(gMapN == 0 && gRdN == 0, "mode 3 without pepif does nothing");
    CHECK(AdIfVote(NULL, 0, 0xFFFFFFFFu, 0xFFFFFFFFu) == STATUS_DEVICE_NOT_READY && AdIfLoad(NULL, 0, TRUE) == STATUS_DEVICE_NOT_READY &&
          AdIfDrop(NULL, 0, 1) == STATUS_DEVICE_NOT_READY && AdIfPin(NULL, 0) == STATUS_DEVICE_NOT_READY, "direct calls refused");
    CHECK(gRwMaps == 0 && gIpccMaps == 0, "never a writable map");
    WORLD_UNTOUCHED("no-write build, mode 3");
    NOVIOL();
}
#endif

/* ================================================================== 3.0.0.30: device interface pepif (AdDeviceAdd) */
/* GUID and sizes from the CONTRACT of pipadsp (pipadsp/pipadsp_pepif.h): not from pipapep_adsp.h, so that a mutant of the GUID is seen. */
static const GUID kPepifContract = { 0x5ceceab2, 0xbfcb, 0x4dd7, { 0x90, 0x05, 0x4c, 0xd6, 0x1c, 0x20, 0x06, 0x93 } };
#define CONTRACT_SIZE 64
#define CONTRACT_VER  2
static struct WDFDEVICE__ { int x; } gDevObj;

/* A snapshot of the WHOLE state of the module (every static variable of pipapep_adsp.h) and of the counters of the world: "nothing changed" = memcmp. */
#define SNAP_LIST(X) X(gAdMode) X(gAdKeyT) X(gAdKeyS) X(gAdUpOk) X(gAdKillPar) X(gAdPendPrev) X(gAdFails) X(gAdWhy) X(gAdPhase) \
    X(gAdSeh) X(gAdMapRc) X(gAdDryMs) X(gAdWrMs) X(gAdHoldMs) X(gAdIfN) X(gAdIfLast) X(gAdQiN) X(gAdAutoN) X(gAdEver) X(gAdKillNow) \
    X(gAdDryDone) X(gAdLive) X(gAdPend) X(gAdStop) X(gAdDropped) X(gAdMxOk) X(gAdPendSt) X(gAdClrSt) X(gAdKillSt) X(gAdKeySt) \
    X(gAdDirty) X(gAdMap) X(gAdPage) X(gAdDry) X(gAd) X(gAdMx) X(gAdCtx) X(gFlushNow) X(gFailSafe) X(gClean) X(gNoMmio) \
    X(gRegWr) X(gPuts) X(gPools) X(gRegRd) X(gMxDepth) X(gMapN) X(gRdN) X(gWlN) X(gKickN) X(gTxN) X(gMsgN) X(gReg) X(gRegN)
#define SNAP_SZ(v) + sizeof(v)
#define SNAP_CP(v) memcpy(p, (const void *)&(v), sizeof(v)); p += sizeof(v);
#if AD_SVC_BUILD
#define SNAP_TOTAL (0 SNAP_LIST(SNAP_SZ) + sizeof(gAdDiSt))
#else
#define SNAP_TOTAL (0 SNAP_LIST(SNAP_SZ))
#endif
static void Snap(unsigned char *p)
{
    SNAP_LIST(SNAP_CP)
#if AD_SVC_BUILD
    memcpy(p, &gAdDiSt, sizeof(gAdDiSt));
#endif
}
static void DiBoot(ULONG mode, ULONG keyT, ULONG keyS, ULONG kill, ULONG pend)
{
    RegClear();
    RegS(L"AdspMode", mode);
    if (keyT) RegS(L"AdspTestKey", keyT);
    if (keyS) RegS(L"AdspSvcKey", keyS);
    if (kill) RegS(L"Adsp_AutoKill", kill);
    if (pend) RegS(L"Adsp_Pend", pend);
    Boot(Q_FREE);
}
/* pipadsp DspHalPepGet (pipadsp.c): QUERY_INTERFACE with GUID / Size / Version of the contract, accepted under the same conditions. */
static int PipadspAccepts(void)
{
    NTSTATUS st = 1;
    if (Qi(&kPepifContract, CONTRACT_SIZE, CONTRACT_VER, &st) != TRUE || !NT_SUCCESS(st)) return 0;
    return gIf.Size == CONTRACT_SIZE && gIf.Version == CONTRACT_VER && gIf.Vote != NULL && gIf.Drop != NULL && gIf.LoadState != NULL &&
           gIf.Pin != NULL;
}

static void TestDi(void)
{
    static const ULONG modes[] = { 0, 1, 2, 4, 7 };
    static unsigned char a[SNAP_TOTAL], b[SNAP_TOTAL];
    unsigned int i, k;

    /* Outside AdspMode 3 (any build, any keys / kill): AdDeviceAdd changes NOTHING and calls nothing. */
    for (i = 0; i < sizeof(modes) / sizeof(modes[0]); i++) {
        for (k = 0; k < 4; k++) {
            DiBoot(modes[i], k == 1 || k == 3 ? T_KEY : 0, k >= 1 ? S_KEY : 0, k == 2, 0);
            Snap(a);
            AdDeviceAdd(&gDevObj);
            AdDeviceAdd(&gDevObj);
            Snap(b);
            CHECK(gDiN == 0 && memcmp(a, b, sizeof(a)) == 0, "mode %u keys %u: AdDeviceAdd changes nothing (%d calls)", modes[i], k, gDiN);
            if (modes[i] == 1 || modes[i] == 2) {             /* and later: after dry / the self test the value Adsp_DiSt does not appear */
                Sec(130);
                CHECK(gDiPutN == 0 && gDiN == 0 && (gPuts > 0 || gAdKillNow), "mode %u keys %u: no Adsp_DiSt in the flush (%d)", modes[i], k, gDiPutN);
            }
        }
    }
#if AD_SVC_BUILD
    /* Mode 3, the right service key: exactly one registration, the GUID of the contract, no reference string, our device; no write,
     * mapping or read of the hardware; the key is NOT used up (only the first pepif call uses it). */
    DiBoot(3, 0, S_KEY, 0, 0);
    AdDeviceAdd(&gDevObj);
    CHECK(gDiN == 1 && gDiDev == &gDevObj && memcmp(&gDiGuid, &kPepifContract, sizeof(GUID)) == 0 && gDiRef == NULL,
          "mode 3: one WdfDeviceCreateDeviceInterface with the contract GUID");
    CHECK(gAdDiSt == STATUS_SUCCESS && gDiWorld == 0 && gRegWr == 0 && gMapN == 0 && gRdN == 0 && gPools == 0 && gMxDepth == 0,
          "mode 3: registration only, nothing else (%d reg writes, %u maps)", gRegWr, gMapN);
    CHECK(RegG(L"AdspSvcKey") == S_KEY && gAdKeyS == S_KEY && !gAdDryDone && !gAdLive, "mode 3: key not consumed by the registration");
    AdDeviceAdd(&gDevObj);
    CHECK(gDiN == 1, "mode 3: once per boot (%d)", gDiN);
    CHECK(gAdEver && gFlushNow == 1, "mode 3: Adsp_* go to disk without pipadsp calls");
    AdFlush(0);
    CHECK(gDiPutN == 1 && gDiPutV == 0, "mode 3: Adsp_DiSt = 0 (%d, %x)", gDiPutN, gDiPutV);
    CHECK(PipadspAccepts() && gIf.Context != NULL && gIf.InterfaceReference != NULL && gIf.InterfaceDereference != NULL, "mode 3: pipadsp's QUERY_INTERFACE is accepted (Size 64, Version 2, 4 functions)");
    CHECK(gRegWr == 0 && gMapN == 0 && gRdN == 0, "mode 3: QUERY_INTERFACE alone touches nothing");
    WORLD_UNTOUCHED("mode 3, interface + QUERY_INTERFACE");
    Sec(400);                                                /* without pepif calls the service does nothing */
    CHECK(gMapN == 0 && gRdN == 0 && gRegWr == 0 && RegG(L"AdspSvcKey") == S_KEY, "mode 3: idle service stays idle");
    /* Another / a zero key, kill by the parameter, kill at the start (marker of the previous boot): no registration, Adsp_DiSt = NOT_TRIED. */
    {
        static const ULONG bad[] = { 0, S_KEY ^ 1u, T_KEY };
        for (k = 0; k < 3; k++) {
            DiBoot(3, T_KEY, bad[k], 0, 0);
            AdDeviceAdd(&gDevObj);
            AdFlush(0);
            CHECK(gDiN == 0 && gAdDiSt == PEP_NOT_TRIED && gDiPutN == 1 && gDiPutV == (ULONG)PEP_NOT_TRIED && !PipadspAccepts(),
                  "mode 3, svc key %x: no interface", bad[k]);
            CHECK(gRegWr == 0 && gMapN == 0 && gRdN == 0, "mode 3, svc key %x: nothing else", bad[k]);
        }
    }
    /* EpssMode / RpmhMode != 0 in mode 3: pepif would refuse every call, so there is no interface; Adsp_DiSt = AD_DI_OTHER (not a success,
     * not "was not called"); the key is not used up, the hardware not touched. One after the other, and both together. */
    {
        static const ULONG rp[] = { 1, 0, 1 }, ep[] = { 0, 1, 1 };
        for (k = 0; k < 3; k++) {
            DiBoot(3, 0, S_KEY, 0, 0);
            gRpMode = rp[k];
            gEpsMode = ep[k];
            AdDeviceAdd(&gDevObj);
            AdFlush(0);
            CHECK(gDiN == 0 && gAdDiSt == AD_DI_OTHER && gDiPutN == 1 && gDiPutV == 0xE0300001u,
                  "mode 3, Rpmh %u Epss %u: no interface, Adsp_DiSt = other-module code (%d, %x)", rp[k], ep[k], gDiN, gDiPutV);
            CHECK(gRegWr == 0 && gMapN == 0 && gRdN == 0 && RegG(L"AdspSvcKey") == S_KEY && !gAdLive, "mode 3, Rpmh %u Epss %u: nothing else", rp[k], ep[k]);
            gRpMode = gEpsMode = 0;
        }
    }
    DiBoot(3, 0, S_KEY, 1, 0);
    AdDeviceAdd(&gDevObj);
    CHECK(gDiN == 0 && gAdDiSt == PEP_NOT_TRIED && !PipadspAccepts(), "mode 3 + Adsp_AutoKill: no interface");
    DiBoot(3, 0, S_KEY, 0, 1);
    CHECK(gAdKillNow, "mode 3 + Adsp_Pend from the last boot: killed at entry");
    AdDeviceAdd(&gDevObj);
    CHECK(gDiN == 0 && gAdDiSt == PEP_NOT_TRIED && !PipadspAccepts(), "mode 3 killed at entry: no interface");
    /* The registration failed: only the value; pepif as it was (nobody sends QUERY_INTERFACE to the stack, but there is no harm either). */
    DiBoot(3, 0, S_KEY, 0, 0);
    gDiRet = (NTSTATUS)0xC000009A;
    AdDeviceAdd(&gDevObj);
    AdDeviceAdd(&gDevObj);
    AdFlush(0);
    CHECK(gDiN == 1 && gAdDiSt == (NTSTATUS)0xC000009A && gDiPutV == 0xC000009Au && gRegWr == 0 && gMapN == 0,
          "mode 3: failed registration is only recorded, no retry");
    CHECK(PipadspAccepts(), "mode 3: QUERY_INTERFACE itself is unchanged");
#else
    /* Default build and build for boot C: mode 3 with any key -- no registration, and AdDeviceAdd changes nothing (as .29). */
    for (k = 0; k < 3; k++) {
        DiBoot(3, T_KEY, k == 0 ? S_KEY : (k == 1 ? 0 : T_KEY), 0, 0);
        Snap(a);
        AdDeviceAdd(&gDevObj);
        Snap(b);
        CHECK(gDiN == 0 && memcmp(a, b, sizeof(a)) == 0 && !PipadspAccepts(), "no-svc build, mode 3 keys %u: AdDeviceAdd changes nothing", k);
    }
#endif
    NOVIOL();
}

int main(void)
{
    TestWhitelist();
    TestLevels();
    TestRsc();
    TestClassify();
    TestHappy();
    TestDrop();
    TestDry();
    TestQmpFail();
    TestTcsFail();
    TestDiag();
    TestOff();
    TestDryDrv();
    TestRace();
    TestDi();
#if HAVE_SELF
    TestSelf();
#endif
#if HAVE_SVC
    TestSvc();
#endif
#if ADSP_WR_ALLOWED && !HAVE_SVC
    TestNoSvc();
#endif
#if ADSP_WR_ALLOWED && !HAVE_SELF
    TestNoSelf();
#endif
#if !ADSP_WR_ALLOWED
    TestNoWr();
    printf("adspoff: %d checks, %d failures\n", gChecks, gFail);
#elif defined(ADSP_BUILD_C)
    printf("adspc: %d checks, %d failures\n", gChecks, gFail);
#elif defined(ADSP_BUILD_E)
    printf("adspe: %d checks, %d failures\n", gChecks, gFail);
#else
    printf("adspsim: %d checks, %d failures\n", gChecks, gFail);
#endif
    return gFail != 0;
}
