/*
 * chgtest.c -- host tests for pipachg/chgcore.c (gcc, Linux). No WDK.
 * A simulated PM8150B (register file) and a simulated qcpmicext that applies FA0/FD0/FE4 as the A1 disasm says.
 * Build and mutation run: test/run.sh.  Exit 0 = all passed.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../chgcore.h"

static int g_fail, g_checks;
#define CHECK(c) do { g_checks++; if (!(c)) { g_fail++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

/* ------------------------------------------------------------------ simulated PMIC + qcpmicext */
static unsigned char R[0x10000];
static int readFailAddr = -1;          /* this address fails to read */
static int readFailAll;                /* every read fails */
static int sendFail;                   /* own sends fail (status) */
static int fd0Ignored;                 /* FD0 "succeeds" but 1366 does not change */
static int fa0Ignored;                 /* own/forwarded FA0 does not change 0x1370 (readback test) */
static int fa0FccForce;                /* FA0 leaves 0x1061 = 0x38 (FCC readback test) */
static int nSend, nFd0, nFe4, nRead, badRead, badSend, ownRaised, nRaiseFa0, nRaiseFd0;
static unsigned lastRaiseFa0[5];
static unsigned lastFe4[2];

static unsigned char Enc(unsigned v) { return (unsigned char)(v * 232u); }

static unsigned G32(const unsigned char *b, unsigned o) { return b[o] | b[o+1] << 8 | b[o+2] << 16 | (unsigned)b[o+3] << 24; }
static void P32(unsigned char *b, unsigned o, unsigned v) { b[o] = v; b[o+1] = v >> 8; b[o+2] = v >> 16; b[o+3] = v >> 24; }

/* what qcpmicext does with the requests (A1 1.2) */
static void QcpmicextApply(unsigned code, const unsigned char *b)
{
    if (code == CHG_IOCTL_FA0) {
        R[0x1061] = Enc(G32(b, 4)); R[0x1070] = Enc(G32(b, 8)); if (!fa0Ignored) R[0x1370] = Enc(G32(b, 12)); R[0x118C] = Enc(G32(b, 16));
        if (fa0FccForce) R[0x1061] = 0x38;
    } else if (code == CHG_IOCTL_FD0) {
        R[0x1342] = G32(b, 4) != 0;
        R[0x1366] = (R[0x1366] & ~3) | ((G32(b, 8) != 0) << 1) | (G32(b, 12) != 0);
    } else if (code == CHG_IOCTL_FE4) {
        R[0x1340] = b[4] != 0;
        R[0x1440] = (R[0x1440] & ~1) | (b[5] != 0);
    }
    /* ICL status follows the mode: HC -> 0x1370, USB -> 900 mA */
    R[0x1107] = (R[0x1366] & 1) ? R[0x1370] : CHG_ICL_USB900_CODE;
    R[0x1108] = R[0x1107];
}

static int SimRead(void *ctx, chg_u32 addr, chg_u8 *val)
{
    (void)ctx; nRead++;
    if (!ChgReadAllowed(addr)) badRead++;
    if (readFailAll || (int)addr == readFailAddr) return -1;
    *val = R[addr & 0xFFFF];
    return 0;
}

static int SimSend(void *ctx, chg_u32 code, const chg_u8 *in, chg_u32 inLen, chg_u32 *out0)
{
    unsigned char before = R[0x1366];
    int lowering = ChgOwnIoctlAllowed(code, in, inLen), raising = ChgOwnRaiseAllowed(code, in, inLen);
    (void)ctx; nSend++;
    if (!lowering && !raising) badSend++;
    if (raising && code == CHG_IOCTL_FA0) { unsigned k; nRaiseFa0++; for (k = 0; k < 5; k++) lastRaiseFa0[k] = G32(in, 4 * k); }
    if (raising && code == CHG_IOCTL_FD0) nRaiseFd0++;
    if (lowering && code == CHG_IOCTL_FD0) nFd0++;
    if (code == CHG_IOCTL_FE4) { nFe4++; lastFe4[0] = in[4]; lastFe4[1] = in[5]; }
    if (sendFail) { *out0 = CHG_QCPMICEXT_ERR; return 0; }
    if (!(code == CHG_IOCTL_FD0 && fd0Ignored)) QcpmicextApply(code, in);
    if (lowering && !(before & 1) && (R[0x1366] & 1)) ownRaised++;   /* a lowering request must never raise */
    *out0 = 0;
    return 0;
}

static void SimLog(void *ctx, chg_u32 ev, chg_u32 a, chg_u32 b) { (void)ctx; (void)ev; (void)a; (void)b; }

static const CHG_OPS OPS = { 0, SimRead, SimSend, SimLog };

/* state 3 of A0 (Xiaomi charger) + EPSS A JEITA values */
static void State3(void)
{
    memset(R, 0, sizeof(R));
    R[0x1061] = 0x20; R[0x1070] = 0x48; R[0x1090] = 0x19; R[0x1098] = 0x15; R[0x1099] = 0xF7; R[0x109A] = 0x58; R[0x109B] = 0x1C;
    R[0x1107] = 0x12; R[0x1108] = 0x12; R[0x1210] = 0x00; R[0x1307] = 0x01; R[0x1308] = 0x08; R[0x1309] = 0x01; R[0x1310] = 0x10;
    R[0x1342] = 0x01; R[0x1362] = 0x18; R[0x1366] = 0x06; R[0x1370] = 0xA0; R[0x150B] = 0x39; R[0x1506] = 0x02;
    readFailAddr = -1; readFailAll = 0; sendFail = 0; fd0Ignored = 0;
    nSend = nFd0 = nFe4 = nRead = badRead = badSend = ownRaised = nRaiseFa0 = nRaiseFd0 = 0; fa0Ignored = 0; fa0FccForce = 0;
}

static void Fa0Buf(unsigned char *b, unsigned fcc, unsigned fv, unsigned icl, unsigned dc)
{
    P32(b, 0, 1); P32(b, 4, fcc); P32(b, 8, fv); P32(b, 12, icl); P32(b, 16, dc);
}
static void Fd0Buf(unsigned char *b, unsigned p1, unsigned p2, unsigned p3)
{
    P32(b, 0, 1); P32(b, 4, p1); P32(b, 8, p2); P32(b, 12, p3);
}

/* full qcbattmngr SetCharge through the filter (FA0 -> FD0), then one watchdog tick: the plug-session raise */
static void SetCharge(CHG_STATE *st, unsigned icl)
{
    unsigned char a[20], d[16];
    Fa0Buf(a, 2100, 4349, icl, 0);
    ChgOnFa0(st, a, 20);
    QcpmicextApply(CHG_IOCTL_FA0, a);
    ChgOnFa0Done(st, 1, 0);
    Fd0Buf(d, 1, 1, (icl == 500 || icl == 900) ? 0 : 1);
    ChgOnFd0(st, &OPS, d, 16);
    QcpmicextApply(CHG_IOCTL_FD0, d);
    ChgOnFd0Done(st, 1, 0);
    ChgWatchdogTick(st, &OPS, st->Now);
}

static void InitArmed(CHG_STATE *st, int enabled, unsigned now)
{
    ChgInit(st, enabled, now);
    ChgSetArmed(st, 1, 0, 0, now);
}

/* armed at now-10, cable session open since now-9, T 31 C at now; no request sent yet */
static void Ready(CHG_STATE *st, unsigned now)
{
    State3();
    InitArmed(st, 1, now - 10);
    if (now >= 70) ChgTempUpdate(st, 1, 2731 + 310, now - 70);   /* hysteresis: 12..41 C held >= 60 s */
    st->QcpmicStarted = 1;
    ChgTempUpdate(st, 1, 2731 + 310, now - 10);
    ChgWatchdogTick(st, &OPS, now - 9);       /* opens the plug session (no qcbattmngr FA0 seen yet: no raise) */
    ChgTempUpdate(st, 1, 2731 + 310, now);    /* 31 C as in EPSS A k3 */
}

/* ------------------------------------------------------------------ tests */
static void TestFa0(void)
{
    CHG_STATE st; unsigned char a[24];
    Ready(&st, 100);
    Fa0Buf(a, 2100, 4349, 900, 77);
    ChgOnFa0(&st, a, 20);
    CHECK(G32(a, 12) == CHG_ICL_PREIMAGE);
    CHECK(G32(a, 4) == 2100 && G32(a, 8) == 4349 && G32(a, 16) == 77 && G32(a, 0) == 1);
    CHECK(Enc(G32(a, 12)) == 0x28);
    ChgOnFa0Done(&st, 1, 0);
    CHECK(st.Fa0Capped && st.FvOk);
    /* any ICL value is capped (TypeCThermMitigation R-b: 1500 -> 0x60 = 4.8 A stock) */
    Fa0Buf(a, 2100, 4349, 1500, 0); ChgOnFa0(&st, a, 20); CHECK(G32(a, 12) == CHG_ICL_PREIMAGE); ChgOnFa0Done(&st, 1, 0);
    /* FV that does not encode to 0x48 -> no HC later */
    Fa0Buf(a, 2100, 4350, 900, 0); ChgOnFa0(&st, a, 20); CHECK(!st.FvOk); ChgOnFa0Done(&st, 1, 0);
    /* failed FA0 -> not capped */
    Fa0Buf(a, 2100, 4349, 900, 0); ChgOnFa0(&st, a, 20); ChgOnFa0Done(&st, 1, CHG_QCPMICEXT_ERR); CHECK(!st.Fa0Capped);
    /* short buffer: unchanged, not capped */
    Fa0Buf(a, 2100, 4349, 900, 0); ChgOnFa0(&st, a, 19); CHECK(G32(a, 12) == 900); ChgOnFa0Done(&st, 1, 0); CHECK(!st.Fa0Capped);
    /* Enabled=0: pass-through */
    InitArmed(&st, 0, 100);
    Fa0Buf(a, 2100, 4349, 900, 0); ChgOnFa0(&st, a, 20); CHECK(G32(a, 12) == 900);
}

static void TestRaiseHappyPath(void)
{
    CHG_STATE st;
    Ready(&st, 100);
    SetCharge(&st, 900);
    CHECK(R[0x1370] == 0x28);
    CHECK((R[0x1366] & 7) == 7);       /* 0x1366 = 07: HC, USB51, USB3 bit untouched */
    CHECK(R[0x1342] == 1);
    CHECK(st.OurHc == 1 && st.Raises == 1 && st.RaiseAttempts == 1);
    CHECK(badRead == 0 && nSend == 2 && nRaiseFa0 == 1 && nRaiseFd0 == 1);   /* HC only by the own path */
    /* watchdog with everything fine: no further request */
    CHECK(ChgWatchdogTick(&st, &OPS, 101) == 0);
    CHECK(nSend == 2 && !st.Tripped);
}

struct Gate { unsigned addr; unsigned char bad; const char *name; };
static const struct Gate kGates[] = {
    {0x1070, 0x50, "fv"}, {0x1310, 0x00, "plugin"}, {0x150B, 0x38, "cc"}, {0x150B, 0x79, "src-mode"},
    {0x1506, 0x04, "rp1.5"}, {0x1506, 0x08, "rpstd"}, {0x1506, 0x12, "dam"}, {0x1308, 0x40, "qc3"}, {0x1308, 0x20, "qc2"},
    {0x1308, 0x01, "sdp"}, {0x1308, 0x48, "dcp+qc3"}, {0x1307, 0x03, "qc-charger"}, {0x1309, 0x02, "9v"}, {0x1309, 0x00, "no5v"},
    {0x1362, 0x1C, "hvdcp"}, {0x1090, 0x09, "jeita-off"}, {0x1210, 0x10, "therm-missing"},
    {0x1098, 0x00, "jeita-hot-0"}, {0x109A, 0xFF, "jeita-cold-ffff"},
};

