// SPDX-License-Identifier: MIT
/*
 * tscapglue.c — host test of the driver part of the "TSENS cap" (../pipapep_tscap.h) together with the REAL PepDomCap /
 * PepApplyDomain / PepHwSetIdx / PepHwRestore / PepFailSafe* from ../pipapep.c: tscapmut.py extracts their text into
 * pep_extract.h before the build. Kernel, registry and MMIO are stubs below. Not part of the driver build.
 * Run: python3 -I pipapep/test/tscapmut.py [build dir]
 */
#include <stdio.h>
#include <string.h>
#include <stdint.h>

#define _In_
#define _Out_
#define _Inout_
#define _Out_writes_(x)
#define _In_reads_bytes_(x)
typedef uint32_t ULONG; typedef int32_t LONG; typedef int64_t LONG64; typedef uint64_t ULONG64;
typedef unsigned char UCHAR, *PUCHAR; typedef int16_t SHORT; typedef uint16_t USHORT; typedef unsigned char BOOLEAN;
typedef LONG NTSTATUS; typedef ULONG *PULONG; typedef int KIRQL; typedef int WDFKEY;
typedef const char *PCWSTR;
typedef struct { const char *s; } UNICODE_STRING; typedef const UNICODE_STRING *PCUNICODE_STRING;
#define VOID void
#define TRUE 1
#define FALSE 0
#define C_ASSERT(e) _Static_assert(e, #e)
#define NT_SUCCESS(s) ((s) >= 0)
#define DISPATCH_LEVEL 2
#define REG_DWORD 4UL
#define REG_BINARY 3UL
#define KEY_READ 1
#define WDF_NO_OBJECT_ATTRIBUTES NULL
#define RtlZeroMemory(p, n) memset(p, 0, n)
#define DECLARE_CONST_UNICODE_STRING(v, str) const UNICODE_STRING v = { str }

static int gFail = 0, gChecks = 0;
#define CHECK(cond, ...) do { gChecks++; if (!(cond)) { gFail++; printf("FAIL %s:%d: ", __FILE__, __LINE__); \
                              printf(__VA_ARGS__); printf("\n"); } } while (0)

/* hook: run gHookFn once BEFORE the write to *gHookX (simulates a foreign thread) */
static volatile LONG *gHookX;
static void (*gHookFn)(void), (*gPutHook)(void);
static void Hook(volatile LONG *p) { void (*f)(void) = gHookFn; if (f && p == gHookX) { gHookFn = NULL; f(); } }
static LONG InterlockedExchange(volatile LONG *p, LONG v) { LONG o; Hook(p); o = *p; *p = v; return o; }
static LONG InterlockedCompareExchange(volatile LONG *p, LONG v, LONG c) { LONG o = *p; if (o == c) *p = v; return o; }
static LONG InterlockedOr(volatile LONG *p, LONG v) { LONG o = *p; *p |= v; return o; }
static LONG InterlockedIncrement(volatile LONG *p) { return ++*p; }
static LONG InterlockedDecrement(volatile LONG *p) { return --*p; }
static void YieldProcessor(void) { }
static void KeStallExecutionProcessor(ULONG us) { (void)us; }
static KIRQL KeGetCurrentIrql(void) { return 0; }

/* ---- pipapep.c: state needed by the module ---- */
#include "pepdefs.h"                     /* from pipapep.c: PM_*, FS_*, EPSS_*, TSENS_*, PEP_NO_CAP, PEP_DOM, gDom */
static PUCHAR gTs[TSENS_COUNT];
static ULONG gTsRaw[TSENS_COUNT][TSENS_SENSORS];
static const ULONG gDomFirst[3] = { 0, 4, 7 }, gDomCpus[3] = { 4, 3, 1 }, gDomRowsExp[3] = { 17, 18, 21 };
static volatile LONG gTsCapIdx[3] = { PEP_NO_CAP, PEP_NO_CAP, PEP_NO_CAP };
static volatile LONG gCpuWant[8], gFailSafe, gNoMmio, gFailSrc, gFailMs, gE2On, gInFlight, gWroteMask, gFlushNow, gPerfWrites,
                     gRestorePost, gThermStale;
