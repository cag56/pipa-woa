// SPDX-License-Identifier: MIT
/*
 * epssglue.c — host test of the driver part of the "EPSS direct" module (../pipapep_epss.h) together with the REAL PepHwSetIdx /
 * PepHwRestore / PepFailSafe* / PepApplyDomain from ../pipapep.c (epssmut.py extracts them into pep_extract.h) and the real
 * pipapep_tscap.h (via tscapglue.c, which holds the registry and MMIO stubs). 3.0.0.27. Not part of the driver.
 * Run: python3 -I pipapep/test/epssmut.py [build dir]
 */
#define main tsc_main
#include "tscapglue.c"
#undef main
#include <stdlib.h>

typedef void *PVOID;
typedef long long LONGLONG;
typedef union { LONGLONG QuadPart; } PHYSICAL_ADDRESS;
#define _In_reads_(x)
#define STATUS_SUCCESS 0
#define PAGE_READWRITE 4
#define PAGE_NOCACHE 0x200

/* ---- pipapep.c state read by the module ---- */
static LONG64 gDrvStart;
static BOOLEAN gE2Req;
static ULONG gRpMode;                    /* pipapep_rpmh.h: RpmhMode of this boot */
static volatile LONG gTlast, gTsBadRun;
static ULONG gTempSoft = 850, gMapMask;
static const ULONG64 gEpssPhys[3] = { 0x18591000ULL, 0x18592000ULL, 0x18593000ULL };
static int gRwMaps, gRwMapFail, gRaised;
static void KeRaiseIrql(KIRQL n, KIRQL *o) { (void)n; *o = 0; gRaised++; }
static void KeLowerIrql(KIRQL o) { (void)o; gRaised--; }
static PUCHAR PepMap(ULONG64 phys, BOOLEAN wr, BOOLEAN *fb)
{
    ULONG d;
    *fb = FALSE;
    if (!wr) abort();                                    /* the module does not map Ro itself */
    for (d = 0; d < 3; d++) {
        if (phys == gEpssPhys[d]) {
            if (gRwMapFail == (int)d + 1) return NULL;
            gRwMaps++;
            return (PUCHAR)gReg[d];
        }
    }
    abort();                                             /* another address -- test failure */
}
static void PepUnmapRw(void) { ULONG d; for (d = 0; d < 3; d++) gDom[d].Rw = NULL; }

#include "epss_narrow.h"                 /* pipapep_epss.h without the prefix L */

/* ---- scenarios ---- */
static ULONG gL[3] = { 0, 0, 0 };        /* L after LMh: 0 => = L of the request row */
static int gTsBad;                       /* 1 => PepTsSample failed this tick */
static int gBadSensor = -1;             /* this TSENS0 sensor is invalid (the rest of the domain is fine) */
static ULONG gPm = PM_V2 | PM_R1 | PM_R2;