/* context in which a qcbattmngr FD0 may KEEP our HC (keep-alive): our HC of the current plug session */
static void KeepCtx(CHG_STATE *st) { st->OurHc = 1; st->Plugged = 1; st->OneShotDone = 1; }

static void TestEachGateBlocksRaise(void)
{
    unsigned i;
    for (i = 0; i < sizeof(kGates) / sizeof(kGates[0]); i++) {
        CHG_STATE st;
        Ready(&st, 100);
        if (kGates[i].addr == 0x1098) R[0x1099] = 0x00;
        if (kGates[i].addr == 0x109A) R[0x109B] = 0xFF;
        if (kGates[i].addr == 0x1070) R[0x1070] = 0x48;  /* FA0 writes FV; corrupt after FA0 below */
        {
            unsigned char a[20], d[16];
            Fa0Buf(a, 2100, 4349, 900, 0); ChgOnFa0(&st, a, 20); QcpmicextApply(CHG_IOCTL_FA0, a); ChgOnFa0Done(&st, 1, 0);
            R[kGates[i].addr] = kGates[i].bad;
            KeepCtx(&st); Fd0Buf(d, 1, 1, 0); ChgOnFd0(&st, &OPS, d, 16);
            if (G32(d, 12) != 0) printf("  gate %s did not block\n", kGates[i].name);
            CHECK(G32(d, 12) == 0);
            /* stock HC request (ThermMitigation) is forced down as well */
            Fd0Buf(d, 1, 1, 1); ChgOnFd0(&st, &OPS, d, 16);
            CHECK(G32(d, 12) == 0);
        }
    }
    /* read failure of a gate register */
    {
        CHG_STATE st; unsigned char a[20], d[16];
        Ready(&st, 100);
        Fa0Buf(a, 2100, 4349, 900, 0); ChgOnFa0(&st, a, 20); QcpmicextApply(CHG_IOCTL_FA0, a); ChgOnFa0Done(&st, 1, 0);
        readFailAddr = 0x1506; KeepCtx(&st);
        Fd0Buf(d, 1, 1, 0); ChgOnFd0(&st, &OPS, d, 16); CHECK(G32(d, 12) == 0);
    }
    /* 0x1370 still 0xA0 (no FA0 seen) -> no raise; 0x1370 == 0 -> no raise */
    {
        CHG_STATE st; unsigned char d[16];
        Ready(&st, 100);
        st.Fa0Capped = 1; st.FvOk = 1; KeepCtx(&st);   /* pretend, but the register says 0xA0 */
        Fd0Buf(d, 1, 1, 0); ChgOnFd0(&st, &OPS, d, 16); CHECK(G32(d, 12) == 0);
        R[0x1370] = 0; Fd0Buf(d, 1, 1, 0); ChgOnFd0(&st, &OPS, d, 16); CHECK(G32(d, 12) == 0);
        R[0x1370] = 0x28; Fd0Buf(d, 1, 1, 0); ChgOnFd0(&st, &OPS, d, 16); CHECK(G32(d, 12) == 1);
        /* the same request without our HC in this session: never a new raise via qcbattmngr */
        st.OurHc = 0; Fd0Buf(d, 1, 1, 0); ChgOnFd0(&st, &OPS, d, 16); CHECK(G32(d, 12) == 0);
        st.OurHc = 1; st.Plugged = 0; Fd0Buf(d, 1, 1, 0); ChgOnFd0(&st, &OPS, d, 16); CHECK(G32(d, 12) == 0);
        st.Plugged = 1; st.OneShotDone = 0; Fd0Buf(d, 1, 1, 0); ChgOnFd0(&st, &OPS, d, 16); CHECK(G32(d, 12) == 0);
    }
}

static void TestTemperatureGates(void)
{
    CHG_STATE st; unsigned char a[20], d[16];
    static const struct { int ok; unsigned dk; unsigned age; int expect; } T[] = {
        {0, 0, 0, 0},               /* never any T */
        {1, 2731 + 405, 0, 1},      /* 40.5 C: 2 A band */
        {1, 2731 + 430, 0, 1},      /* 43.0 C edge */
        {1, 2731 + 431, 0, 0},      /* 43.1 C: stock */
        {1, 2731 + 460, 0, 0},      /* 46 C */
        {1, 2731 + 95, 0, 0},       /* 9.5 C */
        {1, 2731 + 310, 31, 0},     /* stale 31 s */
        {1, 2731 + 400, 0, 1},      /* 40.0 C edge: allowed */
        {1, 2731 + 100, 0, 1},      /* 10.0 C edge */
        {1, 5000, 0, 0},            /* implausible */
    };
    unsigned i;
    for (i = 0; i < sizeof(T) / sizeof(T[0]); i++) {
        State3();
        InitArmed(&st, 1, 1000);
        if (T[i].ok) ChgTempUpdate(&st, 1, T[i].dk, 1000 - T[i].age);
        st.Now = 1000;
        Fa0Buf(a, 2100, 4349, 900, 0); ChgOnFa0(&st, a, 20); QcpmicextApply(CHG_IOCTL_FA0, a); ChgOnFa0Done(&st, 1, 0);
        KeepCtx(&st); Fd0Buf(d, 1, 1, 0); ChgOnFd0(&st, &OPS, d, 16);
        if ((int)(G32(d, 12) != 0) != T[i].expect) printf("  temp case %u\n", i);
        CHECK((int)(G32(d, 12) != 0) == T[i].expect);
    }
}

static void TestPtccFd0(void)
{
    CHG_STATE st; unsigned char d[16];
    Ready(&st, 100);
    SetCharge(&st, 900);
    Fd0Buf(d, 0, 1, 0);
    ChgOnFd0(&st, &OPS, d, 16);
    CHECK(G32(d, 4) == 0 && G32(d, 8) == 1 && G32(d, 12) == 0);   /* unchanged {1,0,1,0} */
    /* hypothetical p[1]==0 with HC and failed gates: only lowered */
    R[0x1506] = 0x04;
    Fd0Buf(d, 0, 1, 1); ChgOnFd0(&st, &OPS, d, 16); CHECK(G32(d, 12) == 0);
    /* Enabled=0: everything unchanged */
    InitArmed(&st, 0, 100);
    Fd0Buf(d, 1, 1, 0); ChgOnFd0(&st, &OPS, d, 16); CHECK(G32(d, 12) == 0);
    Fd0Buf(d, 1, 1, 1); ChgOnFd0(&st, &OPS, d, 16); CHECK(G32(d, 12) == 1);
    /* short FD0: unchanged */
    InitArmed(&st, 1, 100);
    Fd0Buf(d, 1, 1, 0); ChgOnFd0(&st, &OPS, d, 15); CHECK(G32(d, 12) == 0);
}

/* every violation with HC on (from anyone) -> FD0 {1,1,1,0}, readback, Tripped; never upward */
struct Viol { unsigned addr; unsigned char bad; };
static const struct Viol kViol[] = {
    {0x1370, 0x30}, {0x1370, 0x00}, {0x1107, 0x2C}, {0x1070, 0x50}, {0x1310, 0x00}, {0x1506, 0x04}, {0x1308, 0x48},
    {0x1308, 0x04}, {0x1309, 0x02}, {0x1307, 0x03}, {0x1090, 0x0F}, {0x1210, 0x10}, {0x1362, 0x1C},
};

static void TestWatchdogViolations(void)
{
    unsigned i;
    for (i = 0; i < sizeof(kViol) / sizeof(kViol[0]); i++) {
        CHG_STATE st;
        Ready(&st, 100);
        SetCharge(&st, 900);
        CHECK((R[0x1366] & 1) == 1);
        R[kViol[i].addr] = kViol[i].bad;
        if (kViol[i].addr == 0x1107) R[0x1370] = 0x28;
        /* the simulator recomputes 0x1107 only on writes: keep the bad value */
        ChgWatchdogTick(&st, &OPS, 101);
        if (nFd0 != 1) printf("  violation %04x=%02x not lowered\n", kViol[i].addr, kViol[i].bad);
        CHECK(nFd0 == 1 && nFe4 == 0);
        CHECK((R[0x1366] & 7) == 6);
        CHECK(st.Tripped && !st.OurHc);
        CHECK(badSend == 0 && ownRaised == 0);
        /* after a trip a new qcbattmngr FD0 cannot raise */
        R[kViol[i].addr] = 0; State3(); R[0x1370] = 0x28;
        {
            unsigned char d[16]; Fd0Buf(d, 1, 1, 0); ChgOnFd0(&st, &OPS, d, 16); CHECK(G32(d, 12) == 0);
        }
    }
}

static void TestWatchdogTemperature(void)
{
    CHG_STATE st;
    /* 41.2 C with HC (2 A): held; 43.1 C: thermal stock (HC off, not a trip) */
    Ready(&st, 100); SetCharge(&st, 900);
    ChgTempUpdate(&st, 1, 2731 + 412, 105); ChgWatchdogTick(&st, &OPS, 105); CHECK(nFd0 == 0 && (R[0x1366] & 1));
    ChgTempUpdate(&st, 1, 2731 + 431, 106); ChgWatchdogTick(&st, &OPS, 106);
    CHECK(nFd0 == 1 && (R[0x1366] & 1) == 0 && !st.Tripped && st.Trips == 0 && st.ThermalStocks == 1);
    CHECK(st.Level == 0 && st.LastLevelFrom == 2 && st.LastLevelReason == CHG_R_T_HOT && st.LastLevelT == 431 && !st.OneShotDone);
    /* > 45 C: emergency trip */
    Ready(&st, 100); SetCharge(&st, 900);
    ChgTempUpdate(&st, 1, 2731 + 451, 105); ChgWatchdogTick(&st, &OPS, 105);
    CHECK(nFd0 == 1 && st.Tripped && st.TripReason == CHG_R_T_EMERG && st.Trips == 1);
    Ready(&st, 100); SetCharge(&st, 900);
    ChgTempUpdate(&st, 1, 2731 + 450, 105); ChgWatchdogTick(&st, &OPS, 105);
    CHECK(nFd0 == 1 && !st.Tripped && st.LastLevelReason == CHG_R_T_HOT);              /* 45.0: thermal, not emergency */
    /* T missing for > 60 s with HC -> thermal stock */
    Ready(&st, 100); SetCharge(&st, 900);
    ChgWatchdogTick(&st, &OPS, 160); CHECK(nFd0 == 0);
    ChgWatchdogTick(&st, &OPS, 161); CHECK(nFd0 == 1 && !st.Tripped && st.LastLevelReason == CHG_R_T_NONE);
    /* T < 10 with HC -> thermal stock */
    Ready(&st, 100); SetCharge(&st, 900);
    ChgTempUpdate(&st, 1, 2731 + 99, 110);
    ChgWatchdogTick(&st, &OPS, 110); CHECK(nFd0 == 1 && !st.Tripped && st.LastLevelReason == CHG_R_T_COLD);
}