static volatile LONG64 gThermOkTime;
static ULONG gTick, gTryPend, gModeEff = PM_R1 | PM_R2 | PM_E1 | PM_E2 | PM_V2;
static LONG64 gNow;
static LONG64 KeQueryInterruptTime(void) { return gNow; }
static ULONG PepNowMs(void) { return (ULONG)(gNow / 10000); }
static void PepTouch(void) { }

/* ---- MMIO ---- */
static ULONG gReg[3][0x400];
static ULONG gWrN, gWrBadOff, gStuckHw;    /* gStuckHw: hardware ignores writes to +0x320 */
static ULONG RdReg(volatile ULONG *p) { return *p; }
static void WrReg(volatile ULONG *p, ULONG v)
{
    ULONG d;
    gWrN++;
    for (d = 0; d < 3; d++) {
        if (p >= &gReg[d][EPSS_PERF / 4] && p < &gReg[d][EPSS_PERF / 4 + 4]) { if (!gStuckHw) *p = v; return; }
    }
    gWrBadOff++;
}
#define READ_REGISTER_ULONG RdReg
#define WRITE_REGISTER_ULONG WrReg

/* ---- registry ---- */
typedef struct { char n[32]; ULONG type, len; UCHAR b[8]; } KV;
static KV gKv[32];
static int gKvN, gPutFail, gPutN, gOpenN, gCapBeforePend, gPend1N;
static KV *Find(const char *n) { int i; for (i = 0; i < gKvN; i++) if (!strcmp(gKv[i].n, n)) return &gKv[i]; return NULL; }
static void Set(const char *n, ULONG type, const void *b, ULONG len)
{
    KV *k = Find(n);
    if (!k) { k = &gKv[gKvN++]; memset(k, 0, sizeof(*k)); strncpy(k->n, n, 31); }
    k->type = type; k->len = len; memcpy(k->b, b, len);
}
static void SetU(const char *n, ULONG v) { Set(n, REG_DWORD, &v, 4); }
static LONG GetU(const char *n) { KV *k = Find(n); ULONG v; if (!k) return -1; memcpy(&v, k->b, 4); return (LONG)v; }
static NTSTATUS WdfRegistryQueryULong(WDFKEY k, PCUNICODE_STRING n, ULONG *v)
{
    KV *e = Find(n->s); (void)k;
    if (!e || e->type != REG_DWORD) return -1;
    memcpy(v, e->b, 4); return 0;
}
static NTSTATUS WdfRegistryQueryValue(WDFKEY k, PCUNICODE_STRING n, ULONG cb, void *b, ULONG *len, ULONG *type)
{
    KV *e = Find(n->s); (void)k;
    if (!e || e->len > cb) return -1;
    memcpy(b, e->b, e->len); *len = e->len; *type = e->type; return 0;
}
static int WdfGetDriver(void) { return 0; }
static NTSTATUS WdfDriverOpenParametersRegistryKey(int d, int a, void *o, WDFKEY *k) { (void)d; (void)a; (void)o; *k = 1; gOpenN++; return 0; }
static void WdfRegistryClose(WDFKEY k) { (void)k; }
static NTSTATUS PepParamPutEx(PCWSTR n, ULONG type, const void *b, ULONG len, BOOLEAN ap)
{
    ULONG v = 0;
    (void)ap; gPutN++;
    memcpy(&v, b, 4);
    if (strcmp(n, "TsCap_Pend") == 0 && v == 1 &&                  /* M1: at the moment of the Pend=1 write no ceiling is in effect yet */
        (gTsCapIdx[0] != PEP_NO_CAP || gTsCapIdx[1] != PEP_NO_CAP || gTsCapIdx[2] != PEP_NO_CAP)) gCapBeforePend++;
    if (strcmp(n, "TsCap_Pend") == 0 && v == 1) {
        void (*f)(void) = gPutHook;
        gPend1N++;
        gPutHook = NULL;
        if (f) f();                                                /* "another thread" exactly during the Pend=1 write Pend=1 */
    }
    if (gPutFail == 3) { Set(n, type, b, len); return -1; }        /* AssignValue succeeded, ZwFlushKey did not */
    if (gPutFail == 4) {                                           /* same for Pend=1; Pend=0 is not written at all */
        if (v == 1) Set(n, type, b, len);
        return -1;
    }
    if (gPutFail == 1 || (gPutFail == 2 && strcmp(n, "TsCapMode") == 0)) return -1;   /* 2 — only TsCapMode fails */
    Set(n, type, b, len); return 0;
}
static NTSTATUS PepParamPut(PCWSTR n, ULONG type, const void *b, ULONG len) { return PepParamPutEx(n, type, b, len, FALSE); }
static int gFlushVals;
static void PutU(WDFKEY k, PCWSTR n, ULONG v) { (void)k; (void)n; (void)v; gFlushVals++; }
static void PutB(WDFKEY k, PCWSTR n, const void *b, ULONG len) { (void)k; (void)n; (void)b; (void)len; gFlushVals++; }

