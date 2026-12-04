// SPDX-License-Identifier: MIT
/*
 * rpmhdrv.c -- host test of the module logic (../pipapep_rpmh.h): switch, Rpmh_Pend marker, auto-kill, one-shot, SEH,
 * shutdown (including the race with the timer, real threads). Includes THE SAME driver file with WDK stubs; the registry is
 * a table that survives "boot".
 *
 *   cc -std=gnu99 -O1 -g -Wall -Wno-unused-function -Wno-multichar -pthread -fsanitize=address,undefined -o /tmp/rpmhdrv pipapep/test/rpmhdrv.c && /tmp/rpmhdrv
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <setjmp.h>
#include <pthread.h>
#include <unistd.h>

typedef unsigned int ULONG, *PULONG;
typedef int LONG, NTSTATUS;
typedef long long LONG64, LONGLONG;
typedef unsigned long long ULONG64;
typedef unsigned char BOOLEAN, UCHAR;
typedef char CHAR;
typedef void VOID, *PVOID;
typedef const wchar_t *PCWSTR;
typedef int WDFKEY;
typedef struct { const wchar_t *s; } UNICODE_STRING;
typedef union { LONGLONG QuadPart; } LARGE_INTEGER, PHYSICAL_ADDRESS;
typedef struct { PHYSICAL_ADDRESS BaseAddress, NumberOfBytes; } *PPHYSICAL_MEMORY_RANGE, PMR;
#define _In_
#define _Inout_
#define TRUE 1
#define FALSE 0
#define C_ASSERT(e) _Static_assert(e, #e)
#define ARRAYSIZE(a) (sizeof(a) / sizeof((a)[0]))
#define NT_SUCCESS(s) ((s) >= 0)
#define DECLARE_CONST_UNICODE_STRING(v, x) const UNICODE_STRING v = { x }
#define PEP_NOT_TRIED ((NTSTATUS)0xFFFFFFFF)
#define REG_DWORD 4
#define POOL_FLAG_NON_PAGED 1
#define PAGE_READONLY 2
#define PAGE_NOCACHE 0x200
#define QC_EV_RPMH 15
#define EXCEPTION_EXECUTE_HANDLER 1
static jmp_buf gJb;
#define __try if (setjmp(gJb) == 0)
#define __except(x) else
#define GetExceptionCode() 0xC0000005u
#define InterlockedExchange(p, v) __atomic_exchange_n((p), (v), __ATOMIC_SEQ_CST)
#define InterlockedDecrement(p) __atomic_sub_fetch((p), 1, __ATOMIC_SEQ_CST)
#define InterlockedCompareExchange(p, a, b) __atomic_load_n((p), __ATOMIC_SEQ_CST)   /* in the module -- read only */
#define KernelMode 0
#define KeDelayExecutionThread(m, a, d) ((void)(d), gDelays++, usleep(1000))

/* ---- world ---- */
static struct { wchar_t n[32]; ULONG v; } gReg[16];          /* Parameters (survives boot) */
static ULONG gRegN;
static int gFlushFail, gMapFail, gRamHit, gSehAt, gSlow;     /* faults */
static int gMaps, gUnmaps, gReads, gPuts, gWrites, gPools, gProt;
static int gPendAtMap, gDelays;
static const wchar_t *gFailName;                             /* only this value is not written */
static volatile int gHold;                                   /* 1: stop in the Rpmh_Pend=1 write, 2: in the 5th MMIO read */
static volatile int gHeld;                                   /* stopped -- waits for gRpShut (or for gGo if gHold < 0) */
static volatile int gGo;
static void HoldHere(int where);
static LONG64 gNow, gDrvStart;                               /* 100 ns */
static volatile LONG gFlushNow, gClean, gNoMmio;
static unsigned char *gMem;