static void TestWatchdogForeignHc(void)
{
    CHG_STATE st;
    /* stock HC (TypeCThermMitigation) with an arbitrary ICL while Enabled=0: still lowered */
    State3(); InitArmed(&st, 0, 100); ChgTempUpdate(&st, 1, 3041, 100);
    R[0x1366] = 0x07; R[0x1370] = 0x60;
    ChgWatchdogTick(&st, &OPS, 101);
    CHECK(nFd0 == 1 && (R[0x1366] & 1) == 0 && st.TripReason == CHG_R_ICL);
    /* without HC nothing is sent, even if 0x1107 > 900 mA (log only) */
    State3(); InitArmed(&st, 1, 100); R[0x1107] = 0x20;
    ChgWatchdogTick(&st, &OPS, 101);
    CHECK(nSend == 0 && st.NoHcAlarms == 1);
}

static void TestUnplug(void)
{
    CHG_STATE st; unsigned char o[12];
    memset(o, 0, sizeof(o));
    CHECK(ChgFb4IsUnplug(1, o, 12) == 1);
    P32(o, 0, 1); CHECK(ChgFb4IsUnplug(1, o, 12) == 0);
    P32(o, 8, CHG_QCPMICEXT_ERR); CHECK(ChgFb4IsUnplug(1, o, 12) == 1);
    P32(o, 8, 0); CHECK(ChgFb4IsUnplug(0, o, 12) == 1); CHECK(ChgFb4IsUnplug(1, o, 8) == 1);
    Ready(&st, 100); SetCharge(&st, 900);
    ChgNoteUnplug(&st);
    ChgWatchdogTick(&st, &OPS, 101);
    /* the cable still reads plugged: a NEW session is open (trip cleared, attempt not yet spent) */
    CHECK(nFd0 == 1 && st.Unplugs == 1 && st.Trips == 0 && st.Plugged && !st.OneShotDone && (R[0x1366] & 1) == 0);
    /* 0x1310 b4 = 0 under HC (cable gone before the FB4 event): also an unplug, not a trip */
    Ready(&st, 100); SetCharge(&st, 900); R[0x1310] = 0x00;
    ChgWatchdogTick(&st, &OPS, 101);
    CHECK(nFd0 == 1 && st.Unplugs == 1 && st.Trips == 0 && st.Tripped);
    /* read error of 0x1310 under HC: lowered as a trip (Errors), not counted as an unplug */
    Ready(&st, 100); SetCharge(&st, 900); readFailAddr = 0x1310;
    ChgWatchdogTick(&st, &OPS, 101);
    CHECK(nFd0 == 1 && st.Trips == 1 && st.Unplugs == 0 && st.TripReason == CHG_R_READ && st.Errors > 0);
    /* a violation is still a trip */
    Ready(&st, 100); SetCharge(&st, 900); R[0x1506] = 0x04;
    ChgWatchdogTick(&st, &OPS, 101);
    CHECK(st.Trips == 1 && st.Unplugs == 0 && st.TripReason == CHG_R_RP);
    /* unplug without HC: nothing */
    Ready(&st, 100); ChgNoteUnplug(&st); ChgWatchdogTick(&st, &OPS, 101); CHECK(nSend == 0 && !st.UnplugEvent);
}

static void TestEmergencySuspend(void)
{
    CHG_STATE st;
    Ready(&st, 100); SetCharge(&st, 900);
    fd0Ignored = 1;                         /* FD0 "ok" but HC stays */
    R[0x1310] = 0;
    ChgWatchdogTick(&st, &OPS, 101);
    CHECK(nFd0 == 2 && nFe4 == 1);
    CHECK(lastFe4[0] == 1 && lastFe4[1] == 1);
    CHECK(R[0x1340] == 1 && (R[0x1440] & 1) == 1);
    CHECK(st.Suspended && badSend == 0);
    /* rate limit: no new sequence in the next 4 s */
    ChgWatchdogTick(&st, &OPS, 102); CHECK(nFd0 == 2 && nFe4 == 1);
    /* FD0 returning 0x6D twice -> FE4 */
    Ready(&st, 100); SetCharge(&st, 900);
    sendFail = 1; R[0x1310] = 0;
    ChgWatchdogTick(&st, &OPS, 101);
    CHECK(nFd0 == 2 && nFe4 == 1);
    /* 0x1366 unreadable while HC was ours -> lowering; readback impossible -> FE4 */
    Ready(&st, 100); SetCharge(&st, 900);
    readFailAddr = 0x1366;
    ChgWatchdogTick(&st, &OPS, 101);
    CHECK(nFd0 == 2 && nFe4 == 1 && st.TripReason == CHG_R_READ_1366);
    /* 0x1366 unreadable and HC never seen: nothing sent */
    Ready(&st, 100); readFailAddr = 0x1366; ChgWatchdogTick(&st, &OPS, 101); CHECK(nSend == 0);
}

static void TestOwnIoctlPolicy(void)
{
    unsigned char b[16];
    const unsigned pmicWrite = (0x802Bu << 16) | 0x0FA0u;   /* qcpmic write IOCTL, built here only for the test */
    unsigned c;
    /* FD0: only {1,1,1,0}, 16 bytes */
    Fd0Buf(b, 1, 1, 0); CHECK(ChgOwnIoctlAllowed(CHG_IOCTL_FD0, b, 16));
    Fd0Buf(b, 1, 1, 1); CHECK(!ChgOwnIoctlAllowed(CHG_IOCTL_FD0, b, 16));
    Fd0Buf(b, 0, 1, 0); CHECK(!ChgOwnIoctlAllowed(CHG_IOCTL_FD0, b, 16));
    Fd0Buf(b, 1, 0, 0); CHECK(!ChgOwnIoctlAllowed(CHG_IOCTL_FD0, b, 16));
    Fd0Buf(b, 1, 1, 0); CHECK(!ChgOwnIoctlAllowed(CHG_IOCTL_FD0, b, 20));
    /* FE4: only suspend ON for both; lifting a suspend is never allowed */
    memset(b, 0, 16); P32(b, 0, 1); b[4] = 1; b[5] = 1; CHECK(ChgOwnIoctlAllowed(CHG_IOCTL_FE4, b, 8));
    b[4] = 0; CHECK(!ChgOwnIoctlAllowed(CHG_IOCTL_FE4, b, 8));
    b[4] = 1; b[5] = 0; CHECK(!ChgOwnIoctlAllowed(CHG_IOCTL_FE4, b, 8));
    b[4] = 0; b[5] = 0; CHECK(!ChgOwnIoctlAllowed(CHG_IOCTL_FE4, b, 8));
    b[4] = 2; b[5] = 1; CHECK(!ChgOwnIoctlAllowed(CHG_IOCTL_FE4, b, 8));
    /* nothing else: FA0, FBC, 106C, FA8, read, PMIC write */
    memset(b, 0, 16); P32(b, 0, 1); P32(b, 4, 1); P32(b, 8, 1);
    CHECK(!ChgOwnIoctlAllowed(pmicWrite, b, 12));
    CHECK(!ChgOwnIoctlAllowed(pmicWrite, b, 16));
    CHECK(!ChgOwnIoctlAllowed(CHG_IOCTL_FA0, b, 16));
    CHECK(!ChgOwnIoctlAllowed(CHG_IOCTL_PMIC_READ, b, 8));
    for (c = 0x801B0F00u; c < 0x801B1100u; c += 4)
        if (c != CHG_IOCTL_FD0 && c != CHG_IOCTL_FE4) CHECK(!ChgOwnIoctlAllowed(c, b, 16) && !ChgOwnIoctlAllowed(c, b, 8));
    CHECK(!ChgOwnIoctlAllowed(CHG_IOCTL_FD0, NULL, 16));
}

static void TestReadWhitelist(void)
{
    unsigned a, n = 0;
    for (a = 0; a < 0x10000; a++) n += ChgReadAllowed(a);
    CHECK(n == 19 && ChgReadAllowed(0x1061) && ChgReadAllowed(0x1108));
    CHECK(!ChgReadAllowed(0x1340) && !ChgReadAllowed(0x1440) && !ChgReadAllowed(0x1360) && !ChgReadAllowed(0x1700));
    CHECK(!ChgReadAllowed(0x4400) && !ChgReadAllowed(0x03DA0000u) && !ChgReadAllowed(0xB295500u));
    for (a = 0x1700; a < 0x1800; a++) CHECK(!ChgReadAllowed(a));
    for (a = 0x4400; a < 0x4500; a++) CHECK(!ChgReadAllowed(a));
}

static void TestBoot(void)
{
    unsigned n;
    CHG_STATE st;
    /* AddDevice: read only */
    CHECK(ChgBootDecide(0, 0) == CHG_BOOT_ATTACH);
    CHECK(ChgBootDecide(2, 0) == CHG_BOOT_ATTACH);
    CHECK(ChgBootDecide(3, 0) == CHG_BOOT_SKIP);
    CHECK(ChgBootDecide(7, 0) == CHG_BOOT_SKIP);
    CHECK(ChgBootDecide(0, 1) == CHG_BOOT_SKIP);
    CHECK(ChgBootDecide(0, 2) == CHG_BOOT_ATTACH);
    /* arming: increment, >= 3 before the increment -> refuse */
    CHECK(ChgArmDecide(0, 0, &n) == 1 && n == 1);
    CHECK(ChgArmDecide(2, 0, &n) == 1 && n == 3);
    CHECK(ChgArmDecide(3, 0, &n) == 0 && n == 3);
    CHECK(ChgArmDecide(0xFFFF, 0, &n) == 0 && n == 0xFFFF);
    /* R1: second device instance in the same boot: no increment */
    CHECK(ChgArmDecide(1, 1, &n) == 1 && n == 1);
    CHECK(ChgArmDecide(3, 1, &n) == 0 && n == 3);
    ChgInit(&st, 1, 0);
    CHECK(!ChgArmDue(&st, 119, 1));
    CHECK(!ChgArmDue(&st, 120, 0));
    CHECK(ChgArmDue(&st, 120, 1));
    ChgSetArmed(&st, 0, 0, 0, 120);
    CHECK(!st.Armed && st.ArmRefused && !ChgArmDue(&st, 500, 1));
    ChgInit(&st, 1, 0); ChgSetArmed(&st, 1, 0, 0, 130);
    CHECK(st.Armed && st.ArmTime == 130 && !ChgArmDue(&st, 500, 1));
}

static void TestStableReset(void)
{
    CHG_STATE st; unsigned t; int resets = 0;
    Ready(&st, 10);
    SetCharge(&st, 900);
    { unsigned at = 0;
      for (t = 11; t <= 710; t++) { if (t % 10 == 0) ChgTempUpdate(&st, 1, 3041, t); if (ChgWatchdogTick(&st, &OPS, t)) { resets++; at = t; } }
      CHECK(resets == 1 && st.ResetDone && at == CHG_STABLE_RESET_S); }
    /* an unplug under HC -> still reset (P3: not a trip) */
    Ready(&st, 10); SetCharge(&st, 900); resets = 0;
    for (t = 11; t <= 710; t++) { if (t % 10 == 0) ChgTempUpdate(&st, 1, 3041, t); if (t == 150) ChgNoteUnplug(&st); resets += ChgWatchdogTick(&st, &OPS, t); }
    CHECK(resets == 1 && st.Unplugs == 1);
    /* a trip -> never reset */
    Ready(&st, 10); SetCharge(&st, 900); resets = 0;
    for (t = 11; t <= 710; t++) { if (t % 10 == 0) ChgTempUpdate(&st, 1, 3041, t); if (t == 150) R[0x1309] = 2; resets += ChgWatchdogTick(&st, &OPS, t); }
    CHECK(st.Trips == 1);
    CHECK(resets == 0);
    /* qcpmicext not started -> never reset */
    Ready(&st, 10); st.QcpmicStarted = 0; resets = 0;
    for (t = 11; t <= 710; t++) resets += ChgWatchdogTick(&st, &OPS, t);
    CHECK(resets == 0);
    /* a read error -> never reset */
    Ready(&st, 10); resets = 0;
    for (t = 11; t <= 710; t++) { readFailAddr = (t == 15) ? 0x1107 : -1; resets += ChgWatchdogTick(&st, &OPS, t); }
    CHECK(resets == 0);
}

