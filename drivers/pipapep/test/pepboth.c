// SPDX-License-Identifier: MIT
/*
 * pepboth.c — 3.0.0.26: both modules together (pipapep_rpmh.h + pipapep_tscap.h) with the REAL PepEvtShutdown and QcShutdown.
 * 3.0.0.27: + "EPSS direct" module (pipapep_epss.h): mode 0 inert, mode 1 does not write under E2, own marker and auto-kill.
 * Stubs and pipapep.c functions — from tscapglue.c; pepboth.py prepares the files and runs. Not part of the driver build.
 * Run: python3 -I pipapep/test/pepboth.py [build dir]
 */
#define main tsc_main
#include "tscapglue.c"
#undef main
#include <setjmp.h>
#include <stdlib.h>

/* ---- stubs missing in tscapglue.c ---- */
typedef void *PVOID;
typedef char CHAR;
typedef long long LONGLONG;
typedef void *WDFDEVICE;
typedef union { LONGLONG QuadPart; } LARGE_INTEGER, PHYSICAL_ADDRESS;
typedef struct { PHYSICAL_ADDRESS BaseAddress, NumberOfBytes; } PMR, *PPHYSICAL_MEMORY_RANGE;
#define ARRAYSIZE(a) (sizeof(a) / sizeof((a)[0]))
#define POOL_FLAG_NON_PAGED 1
#define PAGE_READONLY 2
#define PAGE_NOCACHE 0x200
#define EXCEPTION_EXECUTE_HANDLER 1
#define QC_EV_RPMH 15
#define SE6_EV_SHUTDOWN 0
#define KernelMode 0
#define UNREFERENCED_PARAMETER(x) ((void)(x))
static jmp_buf gJb;
#define __try if (setjmp(gJb) == 0)
#define __except(x) else
#define GetExceptionCode() 0xC0000005u
static LONG64 gDrvStart;
static volatile LONG gClean, gShutN;
static int gMaps, gMmRd, gPools, gPuts0;
static unsigned char gDb[0x20000];
static ULONG gRingN;
static void PcieRing(ULONG t, ULONG a, ULONG b, ULONG c) { (void)t; (void)a; (void)b; (void)c; gRingN++; }
static void KeDelayExecutionThread(int m, BOOLEAN a, LARGE_INTEGER *d) { (void)m; (void)a; (void)d; }
static LARGE_INTEGER KeQueryPerformanceCounter(LARGE_INTEGER *f)
{
    static LONGLONG q; LARGE_INTEGER r;
    if (f) f->QuadPart = 19200000;
    q += 10; r.QuadPart = q; return r;
}
static void KeQuerySystemTimePrecise(LARGE_INTEGER *t) { t->QuadPart = 1 + gNow; }
static PPHYSICAL_MEMORY_RANGE MmGetPhysicalMemoryRanges(void) { return calloc(1, sizeof(PMR)); }
#define ExFreePool free
static void *ExAllocatePool2(ULONG f, size_t n, ULONG t) { (void)f; (void)t; gPools++; return calloc(1, n); }
static void *MmMapIoSpaceEx(PHYSICAL_ADDRESS pa, size_t n, ULONG p)
{
    if (pa.QuadPart != 0x80860000 || n != 0x20000 || p != (PAGE_READONLY | PAGE_NOCACHE)) abort();
    gMaps++; return gDb;
}
static void MmUnmapIoSpace(void *p, size_t n) { (void)p; (void)n; }
static ULONG RpReg(volatile ULONG *p) { gMmRd++; return *p; }
#undef READ_REGISTER_ULONG
#define READ_REGISTER_ULONG RpReg
static void PutQ(WDFKEY k, PCWSTR n, LONG64 v);
/* state touched by PepEvtShutdown / QcShutdown */
static WDFDEVICE gPnpDev = NULL;
static ULONG gSe6EnableRaw, gSe6AutoKillNow;
static NTSTATUS gSe6TriesSt, gSe6TriesClrSt, gWlanPendClrSt;
static ULONG gWlanApplied;
static BOOLEAN gWlanPendClr;
static void Se6Ring(ULONG t, ULONG a, ULONG b, ULONG c) { (void)t; (void)a; (void)b; (void)c; }
static void PepFlush(WDFDEVICE d, BOOLEAN z) { (void)d; (void)z; }