#include "pep_extract.h"                 /* real pipapep.c functions */
#include "../peptscap.h"
#include "tscap_narrow.h"                /* pipapep_tscap.h without the L prefix in strings */

/* ---- scenarios ---- */
static void Boot(int e2)                 /* new boot: the registry is kept */
{
    ULONG d, i;
    memset((void *)gDom, 0, sizeof(gDom));
    memset(gReg, 0, sizeof(gReg));
    for (d = 0; d < 3; d++) {
        gDom[d].Ro = (PUCHAR)gReg[d];
        gDom[d].Rw = e2 ? (PUCHAR)gReg[d] : NULL;
        gDom[d].Rows = gDomRowsExp[d];
        gDom[d].MaxIdx = gDomRowsExp[d] - 1;
        gDom[d].Safe[0] = (d == 0) ? 13 : 0;
        gDom[d].Cap = PEP_NO_CAP;
        gDom[d].LastIdx = -1;
        gReg[d][EPSS_PERF / 4] = gDom[d].Safe[0];
        gTsCapIdx[d] = PEP_NO_CAP;
        gTscCap[d] = PEP_NO_CAP;
        gTscRbRun[d] = 0;
    }
    for (i = 0; i < 8; i++) gCpuWant[i] = 100;           /* the kernel asks for the maximum (MaxIdx will clip it) */
    for (d = 0; d < 3; d++) for (i = 0; i < gDomCpus[d]; i++) gCpuWant[gDomFirst[d] + i] = (LONG)gDom[d].MaxIdx;
    gFailSafe = gNoMmio = gFlushNow = gInFlight = gWroteMask = 0;
    gE2On = e2; gTick = 0; gTryPend = 0; gStuckHw = 0; gWrN = gWrBadOff = 0; gPutFail = 0; gPutN = 0; gOpenN = 0;
    gTs[0] = (PUCHAR)gReg;
    gTscKill = gTscPendPrev = gTscKillNow = 0; gTscWhy = TSC_W_OFF; gTscPend = gTscPendClr = FALSE; gTscPendFail = 0;
    gTscPendDirty = FALSE; gTscPendUndoN = 0; gTscShut = 0; gPend1N = 0;
    gTscRbOk = gTscRbBad = gTscRbSkip = gTscRbkPend = gTscRbkOk = gTscRbkBad = gTscRingPos = 0;
    TscReadParameters(0);
    TscEntry();
}