static void TestStableFromArm(void)
{
    CHG_STATE st; unsigned t, at = 0; int resets = 0;
    State3(); ChgInit(&st, 1, 0); st.QcpmicStarted = 1;
    st.Errors = 3;                                   /* errors before arming do not block the reset */
    for (t = 1; t <= 1000; t++) {
        if (t == 200) ChgSetArmed(&st, 1, 0, 0, t);
        if (t % 10 == 0) ChgTempUpdate(&st, 1, 3041, t);
        if (ChgWatchdogTick(&st, &OPS, t)) { resets++; at = t; }
    }
    CHECK(resets == 1 && at == 200 + CHG_STABLE_RESET_S);
}

/* P1: before arming the filter is a pure pass-through */
static void TestUnarmed(void)
{
    CHG_STATE st; unsigned char a[20], d[16]; CHG_EXIT_RESULT r;
    State3(); ChgInit(&st, 1, 10); st.QcpmicStarted = 1; ChgTempUpdate(&st, 1, 3041, 10);
    Fa0Buf(a, 2100, 4349, 900, 5); ChgOnFa0(&st, a, 20);
    CHECK(G32(a, 12) == 900 && st.Fa0Seen && st.Fa0Fcc == 2100 && st.Fa0Fv == 4349 && st.Fa0Dc == 5);
    QcpmicextApply(CHG_IOCTL_FA0, a); ChgOnFa0Done(&st, 1, 0);
    R[0x1370] = 0x28;                                  /* even with every gate open */
    Fd0Buf(d, 1, 1, 0); ChgOnFd0(&st, &OPS, d, 16); CHECK(G32(d, 12) == 0);
    Fd0Buf(d, 1, 1, 1); ChgOnFd0(&st, &OPS, d, 16); CHECK(G32(d, 12) == 1);   /* stock request untouched */
    R[0x1366] = 0x07; R[0x1370] = 0x60; R[0x1310] = 0;
    ChgWatchdogTick(&st, &OPS, 11);
    CHECK(nSend == 0 && nRead == 0);
    CHECK(ChgLower(&st, &OPS, CHG_R_ICL, 1) == CHG_LOWER_SKIPPED && nSend == 0 && !st.Tripped);
    ChgOnExit(&st, &OPS, &r);
    CHECK(nSend == 0 && nRead == 0 && r.Lower == -1 && r.Reg1366 == CHG_EXIT_NO_READ);
    ChgSetEnabled(&st, &OPS, 0); CHECK(nSend == 0);
}

/* 1.0.0.4: one raise attempt per plug session after arming */
static void PrepOneShot(CHG_STATE *st)
{
    unsigned char a[20], d[16];
    State3(); ChgInit(st, 1, 10); st->QcpmicStarted = 1;
    ChgTempUpdate(st, 1, 3041, 10); ChgTempUpdate(st, 1, 3041, 60); ChgTempUpdate(st, 1, 3041, 100);
    Fa0Buf(a, 2100, 4349, 900, 7); ChgOnFa0(st, a, 20); QcpmicextApply(CHG_IOCTL_FA0, a); ChgOnFa0Done(st, 1, 0);
    Fd0Buf(d, 1, 1, 0); ChgOnFd0(st, &OPS, d, 16); QcpmicextApply(CHG_IOCTL_FD0, d); ChgOnFd0Done(st, 1, 0);
    CHECK(R[0x1370] == 0xA0 && (R[0x1366] & 7) == 6 && nRead == 0);   /* stock start, untouched */
    ChgSetArmed(st, 1, 0, 0, 120);
    ChgTempUpdate(st, 1, 3041, 121);
    ChgWatchdogTick(st, &OPS, 121);                                   /* session opens, debounce */
    CHECK(nSend == 0 && st->Plugged && st->OneShotReason == CHG_R_DEBOUNCE);
    ChgTempUpdate(st, 1, 3041, 126);
}

static void Plug(CHG_STATE *st, int on, unsigned t) { R[0x1310] = on ? 0x10 : 0x00; if (!on) ChgNoteUnplug(st); ChgWatchdogTick(st, &OPS, t); }