#include "rpmh_narrow.h"                 /* pipapep_rpmh.h without the L prefix (roles "driver" and "registry" — tscapglue.c) */
static void PutQ(WDFKEY k, PCWSTR n, LONG64 v) { (void)k; (void)n; (void)v; gFlushVals++; }
/* 3.0.0.27: pipapep.c state and stubs needed by pipapep_epss.h */
#define _In_reads_(x)
#define STATUS_SUCCESS 0
#define PAGE_READWRITE 4
static BOOLEAN gE2Req;
static volatile LONG gTlast, gTsBadRun;
static ULONG gTempSoft = 850, gMapMask;
static const ULONG64 gEpssPhys[3] = { 0x18591000ULL, 0x18592000ULL, 0x18593000ULL };
static int gEpsMaps;
static void KeRaiseIrql(KIRQL n, KIRQL *o) { (void)n; *o = 0; }
static void KeLowerIrql(KIRQL o) { (void)o; }
static PUCHAR PepMap(ULONG64 phys, BOOLEAN wr, BOOLEAN *fb) { (void)phys; (void)wr; *fb = FALSE; gEpsMaps++; return NULL; }
static void PepUnmapRw(void) { }
#include "epss_narrow.h"                 /* pipapep_epss.h without the prefix L */
static int gAdShutN;                     /* 3.0.0.28: pipapep_adsp.h is not built here (its model is adspsim.c) */
static void AdShutdown(void) { gAdShutN++; }
static void BcmShutdown(void) { }        /* 3.0.0.43: pipapep_bcm.h is not built here */
#include "shut_extract.h"                /* real QcShutdown (pipapep_qc.h) and PepEvtShutdown (pipapep_se6.h) */

/* ---- scenario ---- */
static int gEpsSet = -1;                             /* 3.0.0.27: EpssMode for Both (-1 — none) */
static void Both(int rp, int ts, ULONG key)          /* new boot; -1 — no value; registry is kept */
{
    free(gRpOut); gRpOut = NULL;
    gRpMode = gRpKillPar = gRpPendPrev = gRpFails = gRpSeh = gRpUs = gRpRunMs = 0;
    gRpWhy = RP_WHY_OFF; gRpRc = RP_RC_NONE; gRpUtc = 0;
    gRpEver = gRpKillNow = gRpDone = gRpPend = FALSE;
    gRpPendSt = gRpClrSt = gRpKillSt = PEP_NOT_TRIED;
    gRpDirty = 0; gRpShut = gRpBusy = 0;
    gMaps = gMmRd = gPools = 0; gRingN = 0; gClean = 0; gShutN = 0; gFlushVals = 0;
    if (rp >= 0) SetU("RpmhMode", (ULONG)rp);
    if (ts >= 0) SetU("TsCapMode", (ULONG)ts);
    if (key) SetU("TsCapKey", key);
    Boot(1);                                         /* TscReadParameters + TscEntry (tscapglue) */
    gDrvStart = gNow; gFlushNow = 0; gTscTickN = 0;
    gPuts0 = gPutN;
    RpReadParameters(0);
    RpEntry();
    if (gEpsSet >= 0) SetU("EpssMode", (ULONG)gEpsSet);
    gEpsMode = gEpsKill = gEpsPendPrev = gEpsKillNow = gEpsLatch = 0; gEpsWhy = EPS_W_OFF; gEpsShut = 0;
    gEpsPend = gEpsPendClr = gEpsPendDirty = FALSE; gEpsTickN = gEpsWrN = gEpsMaps = 0; gModeEff = PM_V2 | PM_R1 | PM_R2 | PM_E1 | PM_E2;
    gE2Req = TRUE; gTlast = 0; gTsBadRun = 0;
    gPuts0 = gPutN;
    EpsReadParameters(0);
    EpsEntry();
}
static void Base(int t)                              /* .22: tick without modules */
{
    ULONG d, n;
    gTick++; gNow += 10000000;
    for (n = 0; n < 16; n++) gTsRaw[0][n] = ((ULONG)t & 0xFFFu) | TSC_ST_VALID;
    gThermOkTime = gNow;
    InterlockedIncrement(&gInFlight);
    for (d = 0; d < 3; d++) PepApplyDomain(d, TRUE);
    InterlockedDecrement(&gInFlight);
}
/* Call order — as in PepEvtTimer (pepboth.py checks it against pipapep.c): RpTick, ..., TscTick, write, TscVerify, Flush */
static void BTick(int t)
{
    if ((gTick + 1) % 5 == 0) RpReadLive(0);
    gNow += 10000000; RpTick(); gNow -= 10000000;    /* Tick() adds a second itself */
    Tick(t, t, t);
    EpsTick();                                       /* in the driver — between TscTick and the E2 write; under E2 the module does not write */
    if (gFlushNow) { gFlushNow = 0; RpFlush(0); TscFlush(0); EpsFlush(0); }
}
static void BTicks(int n, int t) { while (n-- > 0) BTick(t); }
static void Clear(void) { gKvN = 0; }