static void Tick(int s, int g, int p)    /* order — as in PepEvtTimer */
{
    ULONG n, d;
    gTick++;
    gNow += 10000000;
    for (n = 0; n < 16; n++) {
        int t = gTscDomOf[n] == 0 ? s : gTscDomOf[n] == 1 ? g : p;
        gTsRaw[0][n] = (t == TSC_NONE) ? 0 : (((ULONG)(t - (int)((gTick + n) & 1u)) & 0xFFFu) | TSC_ST_VALID);
    }
    gThermOkTime = gNow;
    TscTick();
    if (gE2On != 0) {
        InterlockedIncrement(&gInFlight);
        if (gFailSafe == 0) for (d = 0; d < 3; d++) PepApplyDomain(d, TRUE);
        InterlockedDecrement(&gInFlight);
    }
    TscVerify();
}
static ULONG Hw(ULONG d) { return gReg[d][EPSS_PERF / 4]; }
static void Ticks(int n, int s, int g, int p) { while (n-- > 0) Tick(s, g, p); }

static void HotTick(void) { Tick(850, 850, 850); }

int main(void)
{
    ULONG w, d, bad1[2] = { 1, 2 };

    /* 1. default (registry empty): no action, no registry write/open, index = kernel request */
    Boot(1); Ticks(50, 900, 900, 900);
    CHECK(gPutN == 0 && gOpenN == 0 && gTsCapIdx[0] == PEP_NO_CAP && gTscTickN == 0, "default must be inert");
    CHECK(Hw(0) == 16 && Hw(1) == 17 && Hw(2) == 20, "default request");
    gFlushVals = 0; TscFlush(0); CHECK(gFlushVals == 2, "default flush writes 2 values (%d)", gFlushVals);

    /* 2. mode 1: counts but does not publish */
    SetU("TsCapMode", 1); Boot(1); Ticks(20, 600, 850, 600);
    CHECK(gTscCap[1] == 7 && gTsCapIdx[1] == PEP_NO_CAP && Hw(1) == 17 && GetU("TsCap_Pend") == -1, "log only");
    CHECK(gTscRbOk == 60 && gTscRbBad == 0, "readback measured in mode 1 (%u)", gTscRbOk);

    /* 3. mode 2 without key => as 1; with a key of the wrong type => also */
    SetU("TsCapMode", 2); Boot(1); Ticks(5, 850, 850, 850); CHECK(Hw(1) == 17 && gTscMode == 1, "no key");
    Set("TsCapKey", REG_BINARY, bad1, 8); Boot(1); Ticks(5, 850, 850, 850); CHECK(Hw(1) == 17, "key wrong type");

    /* 4. E2 disabled => log only, zero writes to hardware */
    SetU("TsCapKey", TSC_KEY); Boot(0); Ticks(20, 850, 850, 850);
    CHECK(gWrN == 0 && gTscWhy == TSC_W_E2 && gTscCap[0] == 10 && GetU("TsCap_Pend") == -1, "E2 off: log only");

    /* 5. cap, two domains, Pend, rollback to the kernel request */
    Boot(1); Ticks(3, 600, 600, 600); CHECK(GetU("TsCap_Pend") == -1, "no pend before the first cap");
    Tick(600, 820, 760);
    CHECK(GetU("TsCap_Pend") == 1, "pend before cap");
    CHECK(Hw(0) == 16 && Hw(1) == 7 && Hw(2) == 8, "capped same tick %u %u %u", Hw(0), Hw(1), Hw(2));
    CHECK(gTscPre[1] == ((17u << 16) | 17u), "pre-cap state %x", gTscPre[1]);
    gCpuWant[4] = gCpuWant[5] = gCpuWant[6] = 12;          /* under the cap the kernel changed the request */
    Ticks(60, 600, 600, 600);
    CHECK(Hw(1) == 12 && Hw(2) == 20 && gTsCapIdx[1] == PEP_NO_CAP, "restored %u %u", Hw(1), Hw(2));
    CHECK(gTscRbkOk == 2 && gTscRbkBad == 0 && gTscRbkPend == 0 && gTscRbBad == 0, "rollback confirmed %u", gTscRbkOk);
    Ticks(59, 600, 600, 600); CHECK(GetU("TsCap_Pend") == 1, "pend still set 119 s after the first cap");
    Tick(600, 600, 600); CHECK(GetU("TsCap_Pend") == 0, "pend cleared at 120 s");
    CHECK(gWrBadOff == 0, "only +0x320 written");

    /* 6. live disable: rollback, does not rise back */
    Boot(1); Ticks(5, 850, 850, 850); CHECK(Hw(0) == 10 && Hw(1) == 7 && Hw(2) == 6, "cap 2");
    SetU("TsCapMode", 0); Ticks(6, 850, 850, 850);
    CHECK(Hw(0) == 16 && Hw(1) == 17 && Hw(2) == 20 && gTscRbkOk == 3, "live off restores %u", gTscRbkOk);
    SetU("TsCapMode", 2); Ticks(20, 850, 850, 850); CHECK(Hw(1) == 17 && gTscMode == 0, "latched down until reboot");
    CHECK(GetU("TsCap_Pend") == 1, "pend still waits"); Ticks(120, 850, 850, 850); CHECK(GetU("TsCap_Pend") == 0, "pend cleared when off");

    /* 7. crash before 120 s => the next boot disables the module for good */
    Boot(1); Ticks(5, 850, 850, 850); CHECK(GetU("TsCap_Pend") == 1, "pend");
    Boot(1); CHECK(GetU("TsCapMode") == 0 && GetU("TsCap_AutoKill") == 1 && GetU("TsCap_Pend") == 0, "auto-kill");
    Ticks(10, 850, 850, 850); CHECK(Hw(1) == 17 && gTscWhy != TSC_W_ON, "killed: no cap");
    SetU("TsCapMode", 2); Boot(1); Ticks(10, 850, 850, 850); CHECK(Hw(1) == 17 && gTscWhy == TSC_W_KILL, "AutoKill sticks");
    SetU("TsCap_AutoKill", 0);
    /* auto-kill not written => Pend stays, the module still does not act */
    SetU("TsCap_Pend", 1); gPutFail = 2;
    gTscPendPrev = 1; gTscKill = 0; TscKillWrite(); CHECK(GetU("TsCap_Pend") == 1 && gTscKill == 1, "pend kept when kill write fails");
    gPutFail = 0; SetU("TsCap_Pend", 0); SetU("TsCap_AutoKill", 0); SetU("TsCapMode", 2);

    /* 8. clean shutdown clears Pend; after a real FailSafe — not */
    Boot(1); Ticks(5, 850, 850, 850); PepFailSafe(FS_SYSSTATE); TscShutdown(); CHECK(GetU("TsCap_Pend") == 0, "clean shutdown");
    Boot(1); Ticks(5, 850, 850, 850); PepFailSafe(FS_TSENS); TscShutdown(); CHECK(GetU("TsCap_Pend") == 1, "fail-safe keeps pend");
    CHECK(Hw(0) == 13 && Hw(1) == 0 && Hw(2) == 0, "PepFailSafe safe indices");
    w = gWrN; Ticks(20, 600, 600, 600); CHECK(gWrN == w, "nothing written after fail-safe");
    SetU("TsCap_Pend", 0);

    /* 9. Pend is not written => no cap, attempts limited */
    Boot(1); gPutFail = 1; Ticks(60, 850, 850, 850);
    CHECK(Hw(1) == 17 && gTscWhy == TSC_W_PEND && gTscPendFail == TSC_PEND_TRIES, "pend fail => no cap");
    /* 9a. Assign works, flush does not: Pend does not remain in the hive, next boot without a false auto-kill */
    Boot(1); gPutFail = 3; Ticks(60, 850, 850, 850);
    CHECK(Hw(1) == 17 && GetU("TsCap_Pend") == 0 && gTscPendFail == TSC_PEND_TRIES, "hive pend undone (%d)", GetU("TsCap_Pend"));
    gPutFail = 0; Ticks(60, 600, 600, 600); CHECK(!gTscPendDirty, "undo reaches the disk");
    Boot(1); CHECK(GetU("TsCapMode") == 2 && gTscKill == 0, "no false auto-kill");
    /* 9b. and 0 is not written: retry when the registry came back (even if the domain is already cold) */
    gPutFail = 4; Ticks(3, 850, 850, 850); CHECK(GetU("TsCap_Pend") == 1 && gTscPendDirty, "dirty pend kept");
    gPutFail = 0; gTscPendFail = TSC_PEND_TRIES; Tick(600, 600, 600); CHECK(GetU("TsCap_Pend") == 0 && !gTscPendDirty, "undo retried");
    /* 9c. same via shutdown, even after a foreign FailSafe (there was no ceiling); and after a live disable */
    Boot(1); gPutFail = 4; Ticks(1, 850, 850, 850); PepFailSafe(FS_TSENS); gPutFail = 0; TscShutdown();
    CHECK(GetU("TsCap_Pend") == 0, "shutdown undoes dirty pend");
    Boot(1); gPutFail = 4; Ticks(3, 850, 850, 850); SetU("TsCapMode", 0); Ticks(6, 600, 600, 600); CHECK(gTscPendDirty, "still dirty");
    gPutFail = 0; Tick(600, 600, 600); CHECK(GetU("TsCap_Pend") == 0 && !gTscPendDirty, "undo after live off"); SetU("TsCapMode", 2);
    /* 9d. flush came back, domain hot => cap acts, Pend=1 (real) */
    Boot(1); gPutFail = 3; Ticks(5, 850, 850, 850); gPutFail = 0; Ticks(2, 850, 850, 850);
    CHECK(Hw(1) == 7 && GetU("TsCap_Pend") == 1 && gTscPend && !gTscPendDirty, "late pend works"); TscShutdown();
    CHECK(GetU("TsCap_Pend") == 0, "late pend cleared");

    /* 10. E2_TryIdx in progress => no capping */
    Boot(1); gTryPend = 4; Ticks(10, 850, 850, 850); CHECK(Hw(2) == 20 && gTscWhy == TSC_W_TRY, "try pending");

    /* 11. hole => safe index; ceiling does not grow meanwhile; exit via level 2 */
    Boot(1); Ticks(5, 600, 600, 600); Ticks(2, 600, TSC_NONE, 600);
    CHECK(Hw(0) == 16 && Hw(1) == 0 && Hw(2) == 20, "gold on safe index");
    Ticks(9, 600, 500, 600); CHECK(Hw(1) == 0, "held"); Tick(600, 500, 600); CHECK(Hw(1) == 7, "through level 2");
    TscShutdown();

    /* 12. hardware does not hold the request => FailSafe(FS_TSCAP) and auto-kill; a single mismatch — no */
    Boot(1); Ticks(5, 850, 850, 850); gReg[1][EPSS_PERF / 4] = 3; TscVerify(); CHECK(gFailSafe == 0 && gTscRbBad == 1, "one mismatch");
    Tick(850, 850, 850); CHECK(gTscRbRun[1] == 0, "run reset");
    gStuckHw = 1; gReg[1][EPSS_PERF / 4] = 17; Ticks(2, 850, 850, 850); CHECK(gFailSafe == 0, "two mismatches");
    Tick(850, 850, 850); CHECK(gFailSafe == FS_TSCAP && GetU("TsCapMode") == 0 && GetU("TsCap_AutoKill") == 1, "third => FS_TSCAP");
    SetU("TsCapMode", 1); SetU("TsCap_AutoKill", 0); SetU("TsCap_Pend", 0);
    Boot(1); gStuckHw = 1; Ticks(20, 850, 850, 850); CHECK(gFailSafe == 0 && gTscRbBad > 0, "mode 1 never fail-safes");
    SetU("TsCapMode", 2);

    /* 13. foreign write at this moment (gInFlight) => we do not judge */
    Boot(1); Ticks(5, 850, 850, 850); gInFlight = 1; gReg[1][EPSS_PERF / 4] = 3; for (d = 0; d < 10; d++) TscVerify();
    CHECK(gFailSafe == 0 && gTscRbSkip == 30, "in flight => skip %u", gTscRbSkip); gInFlight = 0; TscShutdown();

    /* 14. per-core: write and verify all cores of the domain */
    Boot(1); gDom[1].PerCore = TRUE; Ticks(3, 600, 850, 600);
    CHECK(gReg[1][EPSS_PERF / 4 + 2] == 7 && gTscRbBad == 0, "per-core");
    gReg[1][EPSS_PERF / 4 + 2] = 5; TscVerify(); CHECK(gTscRbBad == 1, "per-core mismatch seen");

    /* 15. garbage in the registry */
    SetU("TsCap_Pend", 0); SetU("TsCapMode", 0xDEADBEEF); Boot(1); Ticks(10, 900, 900, 900); CHECK(Hw(1) == 17 && gPutN == 0, "garbage mode");
    SetU("TsCapMode", 2); SetU("TsCapT1", 0xFFFFFFFF); SetU("TsCapT2", 75); Set("TsCapIdx1", REG_BINARY, bad1, 8);
    Boot(1); Tick(749, 749, 749); CHECK(Hw(1) == 17, "defaults: 74.9"); Tick(752, 752, 752); CHECK(Hw(1) == 9, "defaults: 75.2");

    /* 16. our ceilings do not weaken the old limiter and PepMaxIdx */
    TscShutdown(); SetU("TsCapT1", 750); SetU("TsCapT2", 800);
    Boot(1); gDom[1].Cap = 2; gDom[2].MaxIdx = 4; Ticks(3, 850, 850, 850);
    CHECK(Hw(0) == 10 && Hw(1) == 2 && Hw(2) == 4, "other caps win %u %u", Hw(1), Hw(2));

    /* 17. leftover A: first ceiling AFTER shutdown => no Pend=1, no ceiling, next boot without auto-kill */
    TscShutdown(); SetU("TsCap_Pend", 0);
    Boot(1); Ticks(5, 600, 600, 600); TscShutdown(); Ticks(5, 850, 850, 850);
    CHECK(gPend1N == 0 && GetU("TsCap_Pend") == 0 && Hw(1) == 17 && gTscWhy == TSC_W_SHUT, "first cap after shutdown %d why %u",
          gPend1N, gTscWhy);
    Boot(1); CHECK(GetU("TsCapMode") == 2 && gTscKill == 0, "no false auto-kill after shutdown");
    /* 17a. a ceiling in effect before shutdown stays (Pend cleared) */
    Ticks(3, 850, 850, 850); TscShutdown(); Ticks(3, 850, 850, 850);
    CHECK(Hw(1) == 7 && GetU("TsCap_Pend") == 0 && gPend1N == 1, "live cap survives shutdown");
    /* 18. leftover B: shutdown in the middle of the Pend=1 write in the tick => the tick itself returns 0 and sets no ceiling */
    Boot(1); gPutHook = TscShutdown; Tick(850, 850, 850);
    CHECK(gPend1N == 1 && GetU("TsCap_Pend") == 0 && Hw(1) == 17 && !gTscPend, "shutdown during the pend write (%d)", GetU("TsCap_Pend"));
    Ticks(3, 850, 850, 850); CHECK(gPend1N == 1 && Hw(1) == 17, "stays off");
    /* 18a. the tick set the first ceiling just before the flag => shutdown sees Pend and clears it */
    Boot(1); gHookX = &gTscShut; gHookFn = HotTick; TscShutdown();
    CHECK(gHookFn == NULL && gPend1N == 1 && GetU("TsCap_Pend") == 0, "flag first, then pend check (%d)", GetU("TsCap_Pend"));

    CHECK(gCapBeforePend == 0, "a cap was live while Pend=1 was being written (%d)", gCapBeforePend);
    printf("%d checks, %d failed\n", gChecks, gFail);
    return gFail ? 1 : 0;
}