static ULONG *RegF(const wchar_t *n, int add)
{
    ULONG i;
    for (i = 0; i < gRegN; i++) if (wcscmp(gReg[i].n, n) == 0) return &gReg[i].v;
    if (!add || gRegN == ARRAYSIZE(gReg)) return NULL;
    wcscpy(gReg[gRegN].n, n);
    return &gReg[gRegN++].v;
}
static ULONG RegG(const wchar_t *n) { ULONG *p = RegF(n, 0); return p ? *p : 0; }
static void RegS(const wchar_t *n, ULONG v) { *RegF(n, 1) = v; }

static NTSTATUS WdfRegistryQueryULong(WDFKEY k, const UNICODE_STRING *n, ULONG *v)
{
    ULONG *p = RegF(n->s, 0);
    (void)k;
    if (!p) return (NTSTATUS)0xC0000034;
    *v = *p;
    return 0;
}
static NTSTATUS PepParamPutEx(PCWSTR n, ULONG t, const VOID *b, ULONG l, BOOLEAN pend)
{
    (void)t; (void)l; (void)pend;
    gWrites++;
    if (wcscmp(n, L"Rpmh_Pend") == 0 && *(const ULONG *)b == 1) HoldHere(1);
    if (gFlushFail || (gFailName && wcscmp(n, gFailName) == 0)) return (NTSTATUS)0xC000014D;             /* did not reach the disk */
    RegS(n, *(const ULONG *)b);
    return 0;
}
static NTSTATUS PepParamPut(PCWSTR n, ULONG t, const VOID *b, ULONG l) { return PepParamPutEx(n, t, b, l, FALSE); }
static VOID PutU(WDFKEY k, PCWSTR n, ULONG v) { (void)k; (void)n; (void)v; gPuts++; }
static VOID PutB(WDFKEY k, PCWSTR n, const VOID *b, ULONG l) { (void)k; (void)n; (void)b; (void)l; gPuts++; }
static VOID PcieRing(ULONG t, ULONG a, ULONG b, ULONG c) { (void)t; (void)a; (void)b; (void)c; }
static ULONG PepNowMs(VOID) { return (ULONG)(gNow / 10000); }
static ULONG64 KeQueryInterruptTime(VOID) { return (ULONG64)gNow; }
static LARGE_INTEGER KeQueryPerformanceCounter(LARGE_INTEGER *f)
{
    static LONG64 q;
    LARGE_INTEGER r;
    if (f) f->QuadPart = 19200000;
    q += gSlow ? 19200000 : 10;
    r.QuadPart = q;
    return r;
}
static VOID KeQuerySystemTimePrecise(LARGE_INTEGER *t) { t->QuadPart = 1 + gNow; }
static PPHYSICAL_MEMORY_RANGE MmGetPhysicalMemoryRanges(VOID)
{
    PPHYSICAL_MEMORY_RANGE r = calloc(3, sizeof(PMR));
    r[0].BaseAddress.QuadPart = gRamHit ? 0x80800000 : 0x80000000; r[0].NumberOfBytes.QuadPart = gRamHit ? 0x60001 : 0x600000;
    r[1].BaseAddress.QuadPart = 0x80880000; r[1].NumberOfBytes.QuadPart = 0x80000;      /* right after the region */
    return r;
}
#define ExFreePool free
static PVOID ExAllocatePool2(ULONG f, size_t n, ULONG t) { (void)f; (void)t; gPools++; return calloc(1, n); }
static PVOID MmMapIoSpaceEx(PHYSICAL_ADDRESS pa, size_t n, ULONG prot)
{
    if (pa.QuadPart != 0x80860000 || n != 0x20000) abort();
    gMaps++; gProt = (int)prot;
    gPendAtMap = (int)RegG(L"Rpmh_Pend");
    return gMapFail ? NULL : gMem;
}
static VOID MmUnmapIoSpace(PVOID p, size_t n) { (void)p; (void)n; gUnmaps++; }
static ULONG READ_REGISTER_ULONG(volatile ULONG *p)
{
    if (++gReads == gSehAt) longjmp(gJb, 1);
    if (gReads == 5) HoldHere(2);
    return *p;
}