static void TestPlugSessions(void)
{
    CHG_STATE st; unsigned i, t; int n; unsigned char d[16];
    /* A: plugged at arming -> raise after 5 s, own FA0 with qcbattmngr's FCC/FV/DcIcl */
    PrepOneShot(&st);
    ChgWatchdogTick(&st, &OPS, 126);
    CHECK(nRaiseFa0 == 1 && nRaiseFd0 == 1 && badSend == 0);
    CHECK(lastRaiseFa0[0] == 1 && lastRaiseFa0[1] == 2100 && lastRaiseFa0[2] == 4349 && lastRaiseFa0[3] == CHG_ICL_PREIMAGE && lastRaiseFa0[4] == 7);
    CHECK(R[0x1370] == 0x28 && (R[0x1366] & 7) == 7 && R[0x1061] == 0x20 && R[0x1070] == 0x48);
    CHECK(st.OneShotDone && st.OurHc && st.Raises == 1 && st.RaiseAttempts == 1 && st.OneShotReason == CHG_R_NONE);
    for (t = 127; t < 140; t++) ChgWatchdogTick(&st, &OPS, t);
    CHECK(nRaiseFa0 == 1 && nRaiseFd0 == 1 && nFd0 == 0);
    /* qcbattmngr FD0 during our HC: kept while the gates pass, dropped when T is hot */
    Fd0Buf(d, 1, 1, 0); ChgOnFd0(&st, &OPS, d, 16); CHECK(G32(d, 12) == 1);
    st.TempDeciC = 431;                                  /* > 43 C (sample-free: keeps the hysteresis hold) */
    Fd0Buf(d, 1, 1, 0); ChgOnFd0(&st, &OPS, d, 16); CHECK(G32(d, 12) == 0);
    st.TempDeciC = 430; Fd0Buf(d, 1, 1, 0); ChgOnFd0(&st, &OPS, d, 16); CHECK(G32(d, 12) == 1);
    st.TempDeciC = 310;
    ChgTempUpdate(&st, 1, 3041, 140);

    /* C: unplug under HC -> lowered (Unplugs, not a trip); replug -> debounce, 30 s gap, then a new raise */
    Plug(&st, 0, 141);
    CHECK(nFd0 == 1 && (R[0x1366] & 1) == 0 && st.Unplugs == 1 && st.Trips == 0 && !st.Plugged);
    Plug(&st, 1, 142); CHECK(st.Plugged && !st.OneShotDone);
    ChgWatchdogTick(&st, &OPS, 146); CHECK(nRaiseFd0 == 1 && st.OneShotReason == CHG_R_DEBOUNCE);
    ChgTempUpdate(&st, 1, 3041, 150);
    ChgWatchdogTick(&st, &OPS, 150); CHECK(nRaiseFd0 == 1 && st.OneShotReason == CHG_R_RATE);   /* 24 s since 126 */
    ChgTempUpdate(&st, 1, 3041, 156);
    ChgWatchdogTick(&st, &OPS, 156); CHECK(nRaiseFa0 == 2 && nRaiseFd0 == 2 && (R[0x1366] & 1) == 1 && st.RaiseAttempts == 2);
    ChgWatchdogTick(&st, &OPS, 200); CHECK(nRaiseFd0 == 2);                                    /* one per session */

    /* D: fast flapping (2 s on / 1 s off): no raise while it flaps, lowering each time HC was on */
    PrepOneShot(&st); ChgWatchdogTick(&st, &OPS, 126); CHECK(nRaiseFd0 == 1);
    for (t = 127; t < 200; t += 3) { Plug(&st, 0, t); ChgTempUpdate(&st, 1, 3041, t + 1); Plug(&st, 1, t + 1); }
    CHECK(nRaiseFd0 == 1 && (R[0x1366] & 1) == 0 && st.Unplugs == 1);
    ChgTempUpdate(&st, 1, 3041, 210); ChgWatchdogTick(&st, &OPS, 210);   /* stable 12 s, 84 s since 126 */
    CHECK(nRaiseFd0 == 2);

    /* E: 10 raises per boot, the 11th connection stays at 900 mA; lowering still works */
    PrepOneShot(&st);
    for (i = 0, t = 126; i < 12; i++, t += 40) {
        ChgTempUpdate(&st, 1, 3041, t);
        ChgWatchdogTick(&st, &OPS, t);
        Plug(&st, 0, t + 1);
        Plug(&st, 1, t + 2);
    }
    CHECK(nRaiseFd0 == CHG_RAISE_MAX_PER_BOOT && st.RaiseAttempts == CHG_RAISE_MAX_PER_BOOT && st.OneShotReason == CHG_R_LIMIT);
    CHECK((R[0x1366] & 1) == 0 && badSend == 0);
    n = nSend; R[0x1366] = 0x07; R[0x1309] = 0x02; ChgWatchdogTick(&st, &OPS, t + 10); CHECK(nSend == n + 1 && (R[0x1366] & 1) == 0);

    /* F: replug on a non-DCP / Rp-1.5A source -> FA0 cap only, no HC; next replug on the Xiaomi charger -> HC */
    PrepOneShot(&st); R[0x1308] = 0x01; ChgWatchdogTick(&st, &OPS, 126);
    CHECK(nRaiseFa0 == 1 && nRaiseFd0 == 0 && st.OneShotReason == CHG_R_APSD);
    ChgTempUpdate(&st, 1, 3041, 128); ChgWatchdogTick(&st, &OPS, 128);
    ChgTempUpdate(&st, 1, 3041, 170); R[0x1308] = 0x08; ChgWatchdogTick(&st, &OPS, 170);
    CHECK(nRaiseFa0 == 1 && nRaiseFd0 == 0);              /* same session, > 30 s later: no second attempt */
    R[0x1308] = 0x01;
    Plug(&st, 0, 171); R[0x1308] = 0x08; R[0x1506] = 0x04; Plug(&st, 1, 172);
    ChgTempUpdate(&st, 1, 3041, 205); ChgWatchdogTick(&st, &OPS, 205);
    CHECK(nRaiseFa0 == 2 && nRaiseFd0 == 0 && st.OneShotReason == CHG_R_RP);
    Plug(&st, 0, 206); R[0x1506] = 0x02; Plug(&st, 1, 207);
    ChgTempUpdate(&st, 1, 3041, 240); ChgWatchdogTick(&st, &OPS, 240);
    CHECK(nRaiseFa0 == 3 && nRaiseFd0 == 1 && (R[0x1366] & 1) == 1);

    /* G: T outside 12..41 C (hysteresis) at the session raise -> waits, attempt not spent; then 60 s hold */
    PrepOneShot(&st); ChgTempUpdate(&st, 1, 2731 + 415, 126); ChgWatchdogTick(&st, &OPS, 126);
    CHECK(nSend == 0 && !st.OneShotDone && st.OneShotReason == CHG_R_T_HOLD);
    ChgTempUpdate(&st, 1, 2731 + 410, 127); ChgWatchdogTick(&st, &OPS, 127); CHECK(nSend == 0);
    ChgTempUpdate(&st, 1, 2731 + 410, 157); ChgWatchdogTick(&st, &OPS, 186); CHECK(nSend == 0);   /* 59 s, T 29 s old */
    ChgTempUpdate(&st, 1, 2731 + 410, 186); ChgWatchdogTick(&st, &OPS, 186); CHECK(nSend == 0);   /* samples 59 s apart */
    ChgWatchdogTick(&st, &OPS, 187); CHECK(nSend == 0);                                         /* tick 60 s, samples 59 s */
    ChgTempUpdate(&st, 1, 2731 + 410, 187); ChgWatchdogTick(&st, &OPS, 187); CHECK(nRaiseFd0 == 1 && (R[0x1366] & 1));
    PrepOneShot(&st); ChgTempUpdate(&st, 1, 2731 + 95, 126); ChgWatchdogTick(&st, &OPS, 126);
    CHECK(nSend == 0 && st.OneShotReason == CHG_R_T_HOLD);
    PrepOneShot(&st); ChgTempUpdate(&st, 1, 2731 + 119, 126); ChgWatchdogTick(&st, &OPS, 126);
    CHECK(nSend == 0 && st.OneShotReason == CHG_R_T_HOLD);                                      /* 11.9 C: < 12 */
    PrepOneShot(&st); st.TempValid = 0; ChgWatchdogTick(&st, &OPS, 126);
    CHECK(nSend == 0 && !st.OneShotDone && st.OneShotReason == CHG_R_T_NONE);
    ChgTempUpdate(&st, 1, 3041, 130); ChgWatchdogTick(&st, &OPS, 130); CHECK(nRaiseFd0 == 1);

    /* G2: HC already on (stock, valid) when the session would raise: no own request on top */
    PrepOneShot(&st); R[0x1370] = 0x28; R[0x1366] = 0x07; R[0x1107] = 0x28; ChgWatchdogTick(&st, &OPS, 126);
    CHECK(nSend == 0 && !st.OneShotDone);

        /* H: before arming plug changes do nothing (no reads, no requests) */
    State3(); ChgInit(&st, 1, 10); ChgTempUpdate(&st, 1, 3041, 10);
    for (t = 11; t < 60; t++) { R[0x1310] = (t & 4) ? 0x10 : 0; ChgWatchdogTick(&st, &OPS, t); }
    CHECK(nSend == 0 && nRead == 0 && !st.Plugged);

    /* I: no qcbattmngr FA0 before arming -> waits; a later qcbattmngr FA0 (rewritten) + FD0 never raise by
       themselves, the own path raises at the next tick */
    State3(); InitArmed(&st, 1, 120); st.QcpmicStarted = 1; ChgTempUpdate(&st, 1, 3041, 60); ChgTempUpdate(&st, 1, 3041, 120);
    ChgWatchdogTick(&st, &OPS, 121); ChgWatchdogTick(&st, &OPS, 126);
    CHECK(nSend == 0 && !st.OneShotDone && st.OneShotReason == CHG_R_NO_FA0);
    { unsigned char a[20];
      Fa0Buf(a, 2100, 4349, 900, 0); ChgOnFa0(&st, a, 20); CHECK(G32(a, 12) == CHG_ICL_PREIMAGE); QcpmicextApply(CHG_IOCTL_FA0, a); ChgOnFa0Done(&st, 1, 0);
      Fd0Buf(d, 1, 1, 0); ChgOnFd0(&st, &OPS, d, 16); CHECK(G32(d, 12) == 0); QcpmicextApply(CHG_IOCTL_FD0, d); ChgOnFd0Done(&st, 1, 0); }
    CHECK((R[0x1366] & 1) == 0 && nSend == 0);
    ChgTempUpdate(&st, 1, 3041, 127); ChgWatchdogTick(&st, &OPS, 127);
    CHECK(nRaiseFa0 == 1 && nRaiseFd0 == 1 && (R[0x1366] & 1) == 1);

    /* J: FV from qcbattmngr not 0x48 -> nothing sent, attempt spent */
    PrepOneShot(&st); st.Fa0Fv = 4350; ChgWatchdogTick(&st, &OPS, 126);
    CHECK(nSend == 0 && st.OneShotDone && st.OneShotReason == CHG_R_FV);
    /* K: Enabled=0 -> nothing; tripped in this session -> nothing until a replug */
    PrepOneShot(&st); st.Enabled = 0; ChgWatchdogTick(&st, &OPS, 126); CHECK(nSend == 0 && !st.OneShotDone);
    PrepOneShot(&st); st.Tripped = 1; ChgWatchdogTick(&st, &OPS, 126); CHECK(nSend == 0 && !st.OneShotDone);
    Plug(&st, 0, 127); Plug(&st, 1, 128); CHECK(!st.Tripped);
    ChgTempUpdate(&st, 1, 3041, 133); ChgWatchdogTick(&st, &OPS, 133); CHECK(nRaiseFd0 == 1);
    /* K2: FE4 suspend is never cleared by a replug */
    PrepOneShot(&st); st.Suspended = 1; st.Tripped = 1; Plug(&st, 0, 126); Plug(&st, 1, 127);
    ChgTempUpdate(&st, 1, 3041, 140); ChgWatchdogTick(&st, &OPS, 140); CHECK(nSend == 0 && st.Tripped);

    /* M: readback 0x1370 > 0x28 (own FA0 did not take) / own FA0 rejected -> no FD0 */
    PrepOneShot(&st); fa0Ignored = 1; ChgWatchdogTick(&st, &OPS, 126);
    CHECK(nRaiseFa0 == 1 && nRaiseFd0 == 0 && st.OneShotReason == CHG_R_ICL && (R[0x1366] & 1) == 0);
    PrepOneShot(&st); R[0x1370] = 0x28; sendFail = 1; ChgWatchdogTick(&st, &OPS, 126);
    CHECK(nRaiseFa0 == 1 && nRaiseFd0 == 0 && st.OneShotReason == CHG_R_SEND);

    /* N: each gate alone at the raise: own FA0 goes out (cap only), FD0 HC does not */
    for (i = 0; i < sizeof(kGates) / sizeof(kGates[0]); i++) {
        if (kGates[i].addr == 0x1070) continue;       /* the own FA0 rewrites 0x1070 itself; FV: case J */
        PrepOneShot(&st);
        R[kGates[i].addr] = kGates[i].bad;
        if (kGates[i].addr == 0x1098) R[0x1099] = 0x00;
        if (kGates[i].addr == 0x109A) R[0x109B] = 0xFF;
        ChgWatchdogTick(&st, &OPS, 126);
        if (nRaiseFd0 != 0) printf("  session gate %s did not block\n", kGates[i].name);
        CHECK(nRaiseFd0 == 0 && (R[0x1366] & 1) == 0);
        if (kGates[i].addr == 0x1310) CHECK(nRaiseFa0 == 0 && !st.Plugged);     /* no session without the cable */
        else CHECK(nRaiseFa0 == 1 && st.OneShotDone && st.OneShotReason != CHG_R_NONE);
        ChgWatchdogTick(&st, &OPS, 127);
        CHECK(nRaiseFa0 <= 1 && nRaiseFd0 == 0);
    }
}

/* 1.0.0.6: 3 A mode (IclMa = 3000 -> 0x1370 0x38 = 2800 mA, FccMa <= 2500 -> 0x1061 <= 0x30) */
static void Ready3(CHG_STATE *st, unsigned icl, unsigned fcc)
{
    Ready(st, 100);
    CHECK(ChgSetConfig(st, &OPS, icl, fcc) == 0);
    SetCharge(st, 900);
    CHECK(st->OurHc && nRaiseFa0 == 1 && nRaiseFd0 == 1 && R[0x1370] == 0x28 && !st->Mode3);
}
static void T3(CHG_STATE *st, int deciC, unsigned t) { ChgTempUpdate(st, 1, (unsigned)(2731 + deciC), t); ChgWatchdogTick(st, &OPS, t); }