static void EBoot(int e2)
{
    ULONG d, i;
    static const UCHAR l0[17] = { 15, 21, 27, 32, 36, 41, 46, 51, 56, 61, 65, 70, 74, 79, 84, 89, 94 };
    static const UCHAR l1[18] = { 37, 43, 49, 55, 61, 67, 72, 77, 82, 87, 92, 97, 102, 107, 112, 117, 122, 126 };
    static const UCHAR l2[21] = { 44, 50, 56, 62, 68, 73, 79, 85, 91, 97, 103, 108, 113, 118, 123, 128, 133, 138, 143, 148, 166 };
    const UCHAR *ls[3] = { l0, l1, l2 };

    gModeEff = gPm | (e2 ? (PM_E1 | PM_E2) : 0);
    Boot(e2);                                            /* tscapglue: gDom, gReg, TsCap */
    for (d = 0; d < 3; d++) {
        gDom[d].Enabled = TRUE; gDom[d].LutOk = TRUE; gDom[d].LutMatch = TRUE;
        gDom[d].MaxIdx = (d == 0) ? 16 : (d == 1) ? 17 : 20;           /* PepMaxIdx 10,11,14 hex of the owner */
        for (i = 0; i < gDom[d].Rows; i++) { gDom[d].L[i] = ls[d][i]; gDom[d].Src[i] = (d == 0 && i == 0) ? 0 : 1; }
        gL[d] = 0;
    }
    gE2Req = (BOOLEAN)e2; gTlast = 0; gTsBadRun = 0; gTsBad = 0; gRwMaps = 0; gRwMapFail = 0; gMapMask = 0; gTempSoft = 850;
    gDrvStart = gNow;
    memset(&gEpsRaw, 0, sizeof(gEpsRaw));
    gEpsMode = gEpsKill = gEpsPendPrev = gEpsKillNow = gEpsLatch = 0;
    gEpsKillSt = gEpsPendSt = gEpsPendClrSt = gEpsMapSt = PEP_NOT_TRIED;
    gEpsWhy = EPS_W_OFF; gEpsPend = gEpsPendClr = gEpsPendDirty = FALSE; gEpsShut = 0;
    gEpsPendMs = gEpsPendFail = gEpsPendUndoN = 0;
    for (d = 0; d < 3; d++) {
        gEpsCap[d] = PEP_NO_CAP; gEpsTgt[d] = gEpsWr[d] = EPS_NOIDX; gEpsRbkTick[d] = 0; gEpsRbRun[d] = 0;
        gEpsLmhTmin[d] = gEpsTmax[d] = TSC_NONE; gEpsForN[d] = 0; gEpsForLast[d] = EPS_NOIDX;
    }
    memset(gEpsLvlS, 0, sizeof(gEpsLvlS)); memset(gEpsBandS, 0, sizeof(gEpsBandS)); memset(gEpsLmhS, 0, sizeof(gEpsLmhS));
    gEpsWrMask = gEpsRbkPend = gEpsTickN = gEpsWouldS = gEpsWrN = gEpsOnS = gEpsRestN = gEpsHotN = 0;
    gEpsRbOk = gEpsRbBad = gEpsRbkOk = gEpsRbkBad = gEpsRingPos = 0; gEpsRbLast = EPS_NOIDX;
    gEpsHotT = TSC_NONE;
    gPutN = 0; gOpenN = 0;
    EpsReadParameters(0);
    EpsEntry();
}

/* Order -- as in PepEvtTimer: PepThermal, PepLmh, TscTick, EpsTick, E2 write, TscVerify. */
static void ETick(int s, int g, int p)
{
    ULONG n, d;
    int mx;
    gTick++;
    gNow += 10000000;
    for (n = 0; n < 16; n++) {
        int t = gTscDomOf[n] == 0 ? s : gTscDomOf[n] == 1 ? g : p;
        gTsRaw[0][n] = (t == TSC_NONE || (int)n == gBadSensor) ? 0 : (((ULONG)(t - (int)((gTick + n) & 1u)) & 0xFFFu) | TSC_ST_VALID);
    }
    if (gTsBad) { gTsBadRun++; } else {                 /* PepThermal */
        gTsBadRun = 0; gThermOkTime = gNow;
        mx = s; if (g > mx) mx = g; if (p > mx) mx = p; gTlast = mx;
    }
    for (d = 0; d < 3; d++) {                            /* PepLmh: +0x320 and +0x20 of this tick */
        ULONG req = gReg[d][EPSS_PERF / 4];
        gDom[d].Perf = req;
        gDom[d].State = (gL[d] != 0) ? gL[d] : (req < gDom[d].Rows ? gDom[d].L[req] : 0);
    }
    TscTick();
    EpsTick();
    if (gE2On != 0) {
        InterlockedIncrement(&gInFlight);
        if (gFailSafe == 0) for (d = 0; d < 3; d++) PepApplyDomain(d, TRUE);
        InterlockedDecrement(&gInFlight);
    }
    TscVerify();
}
static void ETicks(int n, int s, int g, int p) { while (n-- > 0) ETick(s, g, p); }