#include "../pipapep_rpmh.h"
static void HoldHere(int where)
{
    if (gHold != where && gHold != -where) return;
    gHeld = 1;
    while (gHold > 0 ? __atomic_load_n(&gRpShut, __ATOMIC_SEQ_CST) == 0 : gGo == 0) usleep(100);
    if (gHold > 0) usleep(20000);                            /* RpShutdown is already waiting */
}
static void *TickThr(void *p) { (void)p; RpTick(); return NULL; }
static VOID PutQ(WDFKEY k, PCWSTR n, LONG64 v) { (void)k; (void)n; (void)v; gPuts++; }

static int gFail, gChecks;
#define CHECK(c) do { gChecks++; if (!(c)) { gFail++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

static void Boot0(int failAll, const wchar_t *failName)                                       /* new static variables, old registry */
{
    free(gRpOut); gRpOut = NULL;
    gRpMode = gRpKillPar = gRpPendPrev = gRpFails = gRpSeh = gRpUs = gRpRunMs = 0;
    gRpWhy = RP_WHY_OFF; gRpRc = RP_RC_NONE; gRpUtc = 0;
    gRpEver = gRpKillNow = gRpDone = gRpPend = FALSE;
    gRpPendSt = gRpClrSt = gRpKillSt = PEP_NOT_TRIED;
    gRpDirty = 0;
    gFlushNow = gClean = gNoMmio = 0;
    gRpShut = gRpBusy = 0;
    gHold = gHeld = gGo = gDelays = 0;
    gMapFail = gRamHit = gSehAt = gSlow = 0;
    gFlushFail = failAll; gFailName = failName;
    gMaps = gUnmaps = gReads = gPuts = gWrites = gPools = gProt = 0; gPendAtMap = -1;
    gNow = gDrvStart = 50000000;
    RpReadParameters(0);
    RpEntry();
}
static void Boot(void) { Boot0(0, NULL); }
static void Sec(int s) { while (s-- > 0) { gNow += 10000000; if (gNow / 10000000 % 5 == 0) RpReadLive(0); RpTick(); RpFlush(0); } }