static void TestMode3(void)
{
    CHG_STATE st; unsigned char a[20], d[16];
    /* encoding facts: only multiples of 8 are reachable; FCC preimages */
    { unsigned p, hit3c = 0, hit32 = 0;
      for (p = 0; p < 100000; p++) { if (Enc(p) == 0x3C) hit3c++; if (Enc(p) == 0x32) hit32++; }
      CHECK(hit3c == 0 && hit32 == 0 && Enc(CHG_ICL3_PREIMAGE) == 0x38); }
    CHECK(ChgFccPreimage(2500) == 30 && Enc(30) == 0x30 && ChgFccPreimage(2400) == 30);
    CHECK(Enc(ChgFccPreimage(2399)) == 0x28 && Enc(ChgFccPreimage(400)) == 0x08);
    { CHG_STATE c; chg_u32 i, f; memset(&c, 0, sizeof(c));
      ChgSetConfig(&c, &OPS, 3000, 2500); ChgCfgEffective(&c, &i, &f); CHECK(i == 2800 && f == 2400);
      ChgSetConfig(&c, &OPS, 2000, 0); ChgCfgEffective(&c, &i, &f); CHECK(i == 2000 && f == 0);
      ChgSetConfig(&c, &OPS, 3000, 1999); ChgCfgEffective(&c, &i, &f); CHECK(i == 2800 && f == 1600);
      ChgSetConfig(&c, &OPS, 2500, 2600); ChgCfgEffective(&c, &i, &f); CHECK(i == 2000 && f == 0); }
    CHECK(ChgFccPreimage(399) == 0 && ChgFccPreimage(2501) == 0 && ChgFccPreimage(0) == 0 && ChgFccPreimage(3000) == 0);

    /* A: 3 A after the 2 A raise, next tick; FCC 2400, FV untouched; no further requests while stable */
    Ready3(&st, 3000, 2500);
    T3(&st, 310, 101);
    CHECK(st.Mode3 && st.ModeUps == 1 && nRaiseFa0 == 2 && nFd0 == 0);
    CHECK(lastRaiseFa0[0] == 1 && lastRaiseFa0[1] == 30 && lastRaiseFa0[2] == 4349 && lastRaiseFa0[3] == CHG_ICL3_PREIMAGE && lastRaiseFa0[4] == 0);
    CHECK(R[0x1370] == 0x38 && R[0x1061] == 0x30 && R[0x1070] == 0x48 && (R[0x1366] & 7) == 7 && R[0x1107] == 0x38 && badSend == 0 && badRead == 0);
    { unsigned t; for (t = 102; t < 140; t++) T3(&st, 310, t); }
    CHECK(nSend == 3 && st.Mode3 && !st.Tripped);
    /* qcbattmngr FD0 in 3 A: kept (3 A limits) */
    Fd0Buf(d, 1, 1, 0); ChgOnFd0(&st, &OPS, d, 16); CHECK(G32(d, 12) == 1);

    /* B: default 2000, invalid IclMa / FccMa */
    Ready3(&st, 2000, 0); T3(&st, 310, 101); T3(&st, 310, 150); CHECK(nRaiseFa0 == 1 && !st.Mode3);
    Ready(&st, 100); CHECK(ChgSetConfig(&st, &OPS, 2500, 0) == 1 && st.CfgRejects == 1 && !st.Cfg3A);
    CHECK(ChgSetConfig(&st, &OPS, 2500, 0) == 1 && st.CfgRejects == 1);          /* logged once per change */
    CHECK(ChgSetConfig(&st, &OPS, 3001, 0) == 1 && !st.Cfg3A && st.CfgRejects == 2);
    SetCharge(&st, 900); T3(&st, 310, 101); CHECK(nRaiseFa0 == 1 && !st.Mode3);
    CHECK(ChgSetConfig(&st, &OPS, 3000, 2600) == 1 && st.Cfg3A && st.CfgFccPre == 0);
    T3(&st, 310, 102); CHECK(st.Mode3 && lastRaiseFa0[1] == 2100 && R[0x1061] == 0x20);   /* FCC out of range: p[1] unchanged */
    Ready3(&st, 3000, 0); T3(&st, 310, 101); CHECK(st.Mode3 && lastRaiseFa0[1] == 2100 && R[0x1061] == 0x20);

    /* C: levels: <= 40 C 3 A, 40..43 C 2 A, 43..45 C stock (back after cooling), > 45 C emergency */
    Ready3(&st, 3000, 2500); T3(&st, 310, 101); CHECK(st.Mode3 && st.Level == 3 && st.LastLevelFrom == 2 && st.LevelChanges == 2);
    { unsigned char k[16]; st.TempDeciC = 401; Fd0Buf(k, 1, 1, 0); ChgOnFd0(&st, &OPS, k, 16); CHECK(G32(k, 12) == 0); st.TempDeciC = 310; }
    /* HC dropped by someone else -> level 0 (HC_OFF) */
    { CHG_STATE s2; Ready3(&s2, 2000, 0); R[0x1366] &= ~1; ChgWatchdogTick(&s2, &OPS, 101); CHECK(s2.Level == 0 && s2.LastLevelReason == CHG_R_HC_OFF); }
    Ready3(&st, 3000, 2500); T3(&st, 310, 101);
    T3(&st, 400, 102); CHECK(st.Mode3 && nRaiseFa0 == 2);                                /* 40.0 edge: 3 A */
    T3(&st, 401, 103);                                                                     /* > 40: 2 A at once */
    CHECK(!st.Mode3 && nRaiseFa0 == 3 && lastRaiseFa0[3] == CHG_ICL_PREIMAGE && lastRaiseFa0[1] == 2100);
    CHECK(R[0x1370] == 0x28 && R[0x1061] == 0x20 && (R[0x1366] & 1) == 1 && !st.Tripped && nFd0 == 0);
    CHECK(st.Level == 2 && st.LastLevelFrom == 3 && st.LastLevelReason == CHG_R_T_WARM && st.LastLevelT == 401);
    T3(&st, 381, 104); CHECK(!st.Mode3);                                                  /* 38.1: not <= 38 */
    T3(&st, 380, 105); T3(&st, 380, 164); CHECK(!st.Mode3);                               /* held 59 s */
    T3(&st, 380, 165); CHECK(st.Mode3 && st.ModeUps == 2 && nRaiseFa0 == 4);            /* held 60 s */
    /* saw-tooth around 40 C: down at once, never up again without a 60 s hold */
    { unsigned k, n0;
      T3(&st, 401, 166); n0 = (unsigned)nRaiseFa0; CHECK(!st.Mode3 && n0 == 5);
      for (k = 0; k < 30; k++) { T3(&st, 379, 167 + 2 * k); T3(&st, 402, 168 + 2 * k); }
      CHECK(!st.Mode3 && (unsigned)nRaiseFa0 == n0 && st.ModeUps == 2 && (R[0x1366] & 1) && !st.Tripped); }
    T3(&st, 430, 230); CHECK((R[0x1366] & 1) && nFd0 == 0);                               /* 43.0: 2 A */
    T3(&st, 431, 231);                                                                     /* > 43: stock, not a trip */
    CHECK((R[0x1366] & 1) == 0 && nFd0 == 1 && !st.Tripped && st.ThermalStocks == 1 && st.Level == 0 && !st.OneShotDone);
    T3(&st, 411, 240); CHECK(nRaiseFd0 == 1 && st.OneShotReason == CHG_R_T_HOLD);       /* 41.1: not <= 41 */
    T3(&st, 410, 241); T3(&st, 410, 270); T3(&st, 410, 300); CHECK(nRaiseFd0 == 1);    /* 59 s */
    T3(&st, 410, 301);                                                                     /* back to 2 A in the same session */
    CHECK(nRaiseFd0 == 2 && (R[0x1366] & 1) && st.RaiseAttempts == 2 && st.Level == 2 && !st.Mode3);
    T3(&st, 370, 302); T3(&st, 370, 330); T3(&st, 370, 362); CHECK(st.Mode3 && st.ModeUps == 3);
    T3(&st, 451, 363); CHECK(st.Tripped && st.TripReason == CHG_R_T_EMERG && (R[0x1366] & 1) == 0);
    T3(&st, 310, 400); T3(&st, 310, 430); T3(&st, 310, 470); CHECK(nRaiseFd0 == 2);    /* emergency: until replug */
    /* 3 A straight into 43..45 C -> stock */
    Ready3(&st, 3000, 2500); T3(&st, 310, 101); CHECK(st.Mode3);
    T3(&st, 435, 102); CHECK((R[0x1366] & 1) == 0 && !st.Tripped && st.LastLevelFrom == 3 && st.Level == 0);
    /* cold: < 10 stock, back at >= 12 C held 60 s */
    Ready3(&st, 2000, 0); T3(&st, 99, 101); CHECK((R[0x1366] & 1) == 0 && st.LastLevelReason == CHG_R_T_COLD && !st.Tripped);
    T3(&st, 119, 110); T3(&st, 120, 131); T3(&st, 120, 160); T3(&st, 120, 190); CHECK(nRaiseFd0 == 1);
    T3(&st, 120, 191); CHECK(nRaiseFd0 == 2 && (R[0x1366] & 1));
    /* lost T: stock after 60 s, back after a fresh 60 s hold */
    Ready3(&st, 2000, 0); ChgWatchdogTick(&st, &OPS, 160); CHECK(R[0x1366] & 1);
    ChgWatchdogTick(&st, &OPS, 161); CHECK((R[0x1366] & 1) == 0 && st.LastLevelReason == CHG_R_T_NONE && !st.Tripped);
    T3(&st, 310, 170); T3(&st, 310, 200); T3(&st, 310, 229); CHECK(nRaiseFd0 == 1);
    T3(&st, 310, 230); CHECK(nRaiseFd0 == 2 && (R[0x1366] & 1));
    /* IclMa 2000: 2 A up to 43 C, then stock */
    Ready3(&st, 2000, 0); T3(&st, 425, 101); CHECK((R[0x1366] & 1) && nRaiseFa0 == 1);
    T3(&st, 431, 102); CHECK((R[0x1366] & 1) == 0 && !st.Tripped);
    /* saw-tooth around 43 C: each stock costs a re-raise attempt; <= 10 per boot, then passive */
    { unsigned k, tt = 102;
      Ready3(&st, 2000, 0);
      for (k = 0; k < 14; k++) { T3(&st, 431, tt); T3(&st, 400, tt + 1); T3(&st, 400, tt + 31); T3(&st, 400, tt + 61); tt += 62; }
      CHECK(st.RaiseAttempts == CHG_RAISE_MAX_PER_BOOT && nRaiseFd0 == (int)CHG_RAISE_MAX_PER_BOOT && st.OneShotReason == CHG_R_LIMIT);
      CHECK(!st.Tripped && st.Trips == 0 && badSend == 0); }
    /* D: live switch 3000 -> 2000 -> down at once; ups per session <= 3 */
    Ready3(&st, 3000, 2500); T3(&st, 310, 101); CHECK(st.Mode3);
    ChgSetConfig(&st, &OPS, 2000, 2500); T3(&st, 310, 102); CHECK(!st.Mode3 && R[0x1370] == 0x28 && R[0x1061] == 0x20 && (R[0x1366] & 1));
    ChgSetConfig(&st, &OPS, 3000, 2500); T3(&st, 310, 103); CHECK(st.Mode3 && st.ModeUps == 2);
    ChgSetConfig(&st, &OPS, 2000, 2500); T3(&st, 310, 104);
    ChgSetConfig(&st, &OPS, 3000, 2500); T3(&st, 310, 105); CHECK(st.Mode3 && st.ModeUps == 3);
    ChgSetConfig(&st, &OPS, 2000, 2500); T3(&st, 310, 106); CHECK(!st.Mode3);
    ChgSetConfig(&st, &OPS, 3000, 2500); T3(&st, 310, 107); T3(&st, 310, 150);
    CHECK(!st.Mode3 && st.ModeUps == 3 && st.ModeSends == 6 && nRaiseFa0 == 7 && (R[0x1366] & 1));
    /* replug: new session, budget again (2 A raise first, then 3 A) */
    Plug(&st, 0, 151); CHECK(!st.Plugged && (R[0x1366] & 1) == 0);
    Plug(&st, 1, 152); T3(&st, 310, 160); CHECK(nRaiseFd0 == 2 && !st.Mode3 && st.ModeUps == 0 && st.ModeSends == 0);
    T3(&st, 310, 161); CHECK(st.Mode3 && st.ModeUps == 1);

    /* E: 3 A only with every gate: source-mode bit (0x150B b6) blocks the up, not the 2 A hold */
    Ready3(&st, 3000, 2500); R[0x150B] = 0x79; T3(&st, 310, 101); CHECK(!st.Mode3 && (R[0x1366] & 1) && nRaiseFa0 == 1);
    Ready3(&st, 3000, 2500); R[0x1506] = 0x04; T3(&st, 310, 101); CHECK(!st.Mode3 && (R[0x1366] & 1) == 0 && st.TripReason == CHG_R_RP);

    /* F: readback: FA0 ignored -> stays 2 A; 0x1061 unreadable -> stock; down send fails -> stock */
    Ready3(&st, 3000, 2500); fa0Ignored = 1; T3(&st, 310, 101); CHECK(!st.Mode3 && !st.Tripped && st.ModeUps == 1 && (R[0x1366] & 1));
    Ready3(&st, 3000, 2500); readFailAddr = 0x1061; T3(&st, 310, 101); CHECK((R[0x1366] & 1) == 0 && st.Tripped);
    Ready3(&st, 3000, 2500); T3(&st, 310, 101); sendFail = 1; T3(&st, 405, 102);
    CHECK(st.Tripped && st.TripReason == CHG_R_SEND && nFd0 >= 1);
    Ready3(&st, 3000, 2500); fa0FccForce = 1; T3(&st, 310, 101); CHECK(st.Tripped && (R[0x1366] & 1) == 0 && !st.Mode3);
    Ready3(&st, 3000, 2500); sendFail = 1; T3(&st, 310, 101); CHECK(!st.Mode3 && !st.Tripped && (R[0x1366] & 1));   /* up fails, readback 0x28 */

    /* ups per session: 3 even when none of them took (no downs in between) */
    Ready3(&st, 3000, 2500); fa0Ignored = 1; T3(&st, 310, 101); T3(&st, 310, 102); T3(&st, 310, 103); T3(&st, 310, 104); T3(&st, 310, 105);
    CHECK(st.ModeUps == 3 && nRaiseFa0 == 4 && !st.Mode3 && !st.Tripped);
    /* down request reported failed but registers already at 2 A: still lowered (state unknown) */
    Ready3(&st, 3000, 2500); T3(&st, 310, 101); CHECK(st.Mode3);
    sendFail = 1; R[0x1370] = 0x28; T3(&st, 405, 102); CHECK(st.Tripped && st.TripReason == CHG_R_SEND && nFd0 >= 1);

    /* G: watchdog limits per mode */
    Ready3(&st, 3000, 2500); T3(&st, 310, 101); R[0x1107] = 0x3C; T3(&st, 310, 102); CHECK(st.Tripped && st.TripReason == CHG_R_ICL_STATUS);
    Ready3(&st, 3000, 2500); T3(&st, 310, 101); R[0x1108] = 0x40; T3(&st, 310, 102); CHECK(st.Tripped && st.TripReason == CHG_R_ICL_STATUS);
    Ready3(&st, 3000, 2500); T3(&st, 310, 101); R[0x1370] = 0x40; T3(&st, 310, 102); CHECK(st.Tripped && st.TripReason == CHG_R_ICL);
    Ready3(&st, 3000, 2500); T3(&st, 310, 101); R[0x1061] = 0x38; T3(&st, 310, 102); CHECK(st.Tripped && st.TripReason == CHG_R_FCC);
    Ready3(&st, 2000, 0); R[0x1108] = 0x30; T3(&st, 310, 101); CHECK(st.Tripped && st.TripReason == CHG_R_ICL_STATUS);
    Ready3(&st, 2000, 0); R[0x1370] = 0x38; R[0x1107] = 0x28; T3(&st, 310, 101); CHECK(st.Tripped && st.TripReason == CHG_R_ICL);
    Ready3(&st, 2000, 0); R[0x1061] = 0x33; T3(&st, 310, 101); CHECK(st.Tripped && st.TripReason == CHG_R_FCC);

    /* H: qcbattmngr FA0 in 3 A -> rewritten to 2 A (p[1] its own), then the session may go up again */
    Ready3(&st, 3000, 2500); T3(&st, 310, 101); CHECK(st.Mode3);
    Fa0Buf(a, 2100, 4349, 1500, 0); ChgOnFa0(&st, a, 20); CHECK(G32(a, 12) == CHG_ICL_PREIMAGE && G32(a, 4) == 2100);
    /* Z3: window before the FA0 completes: still 3 A limits, 0x1370 = 0x38 is no violation */
    CHECK(st.Mode3 && st.Level == 3); T3(&st, 310, 102); CHECK(!st.Tripped && (R[0x1366] & 1) && nFd0 == 0);
    QcpmicextApply(CHG_IOCTL_FA0, a); ChgOnFa0Done(&st, 1, 0); CHECK(R[0x1370] == 0x28);
    CHECK(!st.Mode3 && !st.Icl3Dirty && st.Level == 2 && st.LastLevelReason == CHG_R_QCB_FA0);
    T3(&st, 310, 103); CHECK(st.Mode3 && st.ModeUps == 2 && !st.Tripped);
    /* failed qcbattmngr FA0 in 3 A: registers unchanged -> stays 3 A */
    Fa0Buf(a, 2100, 4349, 1500, 0); ChgOnFa0(&st, a, 20); ChgOnFa0Done(&st, 1, CHG_QCPMICEXT_ERR);
    CHECK(st.Mode3 && st.Level == 3); T3(&st, 310, 104); CHECK(!st.Tripped && st.Mode3);

    /* Z2: every exit from 3 A restores 0x1370 = 0x28 (own FA0 p[3] = 9 + readback) */
    Ready3(&st, 3000, 2500); T3(&st, 310, 101); CHECK(st.Mode3 && R[0x1370] == 0x38);
    ChgSetEnabled(&st, &OPS, 0); CHECK((R[0x1366] & 1) == 0 && R[0x1370] == 0x28 && R[0x1061] == 0x20 && !st.Mode3 && st.Restores == 1);
    CHECK(lastRaiseFa0[3] == CHG_ICL_PREIMAGE && lastRaiseFa0[1] == 2100 && badSend == 0);
    ChgWatchdogTick(&st, &OPS, 102); CHECK(st.Restores == 1);                               /* once */
    Ready3(&st, 3000, 2500); T3(&st, 310, 101); T3(&st, 435, 102);                          /* thermal stock from 3 A */
    CHECK((R[0x1366] & 1) == 0 && R[0x1370] == 0x28 && st.Restores == 1);
    Ready3(&st, 3000, 2500); T3(&st, 310, 101); T3(&st, 451, 102);                          /* emergency from 3 A */
    CHECK(st.Tripped && R[0x1370] == 0x28);
    Ready3(&st, 3000, 2500); T3(&st, 310, 101); R[0x1309] = 2; T3(&st, 310, 102);           /* trip from 3 A */
    CHECK(st.Tripped && R[0x1370] == 0x28);
    Ready3(&st, 3000, 2500); T3(&st, 310, 101); R[0x1366] &= ~1; T3(&st, 310, 102);         /* HC dropped by someone else */
    CHECK(R[0x1370] == 0x28 && st.Restores == 1 && !st.Mode3);
    Ready3(&st, 3000, 2500); T3(&st, 310, 101); Plug(&st, 0, 102);                         /* unplug */
    CHECK(R[0x1370] == 0x28 && st.Restores == 1);
    { CHG_EXIT_RESULT x; Ready3(&st, 3000, 2500); T3(&st, 310, 101); ChgOnExit(&st, &OPS, &x);   /* exit */
      CHECK(x.Lower == CHG_LOWER_OK && R[0x1370] == 0x28 && st.Restores == 1); }
    Ready3(&st, 3000, 2500); fa0FccForce = 1; T3(&st, 310, 101);                            /* up readback: FCC bad */
    CHECK(st.Tripped && R[0x1370] == 0x28 && st.Restores == 1);
    Ready3(&st, 3000, 2500); T3(&st, 310, 101); fa0Ignored = 1; ChgSetEnabled(&st, &OPS, 0);  /* restore did not take */
    CHECK(st.RestoreFails == 1 && R[0x1370] == 0x38); ChgWatchdogTick(&st, &OPS, 102); CHECK(st.Restores == 1);
    Ready3(&st, 2000, 0); ChgSetEnabled(&st, &OPS, 0); CHECK(st.Restores == 0 && R[0x1370] == 0x28);   /* 2 A: no restore */

    /* Z1: > 45 C with HC already off (after a thermal stock) -> trip until replug, no request */
    Ready3(&st, 2000, 0); T3(&st, 435, 101); CHECK((R[0x1366] & 1) == 0 && !st.Tripped);
    { int n = nSend; T3(&st, 452, 102); CHECK(st.Tripped && st.TripReason == CHG_R_T_EMERG && nSend == n); }
    T3(&st, 310, 110); T3(&st, 310, 140); T3(&st, 310, 170); T3(&st, 310, 200); CHECK(nRaiseFd0 == 1 && st.Tripped);
    Plug(&st, 0, 201); Plug(&st, 1, 202); T3(&st, 310, 210); CHECK(nRaiseFd0 == 2 && !st.Tripped);
    State3(); InitArmed(&st, 1, 100); R[0x1310] = 0; ChgTempUpdate(&st, 1, 2731 + 460, 100); ChgWatchdogTick(&st, &OPS, 100);
    CHECK(!st.Tripped);                                                                        /* no cable: nothing */

    /* I: own FA0 policy */
    Fa0Buf(a, 30, 4349, 19, 0); CHECK(ChgOwnRaiseAllowed(CHG_IOCTL_FA0, a, 20));
    Fa0Buf(a, 2500, 4349, 19, 0); CHECK(!ChgOwnRaiseAllowed(CHG_IOCTL_FA0, a, 20));       /* 2500 -> 0xA0 */
    Fa0Buf(a, 31, 4349, 20, 0); CHECK(!ChgOwnRaiseAllowed(CHG_IOCTL_FA0, a, 20));
    Fa0Buf(a, 30, 4350, 19, 0); CHECK(!ChgOwnRaiseAllowed(CHG_IOCTL_FA0, a, 20));
    { unsigned p; int bad = 0;
      for (p = 0; p < 4096; p++) { Fa0Buf(a, p, 4349, 19, 0); if (ChgOwnRaiseAllowed(CHG_IOCTL_FA0, a, 20) != (Enc(p) <= 0x32)) bad++; }
      CHECK(bad == 0); }
    /* qcbattmngr FCC encoding above 0x32 (never seen): 3 A refused, 2 A raise refused too */
    Ready(&st, 100); ChgSetConfig(&st, &OPS, 3000, 0);
    Fa0Buf(a, 2500, 4349, 900, 0); ChgOnFa0(&st, a, 20); QcpmicextApply(CHG_IOCTL_FA0, a); ChgOnFa0Done(&st, 1, 0);
    ChgWatchdogTick(&st, &OPS, 100); CHECK(nRaiseFd0 == 0 && (R[0x1366] & 1) == 0);
}