int main(void)
{
    ULONG hw22[3], wr22, d, k;

    ((ULONG *)gDb)[0] = 1; ((ULONG *)gDb)[1] = 0x0C0330DB;
    ((ULONG *)gDb)[2] = 4; ((ULONG *)gDb)[3] = 1u << 16;
    memcpy(gDb + 144, "smpa6", 5); ((ULONG *)gDb)[(144 + 16) / 4] = 0x40200;

    /* baseline .22: the same ticks without module code */
    Clear(); Both(-1, -1, 0);
    for (k = 0; k < 600; k++) Base(900);
    for (d = 0; d < 3; d++) hw22[d] = Hw(d);
    wr22 = gWrN;

    /* 1. both modes 0 (no values / explicit 0): same hardware as .22; no write to registry, MMIO, pool, flash */
    for (k = 0; k < 2; k++) {
        Clear(); Both(k ? 0 : -1, k ? 0 : -1, 0); BTicks(600, 900);
        for (d = 0; d < 3; d++) CHECK(Hw(d) == hw22[d] && gTsCapIdx[d] == PEP_NO_CAP, "0/0: dom %u", (unsigned)d);
        CHECK(gWrN == wr22 && gWrBadOff == 0, "0/0: perf writes %u != %u", (unsigned)gWrN, (unsigned)wr22);
        CHECK(gPutN == gPuts0 && gMaps + gMmRd + gPools == 0 && gRingN == 0 && gFlushNow == 0 && gFailSafe == 0, "0/0: side effect");
        CHECK(gTscTickN == 0 && gTscWhy == TSC_W_OFF && gRpWhy == RP_WHY_OFF, "0/0: why");
        gFlushVals = 0; RpFlush(0); CHECK(gFlushVals == 0, "0/0: Rpmh_* values");
        TscFlush(0); CHECK(gFlushVals == 2, "0/0: only TsCap_Mode, TsCap_Why");
        EpsFlush(0); CHECK(gFlushVals == 4, "0/0: only Epss_Mode, Epss_Why");
        CHECK(gEpsTickN == 0 && gEpsWhy == EPS_W_OFF && gEpsMaps == 0, "0/0: epss inert");
        PepEvtShutdown(0);
        CHECK(gPutN == gPuts0 && gClean == 1, "0/0: shutdown writes");
    }

    /* 2. both modes 1: cmd-db read once, TSENS log only; frequencies = .22, no ceilings and no TsCap_Pend */
    Clear(); Both(1, 1, 0); BTicks(118, 900);
    CHECK(gMaps == 0 && gRpWhy == RP_WHY_WAIT && gPutN == gPuts0, "1/1: before 120 s");
    BTicks(7, 900);
    CHECK(gMaps == 1 && gRpRc == 0 && GetU("Rpmh_Pend") == 1 && gTscTickN >= 124, "1/1: cmd-db read");
    CHECK(GetU("TsCap_Pend") == -1 && gTscWhy == TSC_W_LOG, "1/1: no TSENS marker");
    BTicks(475, 900);
    for (d = 0; d < 3; d++) CHECK(Hw(d) == hw22[d] && gTsCapIdx[d] == PEP_NO_CAP && gTscCap[d] != PEP_NO_CAP, "1/1: dom %u", (unsigned)d);
    CHECK(gWrN == wr22 && gMaps == 1 && GetU("Rpmh_Pend") == 0 && gFailSafe == 0 && gTscRbBad == 0, "1/1: end state");
    CHECK(GetU("TsCap_AutoKill") == -1 && GetU("Rpmh_AutoKill") == -1 && gTscTickN == 600, "1/1: kills / ticks");

    /* 3. shutdown in the Rpmh_Pend window, both 1: both latches, marker cleared, no new read */
    Clear(); Both(1, 1, 0); BTicks(125, 900);
    PepEvtShutdown(0);
    CHECK(gRpShut == 1 && gTscShut == 1 && gEpsShut == 1 && gClean == 1 && GetU("Rpmh_Pend") == 0, "1/1 shutdown");
    CHECK(gAdShutN >= 1, "AdShutdown called from QcShutdown (%d)", gAdShutN);
    Clear(); Both(1, 1, 0); BTicks(100, 900); PepEvtShutdown(0); gClean = 0; BTicks(100, 900);
    CHECK(gMaps == 0 && GetU("Rpmh_Pend") == -1 && GetU("TsCap_Pend") == -1, "1/1 nothing starts after shutdown");

    /* 4. shutdown with both markers on disk (TSENS mode 2 — only here, on the host): both cleared; no new ceiling */
    Clear(); Both(1, 2, TSC_KEY); BTicks(118, 400); BTicks(8, 900);
    CHECK(GetU("Rpmh_Pend") == 1 && GetU("TsCap_Pend") == 1 && gTsCapIdx[0] != PEP_NO_CAP, "both markers set");
    PepEvtShutdown(0);
    CHECK(GetU("Rpmh_Pend") == 0 && GetU("TsCap_Pend") == 0, "both markers cleared");

    /* 5. crash: auto-kill only of the module whose marker remained */
    Clear(); SetU("Rpmh_Pend", 1); Both(1, 1, 0); BTicks(300, 900);
    CHECK(GetU("Rpmh_AutoKill") == 1 && gMaps == 0 && GetU("TsCap_AutoKill") == -1 && gTscMode == 1 && gTscTickN == 300, "rpmh kill only");
    Both(1, 1, 0); BTicks(300, 900);                 /* next boot: marker is gone, Rpmh_AutoKill holds */
    CHECK(gMaps == 0 && gRpWhy == RP_WHY_KILL && gTscTickN == 300, "rpmh stays killed");
    Clear(); SetU("TsCap_Pend", 1); Both(1, 1, 0); BTicks(300, 900);
    CHECK(GetU("TsCap_AutoKill") == 1 && GetU("TsCapMode") == 0 && GetU("Rpmh_AutoKill") == -1 && GetU("RpmhMode") == 1 && gMaps == 1,
          "tscap kill only");
    Clear(); SetU("TsCap_Pend", 1); SetU("Rpmh_Pend", 1); Both(1, 1, 0); BTicks(300, 900);
    CHECK(GetU("TsCap_AutoKill") == 1 && GetU("Rpmh_AutoKill") == 1 && gMaps == 0, "both killed");

    /* 6. 3.0.0.27: EPSS mode 1 and mode 2 with key (host build with EPS_WR_ALLOWED) under E2 — frequencies = .22, no own write, marker, mapping */
    for (k = 1; k <= 2; k++) {
        Clear(); if (k == 2) SetU("EpssKey", EPS_KEY);
        gEpsSet = (int)k; Both(0, 0, 0); BTicks(600, 900); gEpsSet = -1;
        for (d = 0; d < 3; d++) CHECK(Hw(d) == hw22[d], "epss %u: dom %u", (unsigned)k, (unsigned)d);
        CHECK(gWrN == wr22 && gEpsWrN == 0 && gEpsMaps == 0 && GetU("Epss_Pend") == -1 && gEpsTickN == 600, "epss %u under E2", (unsigned)k);
        CHECK(gEpsWhy == (k == 1 ? EPS_W_LOG : EPS_W_E2), "epss %u why %u", (unsigned)k, (unsigned)gEpsWhy);
    }
    /* 7. the EPSS marker disables only EPSS */
    Clear(); SetU("Epss_Pend", 1); gEpsSet = 1; Both(1, 1, 0); BTicks(300, 900); gEpsSet = -1;
    CHECK(GetU("Epss_AutoKill") == 1 && GetU("EpssMode") == 0 && GetU("TsCap_AutoKill") == -1 && GetU("Rpmh_AutoKill") == -1 && gMaps == 1,
          "epss kill only");

    /* 8. EPSS mode 2 in a boot WITHOUT E2 together with RpmhMode=1 => refusal ONE (one risky module per boot); RpmhMode=0 => gate
     *    open (here the PepMap stub returns NULL => MAP latch, no writes) */
    for (k = 0; k < 2; k++) {
        Clear(); SetU("EpssKey", EPS_KEY); gEpsSet = 2; Both(k ? 0 : 1, 0, 0); gEpsSet = -1;
        gE2On = 0; gE2Req = FALSE; gModeEff = PM_V2 | PM_R1 | PM_R2;
        for (d = 0; d < 3; d++) { gDom[d].Rw = NULL; gDom[d].Enabled = gDom[d].LutOk = gDom[d].LutMatch = TRUE; }
        BTicks(200, 600);
        CHECK(k ? (gEpsWhy == EPS_W_MAP && gEpsMaps == 1) : (gEpsWhy == EPS_W_ONE && gEpsMaps == 0), "epss+rpmh %u: why %u maps %d",
              (unsigned)k, (unsigned)gEpsWhy, gEpsMaps);
        CHECK(gEpsWrN == 0, "epss+rpmh %u: no writes", (unsigned)k);
    }

    free(gRpOut);
    printf("%s: %d checks, %d failed\n", gFail ? "FAIL" : "OK", gChecks, gFail);
    return gFail != 0;
}