static void Key2(void) { SetU("EpssMode", 2); SetU("EpssKey", EPS_KEY); }
static void Clear(void) { gKvN = 0; }

#ifndef EPSSGLUE_LIB                     /* epssoff.c includes this file without main */
int main(void)
{
    ULONG d, puts0;
    UCHAR idx[3] = { 16, 11, 10 }, bad[3] = { 16, 12, 10 };

    /* 1. default: inert -- no register read/write in the tick, no MMIO writes, no mappings; 2 values in flash */
    Clear(); EBoot(0); ETicks(300, 900, 900, 900);
    CHECK(gPutN == 0 && gOpenN == 0 && gWrN == 0 && gRwMaps == 0 && gEpsTickN == 0 && gEpsWhy == EPS_W_OFF, "default inert");
    CHECK(Hw(0) == 13 && Hw(1) == 0 && Hw(2) == 0, "UEFI rows untouched");
    gFlushVals = 0; EpsFlush(0); CHECK(gFlushVals == 2, "default flush = 2 values (%d)", gFlushVals);

    /* 2. mode 1: log without writes; bands, LMh, shadow target; and with E2 also zero module writes */
    Clear(); SetU("EpssMode", 1); EBoot(0); gL[1] = 60; ETicks(200, 600, 780, 720);
    CHECK(gWrN == 0 && gRwMaps == 0 && gEpsWhy == EPS_W_LOG && gEpsTickN == 200, "mode 1: no writes (%u)", gEpsWhy);
    CHECK(gEpsTgt[0] == 13 && gEpsTgt[1] == 9 && gEpsTgt[2] == 8 && gEpsWouldS == 200, "shadow target %u %u %u (%u)", gEpsTgt[0], gEpsTgt[1], gEpsTgt[2], gEpsWouldS);
    CHECK(gEpsBandS[1][3] == 200 && gEpsLmhS[1][3] == 0, "gold band 75-79 (UEFI row 0: L 37 < 60 -> no LMh)");
    CHECK(gEpsLmhS[0][1] == 0 && gEpsBandS[2][2] == 200, "silver/prime bands");
    CHECK(gEpsLvlS[1][1] == 200 && gEpsCap[1] == 9, "gold level 1 => cap 9 (%u)", gEpsCap[1]);
    CHECK(gEpsForN[0] == 0 && gEpsForN[1] == 0 && gEpsForN[2] == 0, "no foreign writes");
    gReg[2][EPSS_PERF / 4] = 5; gL[2] = 70; ETicks(3, 650, 650, 650);
    CHECK(gEpsForN[2] == 3 && (gEpsForLast[2] & 0xFF) == 5 && gEpsLmhS[2][1] == 3 && gEpsLmhTmin[2] >= 648, "foreign + LMh %u %u", gEpsForN[2], gEpsLmhS[2][1]);
    gFlushVals = 0; EpsFlush(0); CHECK(gFlushVals > 30, "mode 1 flush has full log");
    Clear(); SetU("EpssMode", 1); EBoot(1); ETicks(150, 850, 850, 850);
    CHECK(gEpsWrN == 0 && gEpsWhy == EPS_W_LOG && Hw(1) == 17 && gEpsHotN == 150, "mode 1 under E2: E2 owns +0x320");

    /* 3. mode 2 without key => 1; with E2 => E2 refusal, zero module writes */
    Clear(); SetU("EpssMode", 2); EBoot(0); ETicks(200, 600, 600, 600);
    CHECK(gEpsMode == 1 && gWrN == 0 && gEpsWhy == EPS_W_LOG, "no key => log");
    Clear(); Key2(); EBoot(1); ETicks(200, 600, 600, 600);
    CHECK(gEpsMode == 2 && gEpsWhy == EPS_W_E2 && gEpsWrN == 0 && gRwMaps == 0 && GetU("Epss_Pend") == -1, "E2 boot: refused");
    Clear(); Key2(); gPm = PM_V2 | PM_R1; EBoot(0); ETicks(200, 600, 600, 600);
    CHECK(gEpsWhy == EPS_W_HW && gWrN == 0, "no R2 => refused"); gPm = PM_V2 | PM_R1 | PM_R2;
    Clear(); Key2(); EBoot(0); gDom[2].LutMatch = FALSE; ETicks(200, 600, 600, 600);
    CHECK(gEpsWhy == EPS_W_HW && gWrN == 0, "LUT mismatch => refused");
    Clear(); Key2(); EBoot(0); gE2Req = TRUE; ETicks(200, 600, 600, 600);
    CHECK(gEpsWhy == EPS_W_E2 && gWrN == 0, "E2 requested (not on yet) => refused");
    Clear(); SetU("EpssMode", 0); SetU("EpssKey", EPS_KEY); Set("EpssIdx", REG_BINARY, idx, 3); EBoot(0); ETicks(200, 600, 600, 600);
    CHECK(gWrN == 0 && gPutN == 0 && gOpenN == 0 && gEpsTickN == 0, "mode 0 with key/idx present: inert");

    /* 4. mode 2: 120 s wait, Pend BEFORE the write, target, rows; Pend cleared after 120 s */
    Clear(); Key2(); EBoot(0); ETicks(119, 600, 600, 600);
    CHECK(gWrN == 0 && gEpsWhy == EPS_W_WAIT && GetU("Epss_Pend") == -1, "wait 120 s (%u)", gEpsWhy);
    ETick(600, 600, 600);
    CHECK(GetU("Epss_Pend") == 1 && Hw(0) == 13 && Hw(1) == 9 && Hw(2) == 8 && gEpsWhy == EPS_W_ON, "written 13/9/8 (%u %u %u)", Hw(0), Hw(1), Hw(2));
    CHECK(gRwMaps == 3 && gWrBadOff == 0 && gWroteMask == 7 && gRaised == 0, "RW maps, only +0x320, IRQL balanced");
    puts0 = gWrN; ETicks(60, 600, 600, 600);
    CHECK(gWrN == puts0 && gEpsRbOk >= 180 && gEpsRbBad == 0, "no rewrites, readback ok (%u)", gEpsRbOk);
    ETicks(59, 600, 600, 600); CHECK(GetU("Epss_Pend") == 1, "pend at 119 s");
    ETick(600, 600, 600); CHECK(GetU("Epss_Pend") == 0, "pend cleared at 120 s");

    /* 5. 75/80 °C: ceilings by TsCapIdx1/2, back after cooling */
    Clear(); Key2(); Set("EpssIdx", REG_BINARY, idx, 3); EBoot(0); ETicks(121, 600, 600, 600);
    CHECK(Hw(0) == 16 && Hw(1) == 11 && Hw(2) == 10, "cfg 16/11/10 (%u %u %u)", Hw(0), Hw(1), Hw(2));
    ETick(760, 600, 810);
    CHECK(Hw(0) == 13 && Hw(1) == 11 && Hw(2) == 6, "75/80 caps same tick (%u %u %u)", Hw(0), Hw(1), Hw(2));
    ETicks(30, 600, 600, 600);
    CHECK(Hw(0) == 16 && Hw(2) == 10, "cooled back (%u %u)", Hw(0), Hw(2));
    EpsShutdown();
    Set("EpssIdx", REG_BINARY, bad, 3); EBoot(0); ETicks(121, 600, 600, 600);
    CHECK(Hw(0) == 13 && Hw(1) == 9 && Hw(2) == 8 && (gEpsCfg.Rej & EPS_P_IDX), "bad EpssIdx => defaults");

    /* 6. hot (85 °C, on at least one domain): UEFI rows, FS_EPSS, auto-kill */
    Clear(); Key2(); EBoot(0); ETicks(125, 600, 600, 600); CHECK(Hw(1) == 9, "on");
    ETick(600, 600, 850);
    CHECK(Hw(0) == 13 && Hw(1) == 0 && Hw(2) == 0 && (gFailSafe & FS_EPSS) && gEpsLatch == EPS_W_HOT, "hot => UEFI rows");
    CHECK(GetU("EpssMode") == 0 && GetU("Epss_AutoKill") == 1 && GetU("Epss_Pend") == 0, "hot => kill written, pend 0 (%ld)", (long)GetU("Epss_Pend"));
    puts0 = gWrN; ETicks(30, 600, 600, 600); CHECK(gWrN == puts0 && Hw(1) == 0, "no writes after abort");
    EBoot(0); ETicks(200, 600, 600, 600); CHECK(gEpsWhy == EPS_W_OFF && gWrN == 0 && gEpsKill == 1, "next boot: killed");
    SetU("EpssMode", 2); EBoot(0); ETicks(200, 600, 600, 600); CHECK(gEpsWhy == EPS_W_KILL && gWrN == 0, "AutoKill holds even with EpssMode 2");
    /* hot BEFORE the first write: latch, no FailSafe */
    Clear(); Key2(); EBoot(0); ETicks(100, 600, 600, 600); ETick(900, 600, 600); ETicks(100, 600, 600, 600);
    CHECK(gWrN == 0 && gEpsLatch == EPS_W_HOT && gFailSafe == 0 && GetU("Epss_AutoKill") == -1, "hot before write => latch only");
    /* PepTempSoft from the registry (in the driver) */
    Clear(); Key2(); EBoot(0); ETicks(125, 600, 600, 600); gTempSoft = 700; ETick(650, 650, 650);
    CHECK(Hw(1) == 9 && gEpsLatch == 0, "below PepTempSoft"); gTempSoft = 640; ETick(650, 600, 600);
    CHECK(Hw(1) == 0 && gEpsLatch == EPS_W_HOT, "PepTempSoft from registry honoured");

    /* 7. readback: hardware does not hold => 3 ticks => FS_EPSS + kill */
    Clear(); Key2(); EBoot(0); gStuckHw = 1; ETicks(122, 600, 600, 600);
    CHECK(gEpsRbBad == 4 && gFailSafe == 0, "2 mismatches per domain tolerated (%u)", gEpsRbBad);
    ETick(600, 600, 600);
    CHECK((gFailSafe & FS_EPSS) && gEpsLatch == EPS_W_RB && GetU("Epss_AutoKill") == 1, "rb => abort");
    gStuckHw = 0;

    /* 8. TSENS: one gap -- hold; TSENS_BAD_RUN in a row -- emergency stop */
    Clear(); Key2(); EBoot(0); ETicks(125, 600, 600, 600);
    gTsBad = 1; ETick(600, 600, 600); CHECK(Hw(1) == 9 && gEpsWhy == EPS_W_TS && gFailSafe == 0, "one bad: hold");
    ETick(600, 600, 600); CHECK(gFailSafe == 0, "two bad: hold");
    ETick(600, 600, 600); CHECK((gFailSafe & FS_EPSS) && gEpsLatch == EPS_W_TSBAD && Hw(1) == 0, "three bad => abort");
    gTsBad = 0;
    /* domain sensor invalid => Fault => not above the UEFI row */
    Clear(); Key2(); EBoot(0); ETicks(125, 600, 600, 600); ETicks(3, 600, TSC_NONE, 600);
    CHECK(Hw(1) == 0 && Hw(0) == 13 && Hw(2) == 8 && gFailSafe == 0, "gold fault => row 0 (%u)", Hw(1));

    /* 9. EpssMode lowered live => rollback to UEFI rows, readback confirmation; does not rise back */
    Clear(); Key2(); EBoot(0); ETicks(125, 600, 600, 600);
    SetU("EpssMode", 1); ETicks(6, 600, 600, 600);
    CHECK(Hw(0) == 13 && Hw(1) == 0 && Hw(2) == 0 && gEpsRestN == 1 && gEpsRbkOk == 3 && gFailSafe == 0, "live down => rollback (%u)", gEpsRbkOk);
    SetU("EpssMode", 2); ETicks(20, 600, 600, 600); CHECK(Hw(1) == 0 && gEpsMode == 1, "stays down");
    ETicks(120, 600, 600, 600); CHECK(GetU("Epss_Pend") == 0, "pend cleared after rollback");
    SetU("EpssMode", 0); ETicks(10, 600, 600, 600); CHECK(gEpsWhy == EPS_W_OFF, "off");

    /* 10. crash in the Pend window => next boot disables the module; manual reset re-enables it */
    Clear(); Key2(); EBoot(0); ETicks(125, 600, 600, 600); CHECK(GetU("Epss_Pend") == 1, "pend");
    EBoot(0); CHECK(GetU("EpssMode") == 0 && GetU("Epss_AutoKill") == 1 && GetU("Epss_Pend") == 0, "auto-kill");
    ETicks(200, 600, 600, 600); CHECK(gWrN == 0, "killed boot: no writes");
    Key2(); SetU("Epss_AutoKill", 0); EBoot(0); ETicks(125, 600, 600, 600); CHECK(Hw(1) == 9, "re-enabled by hand");

    /* 11. Pend not written => no writes; a value that may have remained is cleared */
    Clear(); Key2(); EBoot(0); ETicks(119, 600, 600, 600); gPutFail = 4; ETick(600, 600, 600);
    CHECK(gWrN == 0 && gEpsWhy == EPS_W_PEND && gEpsPendDirty, "pend failed => no write");
    gPutFail = 0; ETick(600, 600, 600);
    CHECK(GetU("Epss_Pend") == 1 && Hw(1) == 9, "retry next tick writes pend first");
    Clear(); Key2(); EBoot(0); ETicks(119, 600, 600, 600); gPutFail = 1; ETicks(40, 600, 600, 600);
    CHECK(gWrN == 0 && gEpsPendFail == EPS_PEND_TRIES, "tries exhausted, no writes (%u)", gEpsPendFail);
    gPutFail = 0;

    /* 12. shutdown: latch, Pend cleared; no first write after shutdown; D0Exit-FailSafe restores UEFI rows */
    Clear(); Key2(); EBoot(0); ETicks(125, 600, 600, 600);
    EpsShutdown(); CHECK(GetU("Epss_Pend") == 0 && gEpsShut == 1, "shutdown clears pend");
    PepFailSafe(FS_D0EXIT); CHECK(Hw(0) == 13 && Hw(1) == 0 && Hw(2) == 0, "D0Exit restores UEFI rows");
    ETicks(5, 600, 600, 600); CHECK(gEpsWrMask == 0 && gEpsWhy == EPS_W_FS, "after FS no ownership");
    Clear(); Key2(); EBoot(0); ETicks(100, 600, 600, 600); EpsShutdown(); ETicks(50, 600, 600, 600);
    CHECK(gWrN == 0 && GetU("Epss_Pend") == -1 && gEpsWhy == EPS_W_SHUT, "no first write after shutdown (%u)", gEpsWhy);

    /* 13. RW mapping failed: MAP latch, zero writes */
    Clear(); Key2(); EBoot(0); gRwMapFail = 2; ETicks(130, 600, 600, 600);
    CHECK(gWrN == 0 && gEpsLatch == EPS_W_MAP && gDom[0].Rw == NULL && gFailSafe == 0, "map fail");

    /* 14. TsCap in mode 1 together with EPSS 2 (TsCap log only) -- EPSS writes, TsCap does not publish a ceiling */
    Clear(); Key2(); Set("EpssIdx", REG_BINARY, idx, 3); SetU("TsCapMode", 1); EBoot(0); ETicks(125, 760, 600, 600);
    CHECK(Hw(0) == 13 && Hw(1) == 11 && gTsCapIdx[0] == PEP_NO_CAP && gTscWhy == TSC_W_LOG, "tscap log + epss write");

    /* 14a. RpmhMode != 0 in this boot => EPSS does not write (one risky module per boot) */
    Clear(); Key2(); EBoot(0); gRpMode = 1; ETicks(130, 600, 600, 600);
    CHECK(gWrN == 0 && gEpsWhy == EPS_W_ONE && GetU("Epss_Pend") == -1, "rpmh active => one module (%u)", gEpsWhy);
    gRpMode = 0; ETick(600, 600, 600); CHECK(Hw(1) == 9, "rpmh off live => writes");

    /* 15. one domain sensor invalid (domain T present, but the tick is bad) => Fault => UEFI row */
    Clear(); Key2(); EBoot(0); ETicks(125, 600, 600, 600); gBadSensor = 6; ETicks(3, 600, 600, 600); gBadSensor = -1;
    CHECK(Hw(1) == 0 && gEpsDom[1].Fault == 1 && gFailSafe == 0, "one bad gold sensor => fault, row 0 (%u)", Hw(1));

    /* 16. a failed Pend=1 left in the hive is cleared even when there was never a write (HOT latch) */
    Clear(); Key2(); EBoot(0); ETicks(119, 600, 600, 600); gPutFail = 4; ETick(600, 600, 600);
    CHECK(GetU("Epss_Pend") == 1 && gEpsPendDirty && gWrN == 0, "pend in hive, write failed");
    gPutFail = 0; ETick(900, 600, 600);
    CHECK(gWrN == 0 && gEpsLatch == EPS_W_HOT && GetU("Epss_Pend") == 0, "dirty pend undone (%ld)", (long)GetU("Epss_Pend"));

    /* 17. foreign (not ours, not power) FailSafe while we held the rows => Pend stays => next boot disables the module */
    Clear(); Key2(); EBoot(0); ETicks(125, 600, 600, 600); PepFailSafe(FS_NOTIFY); ETicks(130, 600, 600, 600);
    CHECK(GetU("Epss_Pend") == 1 && Hw(1) == 0, "foreign failsafe keeps pend"); EpsShutdown(); CHECK(GetU("Epss_Pend") == 1, "and at shutdown");
    EBoot(0); CHECK(GetU("Epss_AutoKill") == 1, "next boot kills");

    /* 18. after shutdown a new target (Pend already set) is not written */
    Clear(); Key2(); Set("EpssIdx", REG_BINARY, idx, 3); EBoot(0); ETicks(125, 600, 600, 600); CHECK(Hw(0) == 16, "on 16");
    EpsShutdown(); puts0 = gWrN; ETicks(5, 760, 600, 600);
    CHECK(gWrN == puts0 && Hw(0) == 16 && gEpsWhy == EPS_W_SHUT, "no write after shutdown (%u)", gEpsWhy);

    /* 19. rollback the hardware did not accept => RbkBad */
    Clear(); Key2(); EBoot(0); ETicks(125, 600, 600, 600); gStuckHw = 1; SetU("EpssMode", 1); ETicks(12, 600, 600, 600);
    CHECK(gEpsRbkBad == 2 && gEpsRbkOk == 1 && gEpsRbkPend == 0, "rollback not taken by hw (%u ok %u bad)", gEpsRbkOk, gEpsRbkBad);
    gStuckHw = 0;

    printf("epssglue: %d checks, %d failures\n", gChecks, gFail);
    return gFail ? 1 : 0;
}
#endif