/* R1 + 1.0.0.4: a re-added device in the same boot continues the per-boot attempt count */
static void TestRepeatBoot(void)
{
    CHG_STATE st; unsigned i, t;
    PrepOneShot(&st);
    st.Armed = 0; ChgSetArmed(&st, 1, 1, 8, 120);
    CHECK(st.Armed && st.RaiseAttempts == 8 && st.OneShotReason == CHG_R_REPEAT_BOOT);
    for (i = 0, t = 126; i < 4; i++, t += 40) { ChgTempUpdate(&st, 1, 3041, t); ChgWatchdogTick(&st, &OPS, t); Plug(&st, 0, t + 1); Plug(&st, 1, t + 2); }
    CHECK(nRaiseFd0 == 2 && st.RaiseAttempts == CHG_RAISE_MAX_PER_BOOT && st.OneShotReason == CHG_R_LIMIT);
    /* first instance of a boot starts from 0 whatever was passed */
    ChgInit(&st, 1, 0); ChgSetArmed(&st, 1, 0, 9, 120); CHECK(st.RaiseAttempts == 0);
}

static void TestRaisePolicy(void)
{
    unsigned char b[20];
    CHG_STATE st;
    Fa0Buf(b, 2100, 4349, 9, 0); CHECK(ChgOwnRaiseAllowed(CHG_IOCTL_FA0, b, 20) && !ChgOwnIoctlAllowed(CHG_IOCTL_FA0, b, 20));
    Fa0Buf(b, 2100, 4349, 10, 0); CHECK(!ChgOwnRaiseAllowed(CHG_IOCTL_FA0, b, 20));
    Fa0Buf(b, 2100, 4349, 900, 0); CHECK(!ChgOwnRaiseAllowed(CHG_IOCTL_FA0, b, 20));
    Fa0Buf(b, 2100, 4350, 9, 0); CHECK(!ChgOwnRaiseAllowed(CHG_IOCTL_FA0, b, 20));
    Fa0Buf(b, 2100, 4349, 9, 0); CHECK(!ChgOwnRaiseAllowed(CHG_IOCTL_FA0, b, 19) && !ChgOwnRaiseAllowed(CHG_IOCTL_FA0, b, 24));
    Fd0Buf(b, 1, 1, 1); CHECK(ChgOwnRaiseAllowed(CHG_IOCTL_FD0, b, 16) && !ChgOwnIoctlAllowed(CHG_IOCTL_FD0, b, 16));
    Fd0Buf(b, 0, 1, 1); CHECK(!ChgOwnRaiseAllowed(CHG_IOCTL_FD0, b, 16));
    Fd0Buf(b, 1, 1, 0); CHECK(!ChgOwnRaiseAllowed(CHG_IOCTL_FD0, b, 16));
    memset(b, 0, 20); P32(b, 0, 1); b[4] = 0; b[5] = 0; CHECK(!ChgOwnRaiseAllowed(CHG_IOCTL_FE4, b, 8));
    CHECK(!ChgOwnRaiseAllowed((0x802Bu << 16) | 0x0FA0u, b, 12) && !ChgOwnRaiseAllowed(CHG_IOCTL_PMIC_READ, b, 8));
    /* per-session budget: at most 2 own raise requests in one session even if the attempt were re-entered */
    PrepOneShot(&st); ChgWatchdogTick(&st, &OPS, 126);
    st.OneShotDone = 0; st.Tripped = 0; st.HaveAttempted = 0; R[0x1366] = 0x06;
    ChgTempUpdate(&st, 1, 3041, 170); ChgWatchdogTick(&st, &OPS, 170);
    CHECK(nRaiseFa0 + nRaiseFd0 == 2);
    /* switch: Enabled (INF) and UserOff (owner) */
    CHECK(ChgEffectiveEnabled(1, 0) && !ChgEffectiveEnabled(1, 1) && !ChgEffectiveEnabled(0, 0) && !ChgEffectiveEnabled(0, 1));
    CHECK(ChgEffectiveEnabled(1, 2) && !ChgEffectiveEnabled(2, 0));
}