int main(void)
{
    unsigned int k;

    alarm(30);                                               /* hung race = failure (SIGALRM), not an endless test */
    gMem = calloc(1, 0x20000);
    ((ULONG *)gMem)[0] = 1; ((ULONG *)gMem)[1] = 0x0C0330DB;
    ((ULONG *)gMem)[2] = 4; ((ULONG *)gMem)[3] = 1u << 16;   /* slv 4, ent 0, aux 0, cnt 1 */
    memcpy(gMem + 144, "smpa6", 5); ((ULONG *)gMem)[(144 + 16) / 4] = 0x40200;

    /* disabled (value absent / 0): nothing */
    Boot(); Sec(600); RpShutdown();
    CHECK(gMaps + gReads + gPuts + gWrites + gPools == 0 && gFlushNow == 0);
    RegS(L"RpmhMode", 0); Boot(); Sec(600); RpShutdown();
    CHECK(gMaps + gReads + gPuts + gWrites + gPools == 0 && gFlushNow == 0);

    /* 2 and garbage: refusal without mapping and without marker */
    for (k = 0; k < 3; k++) {
        static const ULONG bad[3] = { 2, 3, 0xFFFFFFFF };
        RegS(L"RpmhMode", bad[k]); Boot(); Sec(300);
        CHECK(gMaps + gReads + gWrites + gPools == 0 && gRpWhy == RP_WHY_MODE && gPuts > 0);
    }

    /* 1: not earlier than 120 s; marker on disk BEFORE map; RO|NOCACHE; once per boot; marker cleared after 60 s */
    RegS(L"RpmhMode", 1); Boot(); Sec(119);
    CHECK(gMaps == 0 && gRpWhy == RP_WHY_WAIT && gWrites == 0);
    Sec(2);
    CHECK(gMaps == 1 && gUnmaps == 1 && gPendAtMap == 1 && gProt == (PAGE_READONLY | PAGE_NOCACHE) && gRpRc == 0);
    CHECK(gRpOut->St.Total == 1 && gRpOut->Want[2].Usable == 1 && gRpOut->Want[2].Addr == 0x40200 && RegG(L"Rpmh_Pend") == 1);
    Sec(70);
    k = (unsigned)gPuts;
    CHECK(RegG(L"Rpmh_Pend") == 0 && gMaps == 1);
    Sec(600);
    CHECK(gMaps == 1 && (unsigned)gPuts == k);               /* nothing more is written to Device Parameters */

    /* 0 -> 1 live, right after the read -- clean shutdown: next boot without kill */
    RegS(L"RpmhMode", 0); Boot(); Sec(200); RegS(L"RpmhMode", 1); Sec(6);
    CHECK(gMaps == 1 && RegG(L"Rpmh_Pend") == 1);
    RpShutdown();
    CHECK(RegG(L"Rpmh_Pend") == 0);

    /* crash after the read (without shutdown) => auto-kill, module is off for this and following boots; cleared only by a human + boot */
    Boot(); Sec(125); CHECK(gMaps == 1 && RegG(L"Rpmh_Pend") == 1);
    Boot(); Sec(300);
    CHECK(gMaps == 0 && RegG(L"Rpmh_AutoKill") == 1 && RegG(L"Rpmh_Pend") == 0 && RegG(L"Rpmh_Fails") == 1 && gRpWhy == RP_WHY_KILL);
    RegS(L"Rpmh_AutoKill", 0); Sec(30); CHECK(gMaps == 0);   /* not in the same boot */
    RegS(L"Rpmh_AutoKill", 1); Boot(); Sec(300); CHECK(gMaps == 0 && gRpWhy == RP_WHY_KILL && RegG(L"Rpmh_Fails") == 1);
    RegS(L"Rpmh_AutoKill", 0); Boot(); Sec(200); CHECK(gMaps == 1 && RegG(L"Rpmh_Pend") == 0);

    /* kill not written at start => marker stays, retry by timer */
    RegS(L"Rpmh_Pend", 1); Boot();
    RegS(L"Rpmh_Pend", 1); RegS(L"Rpmh_AutoKill", 0);
    gRpKillSt = (NTSTATUS)0xC000014D; gFlushFail = 1; Sec(5); RpShutdown();
    CHECK(RegG(L"Rpmh_Pend") == 1 && RegG(L"Rpmh_AutoKill") == 0 && gMaps == 0);
    gFlushFail = 0; Sec(1);
    CHECK(RegG(L"Rpmh_AutoKill") == 1 && RegG(L"Rpmh_Pend") == 0);
    RegS(L"Rpmh_AutoKill", 0);

    /* marker not written to disk => no mapping */
    Boot(); gFlushFail = 1; Sec(300);
    CHECK(gMaps == 0 && gRpWhy == RP_WHY_PEND);
    gFlushFail = 0; Sec(1); CHECK(gMaps == 1); RpShutdown();

    /* RAM Windows; map = NULL; shutdown/sleep; time expired */
    Boot(); gRamHit = 1; Sec(125); CHECK(gMaps == 0 && gRpRc == RP_RC_RAM && gPools == 0); RpShutdown();
    Boot(); gMapFail = 1; Sec(125); CHECK(gRpRc == RP_RC_MAP && gUnmaps == 0 && gReads == 0); RpShutdown();
    Boot(); gNoMmio = 1; Sec(300); CHECK(gMaps == 0 && gWrites == 0);
    gNoMmio = 0; gClean = 1; Sec(300); CHECK(gMaps == 0 && gWrites == 0);
    Boot(); gSlow = 1; Sec(125); CHECK(gRpRc == RPDB_E_READ && gUnmaps == 1 && gReads == 0); RpShutdown();

    /* exception in the middle of a read => unmap, auto-kill at once */
    Boot(); gSehAt = 5; Sec(125);
    CHECK(gRpRc == RP_RC_SEH && gUnmaps == 1 && RegG(L"Rpmh_AutoKill") == 1 && RegG(L"Rpmh_Pend") == 0 && gRpSeh == 0xC0000005);
    Boot(); Sec(300); CHECK(gMaps == 0);

    /* RpKill: Rpmh_AutoKill not written => do not touch Rpmh_Pend (otherwise the next boot reads cmd-db again) */
    RegS(L"Rpmh_AutoKill", 0); RegS(L"Rpmh_Pend", 1); Boot0(1, NULL);          /* nothing is written */
    CHECK(gWrites == 2 && gRpClrSt == PEP_NOT_TRIED && RegG(L"Rpmh_Pend") == 1 && gRpKillNow);
    RpShutdown(); CHECK(RegG(L"Rpmh_Pend") == 1 && gWrites == 2);
    RegS(L"Rpmh_Pend", 1); Boot0(0, L"Rpmh_AutoKill");                          /* only AutoKill is not written */
    CHECK(RegG(L"Rpmh_AutoKill") == 0 && RegG(L"Rpmh_Pend") == 1);
    Sec(300); RpShutdown();
    CHECK(RegG(L"Rpmh_Pend") == 1 && gMaps == 0);
    Boot(); CHECK(RegG(L"Rpmh_AutoKill") == 1 && RegG(L"Rpmh_Pend") == 0);      /* kill repeated at the next start */
    RegS(L"Rpmh_AutoKill", 0); Boot0(0, L"Rpmh_AutoKill"); gSehAt = 5; Sec(125);   /* the same after SEH during operation */
    CHECK(gRpRc == RP_RC_SEH && RegG(L"Rpmh_AutoKill") == 0 && RegG(L"Rpmh_Pend") == 1);
    RpShutdown(); CHECK(gRpPend && RegG(L"Rpmh_Pend") == 1);  /* and a clean shutdown does not clear the marker */
    RegS(L"Rpmh_Pend", 0);

    /* shutdown before gClean=1: after RpShutdown the timer starts nothing */
    Boot(); Sec(118); RpShutdown(); gClean = 0; Sec(60);
    CHECK(gMaps == 0 && gReads == 0 && gWrites == 0 && gRpBusy == 0 && gDelays == 0);

    /* race: timer is in the marker write (1) / in the middle of a read (2), RpShutdown must wait and clear the marker AFTER */
    for (k = 1; k <= 2; k++) {
        pthread_t t;
        Boot(); Sec(119); gNow += 20000000; gHold = (int)k;
        pthread_create(&t, NULL, TickThr, NULL);
        while (!gHeld) usleep(100);
        RpShutdown();
        CHECK(gRpBusy == 0 && gDelays > 0 && RegG(L"Rpmh_Pend") == 0 && RegG(L"Rpmh_AutoKill") == 0);
        pthread_join(t, NULL);
        CHECK(gMaps == gUnmaps && gReads <= 36 && RegG(L"Rpmh_Pend") == 0 && gRpRc == RPDB_E_READ);
    }
    /* read hung: give up after 50 attempts, marker stays */
    {
        pthread_t t;
        Boot(); Sec(119); gNow += 20000000; gHold = -2;
        pthread_create(&t, NULL, TickThr, NULL);
        while (!gHeld) usleep(100);
        RpShutdown();
        CHECK(gDelays == 50 && RegG(L"Rpmh_Pend") == 1);
        gGo = 1;
        pthread_join(t, NULL);
        RegS(L"Rpmh_Pend", 0);
    }

    free(gRpOut); free(gMem);
    printf("%s: %d checks, %d failed\n", gFail ? "FAIL" : "OK", gChecks, gFail);
    return gFail != 0;
}