static void TestExit(void)
{
    CHG_STATE st; CHG_EXIT_RESULT r;
    /* HC on -> FD0 {1,1,1,0}, readback 06 */
    Ready(&st, 100); SetCharge(&st, 900);
    ChgOnExit(&st, &OPS, &r);
    CHECK(nFd0 == 1 && r.Fd0Status == 0 && r.Reg1366 == 0x06 && r.Lower == CHG_LOWER_OK);
    /* Enabled=1, HC off: FD0 is still sent (stock value) */
    Ready(&st, 100);
    ChgOnExit(&st, &OPS, &r);
    CHECK(nFd0 == 1 && r.Reg1366 == 0x06);
    /* Enabled=0 and HC off: no own write */
    State3(); InitArmed(&st, 0, 100);
    ChgOnExit(&st, &OPS, &r);
    CHECK(nSend == 0 && r.Reg1366 == 0x06 && r.Lower == -1 && r.Fd0Status == 1);
    /* Enabled=0 but stock HC on: lowered */
    State3(); InitArmed(&st, 0, 100); R[0x1366] = 0x07;
    ChgOnExit(&st, &OPS, &r);
    CHECK(nFd0 == 1 && r.Reg1366 == 0x06);
    /* P2: FD0 ok, readback impossible (S5, QCOMPMIC stopped) -> 0xFFFF, NO FE4 */
    Ready(&st, 100); SetCharge(&st, 900); readFailAll = 1;
    ChgOnExit(&st, &OPS, &r);
    CHECK(nFd0 == 1 && nFe4 == 0 && r.Fd0Status == 0 && r.Reg1366 == CHG_EXIT_NO_READ && r.Lower == CHG_LOWER_NOREAD);
    CHECK(!st.Suspended && (R[0x1366] & 1) == 0);
    /* P2: FD0 ok but readback shows b0 = 1 twice -> FE4 */
    Ready(&st, 100); SetCharge(&st, 900); fd0Ignored = 1;
    ChgOnExit(&st, &OPS, &r);
    CHECK(nFd0 == 2 && nFe4 == 1 && r.Lower == CHG_LOWER_SUSPENDED && R[0x1340] == 1);
    /* P2: FD0 failing (0x6D) twice -> FE4 */
    Ready(&st, 100); SetCharge(&st, 900); sendFail = 1;
    ChgOnExit(&st, &OPS, &r);
    CHECK(nFd0 == 2 && nFe4 == 1 && r.Lower == CHG_LOWER_SUSPENDED && r.Fd0Status != 0);
    /* exit does not count as a trip */
    Ready(&st, 100); SetCharge(&st, 900); ChgOnExit(&st, &OPS, &r); CHECK(st.Trips == 0 && st.Tripped);
    /* exit is never rate limited */
    Ready(&st, 100); SetCharge(&st, 900); R[0x1310] = 0; ChgWatchdogTick(&st, &OPS, 101);
    R[0x1366] = 0x07; ChgOnExit(&st, &OPS, &r); CHECK(nFd0 == 2 && r.Reg1366 == 0x06);
}

static void TestDisable(void)
{
    CHG_STATE st; unsigned char a[20];
    Ready(&st, 100); SetCharge(&st, 900);
    ChgSetEnabled(&st, &OPS, 0);
    CHECK(nFd0 == 1 && (R[0x1366] & 1) == 0 && !st.Enabled);
    /* then pass-through */
    Fa0Buf(a, 2100, 4349, 900, 0); ChgOnFa0(&st, a, 20); CHECK(G32(a, 12) == 900);
    /* Enabled=0 -> 1 without HC: no send */
    State3(); InitArmed(&st, 0, 100); ChgSetEnabled(&st, &OPS, 1); CHECK(st.Enabled && nSend == 0);
}

/* random sequences: own requests only ever lower, reads stay in the whitelist, FD0 raise only behind gates */
static unsigned rs = 12345;
static unsigned Rnd(void) { rs = rs * 1103515245u + 12345u; return rs >> 8; }

static int RefGates(const CHG_STATE *st)
{
    unsigned hot = R[0x1098] << 8 | R[0x1099], cold = R[0x109A] << 8 | R[0x109B];
    return st->Enabled && !st->Tripped && !st->Suspended && st->Fa0Capped && st->FvOk &&
        st->TempValid && st->Now - st->TempTime <= 30 && st->TempDeciC >= 100 && st->TempDeciC <= (st->Mode3 ? 400 : 430) &&
        R[0x1370] && R[0x1370] <= (st->Mode3 ? 0x38 : 0x28) && R[0x1070] == 0x48 && R[0x1061] <= 0x32 && (R[0x1310] & 0x10) && (R[0x150B] & 1) && !(R[0x150B] & 0x40) &&
        (R[0x1506] & 0x7F) == 2 && (R[0x1308] & 0x7F) == 8 && !(R[0x1307] & 2) && R[0x1309] == 1 && !(R[0x1362] & 4) &&
        (R[0x1090] & 0x10) && !(R[0x1210] & 0x10) && hot && hot != 0xFFFF && cold && cold != 0xFFFF;
}

static void TestFuzz(void)
{
    unsigned iter, step;
    static const unsigned short addrs[] = { 0x1070, 0x1090, 0x1107, 0x1210, 0x1307, 0x1308, 0x1309, 0x1310, 0x1362, 0x1366, 0x1370, 0x150B, 0x1506 };
    for (iter = 0; iter < 3000; iter++) {
        CHG_STATE st; unsigned now = 1000;
        Ready(&st, now);
        for (step = 0; step < 40; step++) {
            unsigned op = Rnd() % 9;
            unsigned char a[20], d[16];
            now += Rnd() % 3;
            if (op == 0) { R[addrs[Rnd() % 13]] ^= (unsigned char)(1u << (Rnd() % 8)); }
            else if (op == 1) { unsigned icl = (Rnd() & 1) ? 900 : Rnd() % 3000; Fa0Buf(a, 2100, (Rnd() % 4) ? 4349 : Rnd() % 5000, icl, Rnd() % 9);
                ChgOnFa0(&st, a, 20); if (st.Enabled) CHECK(G32(a, 12) == CHG_ICL_PREIMAGE);
                QcpmicextApply(CHG_IOCTL_FA0, a); ChgOnFa0Done(&st, 1, (Rnd() % 10) ? 0 : CHG_QCPMICEXT_ERR); }
            else if (op == 2) { int ref; unsigned p1 = Rnd() % 2; Fd0Buf(d, p1, 1, Rnd() % 2); st.Now = now; ref = RefGates(&st) && (p1 == 0 || (st.OurHc && st.Plugged && st.OneShotDone));
                { unsigned orig = G32(d, 12); ChgOnFd0(&st, &OPS, d, 16);
                  if (st.Enabled && G32(d, 12)) CHECK(ref);
                  if (st.Enabled && p1 == 0 && orig == 0) CHECK(G32(d, 12) == 0); }
                QcpmicextApply(CHG_IOCTL_FD0, d); ChgOnFd0Done(&st, 1, 0); }
            else if (op == 3) { ChgTempUpdate(&st, Rnd() % 4 != 0, 2731 + (Rnd() % 600), now); }
            else if (op == 4) { ChgNoteUnplug(&st); }
            else if (op == 5) { ChgSetEnabled(&st, &OPS, Rnd() % 5 != 0); }
            else if (op == 6) { readFailAddr = (Rnd() % 4) ? -1 : addrs[Rnd() % 13]; }
            else if (op == 7) { fd0Ignored = Rnd() % 6 == 0; sendFail = Rnd() % 8 == 0; }
            else { int wasHc = R[0x1366] & 1, hadViolation = !RefGates(&st) || st.UnplugEvent;
                st.Now = now;
                ChgWatchdogTick(&st, &OPS, now);
                /* HC seen and a reference violation, sim works -> HC must be gone (or input suspended) */
                if (wasHc && hadViolation && readFailAddr < 0 && !sendFail && !fd0Ignored && st.HaveLowered && st.LastLowerTime == now)
                    CHECK((R[0x1366] & 1) == 0 || st.Suspended); }
            CHECK(badRead == 0 && badSend == 0 && ownRaised == 0);
            CHECK(nRaiseFa0 <= (int)st.RaiseAttempts && nRaiseFd0 <= nRaiseFa0 && st.RaiseAttempts <= CHG_RAISE_MAX_PER_BOOT);
            CHECK(R[0x1340] <= 1);
        }
        {   /* exit always leaves HC off or input suspended (when the sim lets FD0 work) */
            CHG_EXIT_RESULT r; fd0Ignored = 0; sendFail = 0; readFailAddr = -1;
            ChgOnExit(&st, &OPS, &r);
            if (st.Enabled || (R[0x1366] & 1)) CHECK((R[0x1366] & 1) == 0);
            CHECK(badSend == 0 && ownRaised == 0);
        }
    }
}

int main(void)
{
    TestFa0();
    TestRaiseHappyPath();
    TestEachGateBlocksRaise();
    TestTemperatureGates();
    TestPtccFd0();
    TestWatchdogViolations();
    TestWatchdogTemperature();
    TestWatchdogForeignHc();
    TestUnplug();
    TestEmergencySuspend();
    TestOwnIoctlPolicy();
    TestReadWhitelist();
    TestBoot();
    TestStableReset();
    TestStableFromArm();
    TestUnarmed();
    TestPlugSessions();
    TestMode3();
    TestRaisePolicy();
    TestRepeatBoot();
    TestExit();
    TestDisable();
    TestFuzz();
    printf("chgtest: %d checks, %d failed\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
