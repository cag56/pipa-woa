// SPDX-License-Identifier: MIT
/*
 * pipapep_adsp.h -- 3.0.0.30, module 4 "ADSP rails": AOP QMP load_state adsp on/off and RPMh votes LCX/LMX (boot C of the sound plan,
 * the service pepif v2 for pipadsp in boot E). Included ONCE in pipapep.c after pipapep_epss.h. The pure logic is
 * pepadsp.h (host model test/adspsim.c, mutants test/adspmut.py). No new threads or timers: the pipapep timer (1 s, PASSIVE)
 * and the thread of the pepif caller; serialised by KMUTEX gAdMx.
 *
 * Build (compiler macros; key values are NOT in git):
 *   ADSP_WR_ALLOWED 0 (default, ordinary build) -- the module has NO write function (AdIoWr / WRITE_REGISTER_ULONG), no mapping
 *     PAGE_READWRITE, no mapping of the IPCC and no body of AdArm: all of it is under #if ADSP_WR_ALLOWED. PA_IO.Wr = NULL, so even a logic
 *     error with Live = 1 would give PA_E_IO and not a write. Modes 2 and 3 act as 1 / without pepif.
 *   ADSP_WR_ALLOWED 1 -- only a separate build after a review, with a key from outside: -DADSP_TEST_KEY (boot C, mode 2) and / or
 *     -DADSP_SVC_KEY=0x... (boot E, mode 3). A key that is not given is 0 => that write mode does not exist in the build (a build
 *     for boot C cannot become the pepif service). A build with 1 and no key at all does not compile (#error).
 *
 *   Services\pipapep\Parameters\AdspMode (REG_DWORD, default 0; read ONLY in DriverEntry -- the mode does not change at run time):
 *     0 -- off: no mapping, MMIO, pool or Adsp_* values; pepif is not offered.
 *     1 -- dry, once per boot, not before AD_DELAY_MS: maps ONLY for reading (cmd-db, MSGRAM, the RSC page; the IPCC is not
 *          mapped), lcx.lvl/lmx.lvl from cmd-db, DRV_ID, state of the QMP channel, state of TCS0, plan of the writes => Adsp_Dry.
 *     2 -- self test of boot C: dry as in 1; real actions ONLY if the build has ADSP_WR_ALLOWED 1 and ADSP_TEST_KEY != 0, AdspTestKey =
 *          ADSP_TEST_KEY (single use: the driver writes 0 with ZwFlushKey BEFORE the first action) and dry is clean: full QMP handshake, load_state
 *          on -> 10 s -> load_state off (C has no Pin / Hold, so off is always sent), vote top/top -> 10 s -> Drop (both
 *          rails to 0). Otherwise it acts as 1 (Adsp_Why 8 / 9 / 10).
 *     3 -- the service pepif v2 {5ceceab2-...} for pipadsp: offered only if the build has ADSP_WR_ALLOWED 1 and ADSP_SVC_KEY != 0 and
 *          AdspSvcKey = ADSP_SVC_KEY (single use as well); dry and the RW mapping happen at the first call.
 *     other -- refused (Adsp_Why = 4).
 *   AdspUpOk = 1 -- allow a channel whose state words are all UP already (no handshake). Default 0: such a channel = refusal.
 *   The driver writes: Adsp_Pend (marker), Adsp_AutoKill (1 => the module does nothing until a person sets 0), Adsp_Fails.
 *
 * Safety: Adsp_Pend = 1 with ZwFlushKey BEFORE the first mapping; 0 -- AD_CONFIRM_MS after dry, AD_PEND_WR_MS after the
 * last real write, or at a clean shutdown. A start with Adsp_Pend != 0 => Adsp_AutoKill = 1, Adsp_Fails + 1.
 * Arming (AdArm) without a marker on the disk is impossible: if it was already removed, it is set again before the key is erased; not written --
 * no action (Adsp_Why 5). The marker is the only protection against an SError / bus abort on ARM64: SEH (__try) does not catch them, it is a bugcheck.
 * An error latch (Err*) => AutoKill at once; AutoKill itself does NOT touch the hardware.
 * Release: Drop and load_state off are separate operations; the automatic release (both) only on D0Exit and FailSafe and only for clients without
 * Pin/Hold. IRP_MJ_SHUTDOWN does not touch the hardware. One risky module per boot: with RpmhMode != 0 or EpssMode != 0 this one waits.
 * Stop (gAdStop) is set only under gAdMx and stays until the reboot. Every decision TO ACT (dry, self test, removing the marker,
 * a pepif call) checks gAdStop under gAdMx; reading without the lock is allowed only to refuse (TRUE never becomes FALSE again).
 * Addresses: only the windows of pepadsp.h (whitelist PaWlOk). Only this module writes SEND_ID of the IPCC.
 *
 * 3.0.0.30: how pepif is reached. pipadsp finds the pipapep stack through
 *   IoGetDeviceInterfaces({5ceceab2-...}) and sends IRP_MN_QUERY_INTERFACE to its top (AdQueryInterface -- unchanged). The device
 *   interface is registered by AdDeviceAdd (PepEvtDeviceAdd, after WdfDeviceCreate) ONLY in the build of boot E (ADSP_WR_ALLOWED 1 and ADSP_SVC_KEY
 *   != 0; the default build and the build of boot C do not have this code -- cc -E) and ONLY with AdspMode 3, the right AdspSvcKey and no kill. Otherwise
 *   there is no interface => pipadsp: STATUS_NOT_FOUND => gate PEPIF, no action. Outside AdspMode 3 the module behaves as in 3.0.0.29.
 */
#ifndef PIPAPEP_ADSP_H
#define PIPAPEP_ADSP_H

#include "pepadsp.h"

#ifndef ADSP_WR_ALLOWED
#define ADSP_WR_ALLOWED  0               /* 1 -- only a separate build for boot C / E after a review */
#endif
/* Keys -- only from outside (-DADSP_TEST_KEY=0x... / -DADSP_SVC_KEY=0x...: a random number, not in git).
 * Not given => 0 => the build does not have that write mode. There are no default "known" keys any more (until .28: 'AS2C' / 'AS3E'). */
#ifndef ADSP_TEST_KEY
#define ADSP_TEST_KEY    0
#endif
#ifndef ADSP_SVC_KEY
#define ADSP_SVC_KEY     0
#endif
#if ADSP_WR_ALLOWED && (ADSP_TEST_KEY) == 0 && (ADSP_SVC_KEY) == 0
#error "ADSP_WR_ALLOWED 1 needs a random non-zero ADSP_TEST_KEY or ADSP_SVC_KEY passed from outside git"
#endif

#define AD_DELAY_MS      120000UL        /* dry -- not earlier than this, from DriverEntry */
#define AD_CONFIRM_MS    60000UL         /* after dry without real writes => Adsp_Pend = 0 */
#define AD_PEND_WR_MS    300000UL        /* after the last real write */
#define AD_HOLD_MS       10000UL         /* self test: on -> 10 s -> off; vote -> 10 s -> Drop */
#define AD_TAG           'dsAP'
#define AD_FS_POWER      (FS_D0EXIT | FS_SYSSTATE | FS_UNLOAD | FS_SPIN)

#define AD_W_OFF         1UL
#define AD_W_KILL        2UL
#define AD_W_WAIT        3UL
#define AD_W_MODE        4UL             /* unknown AdspMode */
#define AD_W_PEND        5UL             /* Adsp_Pend was not written to the disk */
#define AD_W_DRY         6UL             /* dry done; the result is Adsp_Dry */
#define AD_W_ONE         7UL             /* another risky module is active (RpmhMode / EpssMode) */
#define AD_W_NOWR        8UL             /* mode 2/3 without ADSP_WR_ALLOWED or without a key: dry only */
#define AD_W_DIRTY       9UL             /* dry is not clean: no real actions */
#define AD_W_KEY         10UL            /* the key could not be erased from the disk */
#define AD_W_MAP         11UL            /* mapping / pool / RAM */
#define AD_W_T_ON        12UL            /* self test: load_state on was sent, holding */
#define AD_W_T_VOTE      13UL            /* self test: vote top/top is set, holding */
#define AD_W_T_PASS      14UL            /* self test passed completely */
#define AD_W_ERR         15UL            /* error latch => AutoKill */
#define AD_W_SVC         16UL            /* the pepif service is armed */
#define AD_W_STOP        17UL            /* D0Exit / shutdown / FailSafe: no new actions until the reboot */

/* Contract pepif v2: the SAME text is in pipadsp/pipadsp_pepif.h. */
static const GUID GUID_PIPADSP_PEPIF = { 0x5ceceab2, 0xbfcb, 0x4dd7, { 0x90, 0x05, 0x4c, 0xd6, 0x1c, 0x20, 0x06, 0x93 } };
#define AD_PEPIF_VERSION 2
typedef struct _AD_PEPIF {
    USHORT Size;
    USHORT Version;
    PVOID Context;
    PINTERFACE_REFERENCE InterfaceReference;
    PINTERFACE_DEREFERENCE InterfaceDereference;
    NTSTATUS (*Vote)(PVOID Ctx, ULONG Client, ULONG Lcx, ULONG Lmx);
    NTSTATUS (*Drop)(PVOID Ctx, ULONG Client, ULONG Reason);
    NTSTATUS (*LoadState)(PVOID Ctx, ULONG Client, BOOLEAN On);
    NTSTATUS (*Pin)(PVOID Ctx, ULONG Client);
} AD_PEPIF;
C_ASSERT(sizeof(AD_PEPIF) == 64);

typedef struct _AD_SCR {                 /* temporary pool for RpDbScan */
    unsigned int Hdr[RPDB_HDR_BYTES / 4];
    RPDB_REC Rec[RPDB_REC_MAX];
} AD_SCR;

static ULONG    gAdMode = 0, gAdKeyT = 0, gAdKeyS = 0, gAdUpOk = 0, gAdKillPar = 0, gAdPendPrev = 0, gAdFails = 0;
static ULONG    gAdWhy = AD_W_OFF, gAdPhase = 0, gAdSeh = 0, gAdMapRc = 0, gAdDryMs = 0, gAdWrMs = 0, gAdHoldMs = 0;
static ULONG    gAdIfN[4], gAdIfLast = 0, gAdQiN = 0, gAdAutoN = 0;
static BOOLEAN  gAdEver = FALSE, gAdKillNow = FALSE, gAdDryDone = FALSE, gAdLive = FALSE, gAdPend = FALSE;
static BOOLEAN  gAdStop = FALSE, gAdDropped = FALSE, gAdMxOk = FALSE;
static NTSTATUS gAdPendSt = PEP_NOT_TRIED, gAdClrSt = PEP_NOT_TRIED, gAdKillSt = PEP_NOT_TRIED, gAdKeySt = PEP_NOT_TRIED;
static volatile LONG gAdDirty = 0;
static volatile ULONG *gAdMap[PA_W_N];   /* base of the window (offset 0); TCS and RSC are one page */
static PVOID    gAdPage[3];              /* MSGRAM, RSC, IPCC: what exactly is mapped (for the unmap) */
static PA_ST    gAdDry, gAd;
static KMUTEX   gAdMx;
static int      gAdCtx;                  /* Context of the interface */

/* 3.0.0.30: the build of boot E -- the only one with the device interface pepif (and the value Adsp_DiSt). */
#define AD_SVC_BUILD     (ADSP_WR_ALLOWED && (ADSP_SVC_KEY) != 0)
#if AD_SVC_BUILD
#define AD_DI_OTHER      ((NTSTATUS)0xE0300001L)  /* Adsp_DiSt: interface not made because another risky module is active (EpssMode / RpmhMode != 0); not an NTSTATUS of the system */
static NTSTATUS gAdDiSt = PEP_NOT_TRIED;  /* WdfDeviceCreateDeviceInterface {5ceceab2}; PEP_NOT_TRIED -- was not called */
#endif

static VOID AdTouch(VOID)
{
    gAdEver = TRUE;
    InterlockedExchange(&gAdDirty, 2);
    InterlockedExchange(&gFlushNow, 1);
}

static VOID AdSetWhy(_In_ ULONG Why)
{
    if (gAdWhy == Why) return;
    gAdWhy = Why;
    if (gAdEver || Why != AD_W_OFF) AdTouch();
}

static VOID AdLock(VOID)
{
    if (gAdMxOk) (VOID)KeWaitForSingleObject(&gAdMx, Executive, KernelMode, FALSE, NULL);
}

static VOID AdUnlock(VOID)
{
    if (gAdMxOk) (VOID)KeReleaseMutex(&gAdMx, FALSE);
}

/* Whether this build with these parameters can write at all (mode 2 -- the test key, mode 3 -- the service key). Build key 0 (not
 * given) => the branch of the mode does not exist: 0 (or nothing) in the registry never matches the key. */
static BOOLEAN AdCanWrite(VOID)
{
#if ADSP_WR_ALLOWED
#if (ADSP_TEST_KEY) != 0
    if (gAdMode == 2) return (BOOLEAN)(gAdKeyT == ADSP_TEST_KEY);
#endif
#if (ADSP_SVC_KEY) != 0
    if (gAdMode == 3) return (BOOLEAN)(gAdKeyS == ADSP_SVC_KEY);
#endif
#endif
    return FALSE;
}

/* ---------------- parameters, auto kill ---------------- */
static VOID AdReadParameters(_In_ WDFKEY Key)
{
    DECLARE_CONST_UNICODE_STRING(nMode, L"AdspMode");
    DECLARE_CONST_UNICODE_STRING(nKeyT, L"AdspTestKey");
    DECLARE_CONST_UNICODE_STRING(nKeyS, L"AdspSvcKey");
    DECLARE_CONST_UNICODE_STRING(nUp, L"AdspUpOk");
    DECLARE_CONST_UNICODE_STRING(nKill, L"Adsp_AutoKill");
    DECLARE_CONST_UNICODE_STRING(nPend, L"Adsp_Pend");
    DECLARE_CONST_UNICODE_STRING(nFails, L"Adsp_Fails");
    ULONG v = 0;

    if (NT_SUCCESS(WdfRegistryQueryULong(Key, &nPend, &v))) gAdPendPrev = v;
    if (gAdPendPrev != 0) {
        v = 0;
        if (NT_SUCCESS(WdfRegistryQueryULong(Key, &nFails, &v))) gAdFails = v;
    }
    v = 0;
    gAdMode = NT_SUCCESS(WdfRegistryQueryULong(Key, &nMode, &v)) ? v : 0UL;
    if (gAdMode == 0) return;                                /* off: nothing more is read */
    v = 0;
    gAdKillPar = NT_SUCCESS(WdfRegistryQueryULong(Key, &nKill, &v)) ? v : 0UL;
    v = 0;
    gAdKeyT = NT_SUCCESS(WdfRegistryQueryULong(Key, &nKeyT, &v)) ? v : 0UL;
    v = 0;
    gAdKeyS = NT_SUCCESS(WdfRegistryQueryULong(Key, &nKeyS, &v)) ? v : 0UL;
    v = 0;
    gAdUpOk = (NT_SUCCESS(WdfRegistryQueryULong(Key, &nUp, &v)) && v == 1) ? 1UL : 0UL;
}

/* Adsp_Pend is removed LAST and only once Adsp_AutoKill was written. Does not touch the hardware (pinned or not). */
static VOID AdKill(_In_ BOOLEAN Entry)
{
    ULONG z = 0, one = 1;

    if (gAdKillNow) return;
    gAdKillNow = TRUE;
    gAdWhy = (gAdWhy == AD_W_ERR) ? AD_W_ERR : AD_W_KILL;
    gAdFails++;
    (VOID)PepParamPutEx(L"Adsp_Fails", REG_DWORD, &gAdFails, sizeof(gAdFails), Entry);
    gAdKillSt = PepParamPutEx(L"Adsp_AutoKill", REG_DWORD, &one, sizeof(one), Entry);
    if (NT_SUCCESS(gAdKillSt)) {
        gAdClrSt = PepParamPutEx(L"Adsp_Pend", REG_DWORD, &z, sizeof(z), Entry);
        if (NT_SUCCESS(gAdClrSt)) gAdPend = FALSE;
    }
    AdTouch();
}

/* DriverEntry after EpsEntry: no MMIO. */
static VOID AdEntry(VOID)
{
    KeInitializeMutex(&gAdMx, 0);
    gAdMxOk = TRUE;
    if (gAdPendPrev != 0) AdKill(TRUE);
}

static VOID AdPendClear(VOID)
{
    ULONG z = 0;

    gAdClrSt = PepParamPut(L"Adsp_Pend", REG_DWORD, &z, sizeof(z));
    if (NT_SUCCESS(gAdClrSt)) gAdPend = FALSE;
}

/* ---------------- hardware access ---------------- */
/* __try here catches only what Windows raises as an exception (e.g. a translation fault with the mapping gone). A refusal of the bus itself
 * on ARM64 (SError / external abort: register closed by the XPU, domain off) is NOT caught by SEH -- it is a bugcheck; against it help
 * only the marker Adsp_Pend (=> AutoKill at the next boot) and the earlier dry read of the same addresses. */
static int AdIoRd(void *Ctx, unsigned int Win, unsigned int Off, unsigned int *Val)
{
    volatile ULONG *b = (Win < PA_W_N) ? gAdMap[Win] : NULL;

    UNREFERENCED_PARAMETER(Ctx);
    if (b == NULL) return 0;
    __try {
        *Val = READ_REGISTER_ULONG(b + Off / 4u);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        gAdSeh = (ULONG)GetExceptionCode();
        return 0;
    }
    return 1;
}

/* The ONLY place of a hardware write in the module. A build with ADSP_WR_ALLOWED 0 does not have this function (adspmut.py checks it: gcc -E).
 * A barrier even after PaWlOk: window mapped, instance Live, offset inside the window (cmd-db and RSC are never written). About __try -- above. */
#if ADSP_WR_ALLOWED
static int AdIoWr(void *Ctx, unsigned int Win, unsigned int Off, unsigned int Val)
{
    static const unsigned int span[PA_W_N] = { 0u, PA_MSGRAM_BYTES, 4u, PA_TCS_BYTES, 0u };
    volatile ULONG *b = (Win < PA_W_N) ? gAdMap[Win] : NULL;

    UNREFERENCED_PARAMETER(Ctx);
    if (b == NULL || !gAdLive) return 0;                     /* a dry mapping is read only; second barrier */
    if (Off >= span[Win] || (Off & 3u) != 0) return 0;       /* outside the window: the mapped page is wider than what may be written */
    gAdWrMs = PepNowMs();
    __try {
        WRITE_REGISTER_ULONG(b + Off / 4u, Val);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        gAdSeh = (ULONG)GetExceptionCode();
        return 0;
    }
    return 1;
}
#endif

static void AdIoWait(void *Ctx, unsigned int Us)
{
    LARGE_INTEGER d;

    UNREFERENCED_PARAMETER(Ctx);
    if (Us >= 1000u) {
        d.QuadPart = -10LL * (LONGLONG)Us;
        (VOID)KeDelayExecutionThread(KernelMode, FALSE, &d);
    } else {
        KeStallExecutionProcessor(Us);
    }
}

static unsigned int AdIoNow(void *Ctx)
{
    UNREFERENCED_PARAMETER(Ctx);
    return PepNowMs();
}

static const PA_IO gAdIo = { NULL, AdIoRd,
#if ADSP_WR_ALLOWED
    AdIoWr,
#else
    NULL,                                                    /* there is no write function: PaWr with Live = 1 would give PA_E_IO */
#endif
    AdIoWait, AdIoNow };

static VOID AdUnmap(VOID)
{
    ULONG i;

    for (i = 0; i < PA_W_N; i++) gAdMap[i] = NULL;
    for (i = 0; i < 3; i++) {
        if (gAdPage[i] != NULL) MmUnmapIoSpace(gAdPage[i], 0x1000);
        gAdPage[i] = NULL;
    }
}

/* The pages of MSGRAM and RSC (TCS0 is in the same page) -- for reading. Write (only a build with ADSP_WR_ALLOWED 1): the same pages
 * PAGE_READWRITE and the IPCC page. A build with 0 has no code for the RW mapping or the IPCC mapping, Write => refusal. */
static BOOLEAN AdMapPages(_In_ BOOLEAN Write)
{
    PHYSICAL_ADDRESS pa;
    ULONG prot = PAGE_READONLY | PAGE_NOCACHE;

#if ADSP_WR_ALLOWED
    if (Write) prot = PAGE_READWRITE | PAGE_NOCACHE;
#else
    if (Write) return FALSE;
#endif
    AdUnmap();
    pa.QuadPart = (LONGLONG)PA_MSGRAM_PHYS;
    gAdPage[0] = MmMapIoSpaceEx(pa, 0x1000, prot);
    pa.QuadPart = (LONGLONG)PA_RSC_PHYS;
    gAdPage[1] = MmMapIoSpaceEx(pa, 0x1000, prot);
#if ADSP_WR_ALLOWED
    if (Write) {
        pa.QuadPart = (LONGLONG)(PA_IPCC_SEND & ~0xFFFu);
        gAdPage[2] = MmMapIoSpaceEx(pa, 0x1000, prot);
    }
#endif
    if (gAdPage[0] == NULL || gAdPage[1] == NULL || (Write && gAdPage[2] == NULL)) {
        AdUnmap();
        return FALSE;
    }
    gAdMap[PA_W_MSGRAM] = (volatile ULONG *)gAdPage[0];
    gAdMap[PA_W_RSC] = (volatile ULONG *)gAdPage[1];
    gAdMap[PA_W_TCS] = (volatile ULONG *)((PUCHAR)gAdPage[1] + (PA_TCS_PHYS - PA_RSC_PHYS));
#if ADSP_WR_ALLOWED
    if (Write) gAdMap[PA_W_IPCC] = (volatile ULONG *)((PUCHAR)gAdPage[2] + (PA_IPCC_SEND & 0xFFFu));
#endif
    return TRUE;
}

/* ---------------- dry: marker, read mapping, cmd-db, plan ---------------- */
/* Under gAdMx. TRUE => dry done (result in gAdDry); FALSE => again next time, or kill. */
static BOOLEAN AdDry(VOID)
{
    PHYSICAL_ADDRESS pa;
    AD_SCR *scr;
    PVOID db;
    ULONG one = 1;

    if (gAdDryDone) return TRUE;
    gAdPend = TRUE;                                          /* even if the flush failed: the value may already be in the hive */
    gAdPendSt = PepParamPut(L"Adsp_Pend", REG_DWORD, &one, sizeof(one));
    if (!NT_SUCCESS(gAdPendSt)) {
        AdSetWhy(AD_W_PEND);
        return FALSE;
    }
    gAdDryDone = TRUE;                                       /* once per boot, however it ends */
    gAdDryMs = PepNowMs();
    PaInit(&gAdDry, &gAdIo, 0);
    gAdMapRc = RpRamCheck();                                 /* cmd-db is not in the RAM of Windows (pipapep_rpmh.h) */
    scr = (gAdMapRc == 0) ? (AD_SCR *)ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*scr), AD_TAG) : NULL;
    if (scr == NULL) {
        if (gAdMapRc == 0) gAdMapRc = RP_RC_POOL;
        AdSetWhy(AD_W_MAP);
        return TRUE;
    }
    pa.QuadPart = (LONGLONG)PA_CMDDB_PHYS;
    db = MmMapIoSpaceEx(pa, PA_CMDDB_BYTES, PAGE_READONLY | PAGE_NOCACHE);
    if (db == NULL || !AdMapPages(FALSE)) {
        if (db != NULL) MmUnmapIoSpace(db, PA_CMDDB_BYTES);
        ExFreePool(scr);
        gAdMapRc = RP_RC_MAP;
        AdSetWhy(AD_W_MAP);
        return TRUE;
    }
    gAdMap[PA_W_CMDDB] = (volatile ULONG *)db;
    (VOID)PaRailsScan(&gAdDry, scr->Hdr, scr->Rec);
    PaDryPlan(&gAdDry, gAdUpOk);
    gAdMap[PA_W_CMDDB] = NULL;
    MmUnmapIoSpace(db, PA_CMDDB_BYTES);
    ExFreePool(scr);
    AdUnmap();
    if (gAdSeh != 0) {                                       /* an exception while reading => auto kill at once (SEH does not catch an SError) */
        gAdWhy = AD_W_ERR;
        AdKill(FALSE);
        return TRUE;
    }
    AdSetWhy(AD_W_DRY);
    AdTouch();
    return TRUE;
}

/* Under gAdMx, after AdDry. The key is erased from the disk BEFORE the first write; RW mapping; a fresh Live instance.
 * A build with ADSP_WR_ALLOWED 0 has no body here: gAdLive never becomes TRUE. */
static BOOLEAN AdArm(VOID)
{
#if ADSP_WR_ALLOWED
    ULONG z = 0, one = 1;

    if (gAdLive) return TRUE;
    if (!AdCanWrite()) {
        AdSetWhy(AD_W_NOWR);
        return FALSE;
    }
    if (!gAdDryDone || gAdKillNow || !PaDryClean(&gAdDry.P, gAdUpOk)) {
        AdSetWhy(gAdKillNow ? gAdWhy : AD_W_DIRTY);
        return FALSE;
    }
    /* No write without the marker on the disk. Between dry and arming the tick may have removed Adsp_Pend (AD_CONFIRM_MS passed: sleep / D0 exit
     * in mode 2, a retry after a failure in mode 3) => set it again (PepParamPut = write + ZwFlushKey) BEFORE the key is erased. */
    if (!gAdPend) {
        gAdPend = TRUE;                                      /* even if the flush failed: the value may already be in the hive */
        gAdPendSt = PepParamPut(L"Adsp_Pend", REG_DWORD, &one, sizeof(one));
    }
    if (!gAdPend || !NT_SUCCESS(gAdPendSt)) {
        AdSetWhy(AD_W_PEND);
        return FALSE;
    }
    gAdKeySt = PepParamPut((gAdMode == 2) ? L"AdspTestKey" : L"AdspSvcKey", REG_DWORD, &z, sizeof(z));
    if (!NT_SUCCESS(gAdKeySt)) {
        AdSetWhy(AD_W_KEY);
        return FALSE;
    }
    gAdKeyT = gAdKeyS = 0;                                   /* single use: no second arming in this boot */
    if (!AdMapPages(TRUE)) {
        gAdMapRc = RP_RC_MAP;
        AdSetWhy(AD_W_MAP);
        return FALSE;
    }
    PaInit(&gAd, &gAdIo, 1);
    gAd.P.DbRc = gAdDry.P.DbRc;
    gAd.P.RAddr[0] = gAdDry.P.RAddr[0];
    gAd.P.RAddr[1] = gAdDry.P.RAddr[1];
    gAd.P.RCnt[0] = gAdDry.P.RCnt[0];
    gAd.P.RCnt[1] = gAdDry.P.RCnt[1];
    gAd.P.RTop[0] = gAdDry.P.RTop[0];
    gAd.P.RTop[1] = gAdDry.P.RTop[1];
    gAdLive = TRUE;
    (VOID)PaRscCheck(&gAd);
    AdTouch();
    return TRUE;
#else
    AdSetWhy(AD_W_NOWR);
    return FALSE;
#endif
}

/* After every Live action: error latch => AutoKill (no hardware access). */
static VOID AdAfter(VOID)
{
    if (gAdLive && (gAd.P.ErrAll != 0 || gAd.P.ErrQ != 0 || gAd.P.ErrT != 0) && !gAdKillNow) {
        gAdWhy = AD_W_ERR;
        AdKill(FALSE);
    }
    AdTouch();
}

static BOOLEAN AdOther(VOID)
{
    return (BOOLEAN)(gRpMode != 0 || gEpsMode != 0);
}

/* ---------------- stop ---------------- */
/* D0Exit (PASSIVE, BEFORE PepFailSafe(FS_D0EXIT)) and FailSafe from the tick: a latch until the reboot; automatic release once and only without Pin/Hold. */
static VOID AdD0Exit(VOID)
{
    if (gAdMode == 0) return;
    AdLock();
    gAdStop = TRUE;
    if (gAdLive && !gAdDropped) {
        gAdDropped = TRUE;
        gAdAutoN++;
        PaAutoDrop(&gAd);
        AdAfter();
    }
    AdUnlock();
}

/* IRP_MJ_SHUTDOWN (PASSIVE): does not touch the hardware. A clean shutdown is no reason for an auto kill. */
static VOID AdShutdown(VOID)
{
    if (gAdMode == 0 && !gAdPend) return;
    AdLock();
    gAdStop = TRUE;
    if (gAdPend && !gAdKillNow) AdPendClear();
    AdUnlock();
}

/* ---------------- pepif v2 (thread of pipadsp, PASSIVE) ---------------- */
static NTSTATUS AdIfRc(_In_ ULONG Fn, _In_ unsigned int r)
{
    gAdIfLast = (Fn << 8) | r;
    switch (r) {
    case PA_R_OK:
    case PA_R_KEPT: return STATUS_SUCCESS;
    case PA_R_ARG:  return STATUS_INVALID_PARAMETER;
    case PA_R_DB:   return STATUS_NOT_FOUND;
    case PA_R_PIN:  return STATUS_INVALID_DEVICE_STATE;
    default:        return STATUS_IO_DEVICE_ERROR;
    }
}

/* The lock is held. TRUE => gAd is armed and the action is allowed. */
static BOOLEAN AdIfReady(VOID)
{
    if (gAdMode != 3 || gAdKillPar != 0 || gAdKillNow || gAdStop || AdOther()) return FALSE;
    if (((ULONG)gFailSafe & ~AD_FS_POWER) != 0 || gClean != 0) return FALSE;
    if (!gAdDryDone && !AdDry()) return FALSE;
    return AdArm();
}

static NTSTATUS AdIfVote(PVOID Ctx, ULONG Client, ULONG Lcx, ULONG Lmx)
{
    NTSTATUS st = STATUS_DEVICE_NOT_READY;

    UNREFERENCED_PARAMETER(Ctx);
    if (KeGetCurrentIrql() != PASSIVE_LEVEL) return STATUS_ACCESS_DENIED;
    AdLock();
    gAdIfN[0]++;
    if (AdIfReady()) {
        st = AdIfRc(0, PaVote(&gAd, Client, Lcx, Lmx));
        AdAfter();
    }
    AdUnlock();
    return st;
}

static NTSTATUS AdIfDrop(PVOID Ctx, ULONG Client, ULONG Reason)
{
    NTSTATUS st = STATUS_DEVICE_NOT_READY;

    UNREFERENCED_PARAMETER(Ctx);
    if (KeGetCurrentIrql() != PASSIVE_LEVEL) return STATUS_ACCESS_DENIED;
    AdLock();
    gAdIfN[1]++;
    if (AdIfReady()) {
        st = AdIfRc(1, PaDrop(&gAd, Client, Reason));
        AdAfter();
    }
    AdUnlock();
    return st;
}

static NTSTATUS AdIfLoad(PVOID Ctx, ULONG Client, BOOLEAN On)
{
    NTSTATUS st = STATUS_DEVICE_NOT_READY;

    UNREFERENCED_PARAMETER(Ctx);
    if (KeGetCurrentIrql() != PASSIVE_LEVEL) return STATUS_ACCESS_DENIED;
    AdLock();
    gAdIfN[2]++;
    if (AdIfReady()) {
        st = AdIfRc(2, PaLoad(&gAd, Client, On ? 1u : 0u, gAdUpOk));
        AdAfter();
    }
    AdUnlock();
    return st;
}

/* Pin -- no hardware; accepted after the stop too (so that a D0Exit that already waits for the lock releases nothing). */
static NTSTATUS AdIfPin(PVOID Ctx, ULONG Client)
{
    NTSTATUS st = STATUS_DEVICE_NOT_READY;

    UNREFERENCED_PARAMETER(Ctx);
    if (KeGetCurrentIrql() != PASSIVE_LEVEL) return STATUS_ACCESS_DENIED;
    AdLock();
    gAdIfN[3]++;
    if (gAdMode == 3 && gAdLive) {
        st = AdIfRc(3, PaPin(&gAd, Client));
        AdTouch();
    }
    AdUnlock();
    return st;
}

static VOID AdIfRef(PVOID Ctx) { UNREFERENCED_PARAMETER(Ctx); }
static VOID AdIfDeref(PVOID Ctx) { UNREFERENCED_PARAMETER(Ctx); }

/* IRP_MN_QUERY_INTERFACE from QcQueryInterface (PASSIVE). TRUE => the GUID is ours and handled. Decided only by what was read in
 * DriverEntry: without mode 3, the permission of the build, the key, or with kill there is no interface (pipadsp => DSP_W_PEPIF, no start). */
static BOOLEAN AdQueryInterface(_In_ PIO_STACK_LOCATION S, _Out_ NTSTATUS *St)
{
    const GUID *g = S->Parameters.QueryInterface.InterfaceType;
    AD_PEPIF *itf = (AD_PEPIF *)S->Parameters.QueryInterface.Interface;

    *St = STATUS_NOT_SUPPORTED;
    if (gAdMode != 3 || g == NULL || !IsEqualGUID(g, &GUID_PIPADSP_PEPIF)) return FALSE;   /* not mode 3 => as .27 */
    gAdQiN++;
    if (!AdCanWrite() || gAdKillPar != 0 || gAdKillNow || gAdStop || itf == NULL ||
        S->Parameters.QueryInterface.Size != sizeof(AD_PEPIF) || S->Parameters.QueryInterface.Version != AD_PEPIF_VERSION) {
        return TRUE;                                         /* our GUID, but refused: not passed down the stack */
    }
    RtlZeroMemory(itf, sizeof(*itf));
    itf->Size = (USHORT)sizeof(*itf);
    itf->Version = AD_PEPIF_VERSION;
    itf->Context = &gAdCtx;
    itf->InterfaceReference = AdIfRef;
    itf->InterfaceDereference = AdIfDeref;
    itf->Vote = AdIfVote;
    itf->Drop = AdIfDrop;
    itf->LoadState = AdIfLoad;
    itf->Pin = AdIfPin;
    *St = STATUS_SUCCESS;
    AdSetWhy(AD_W_SVC);
    return TRUE;
}

/* 3.0.0.30: device interface pepif {5ceceab2} -- so that pipadsp finds this stack (IoGetDeviceInterfaces => QUERY_INTERFACE).
 * PepEvtDeviceAdd, AFTER WdfDeviceCreate (PASSIVE). Decided only by what was read in DriverEntry (the same conditions as in
 * AdQueryInterface except gAdStop, which cannot be set before DeviceAdd). KMDF itself enables the interface when the device starts and disables it on
 * removal. A failure is only the value Adsp_DiSt: DeviceAdd does not see it (the PEP must not stay without a device). Once per load.
 * Outside the build of boot E there is no body; outside AdspMode 3 the first line returns (no state, value or call). */
static VOID AdDeviceAdd(_In_ WDFDEVICE Dev)
{
#if AD_SVC_BUILD
    if (gAdMode != 3) return;
    if (gAdDiSt != PEP_NOT_TRIED) return;
    if (AdCanWrite() && gAdKillPar == 0 && !gAdKillNow) {
        if (AdOther()) gAdDiSt = AD_DI_OTHER;                /* EpssMode / RpmhMode != 0: pepif would refuse every call -- no interface */
        else gAdDiSt = WdfDeviceCreateDeviceInterface(Dev, &GUID_PIPADSP_PEPIF, NULL);
    }
    AdTouch();                                               /* mode 3: Adsp_* (and Adsp_DiSt) go to the disk even without calls of pipadsp */
#else
    UNREFERENCED_PARAMETER(Dev);
#endif
}

/* ---------------- self test of boot C (mode 2), one step per tick, under gAdMx ---------------- */
static VOID AdSelfTest(VOID)
{
    unsigned int r;

    switch (gAdPhase) {
    case 0:
        if (!AdArm()) {
            gAdPhase = 9;                                    /* dry only; the reason is in Adsp_Why */
            return;
        }
        r = PaLoad(&gAd, PA_CL_ADSP, 1u, gAdUpOk);
        gAdHoldMs = PepNowMs();
        gAdPhase = (r == PA_R_OK) ? 1UL : 8UL;
        if (r == PA_R_OK) AdSetWhy(AD_W_T_ON);
        break;
    case 1:
        if (PepNowMs() - gAdHoldMs < AD_HOLD_MS) return;
        r = PaLoad(&gAd, PA_CL_ADSP, 0u, gAdUpOk);           /* boot C without PAS: off is ALWAYS sent (there is no Pin / Hold here) */
        gAdPhase = (r == PA_R_OK && gAd.P.QLoad == 2u) ? 2UL : 8UL;
        break;
    case 2:
        r = PaVote(&gAd, PA_CL_ADSP, PA_LVL_TOP, PA_LVL_TOP);
        gAdHoldMs = PepNowMs();
        gAdPhase = (r == PA_R_OK) ? 3UL : 8UL;
        if (r == PA_R_OK) AdSetWhy(AD_W_T_VOTE);
        break;
    case 3:
        if (PepNowMs() - gAdHoldMs < AD_HOLD_MS) return;
        r = PaDrop(&gAd, PA_CL_ADSP, PA_DR_PREAUTH);
        gAdPhase = (r == PA_R_OK) ? 4UL : 8UL;
        if (r == PA_R_OK) AdSetWhy(AD_W_T_PASS);
        break;
    default:
        return;
    }
    AdAfter();
    if (gAdPhase == 8 && !gAdKillNow) {                      /* a refusal without a latch (should not happen) */
        gAdWhy = AD_W_ERR;
        AdKill(FALSE);
    }
}

/* Late READS after a COMPL time-out (+1, +10, +60 s): only PaRd (STATUS, CMD_STATUS, IRQ_STATUS), no write; they work
 * after kill / latch too (for diagnostics) but not during sleep / shutdown (gClean / gNoMmio). Locked like the rest of the tick. */
static VOID AdLate(VOID)
{
    if (!gAdLive || gAd.P.TLateOn == 0 || gAd.P.TLateN >= PA_LATE_N) return;
    if (gClean != 0 || gNoMmio != 0) return;
    if (!PaLateDue(&gAd)) return;
    AdLock();
    if (gClean == 0 && gNoMmio == 0 && PaLate(&gAd) != 0) AdTouch();
    AdUnlock();
}

/* Whether it is time to remove the marker. Final only under gAdMx and with a time read under the lock: gAdWrMs is changed by the pepif thread / D0Exit,
 * and "Now taken before the lock minus a newer gAdWrMs" would be a huge unsigned number, that is a false "due". */
static BOOLEAN AdPendDue(_In_ ULONG Now)
{
    if (!gAdLive) return (BOOLEAN)(Now - gAdDryMs >= AD_CONFIRM_MS);
    return (BOOLEAN)(gAdWrMs != 0 && Now - gAdWrMs >= AD_PEND_WR_MS);
}

/* PepEvtTimer after RpTick (PASSIVE). AdspMode = 0 => returns at once. */
static VOID AdTick(VOID)
{
    ULONG one = 1, now;

    AdLate();                                                /* reads only; before the kill branch, because that one returns */
    if (gAdKillNow) {                                        /* kill is not on the disk => try again; the marker stays */
        if (!NT_SUCCESS(gAdKillSt)) {
            gAdKillSt = PepParamPut(L"Adsp_AutoKill", REG_DWORD, &one, sizeof(one));
            if (NT_SUCCESS(gAdKillSt)) {
                AdPendClear();
                AdTouch();
            }
        }
        return;
    }
    if (gAdMode == 0) return;
    now = PepNowMs();
    if (gAdPend && gAdDryDone && AdPendDue(now)) {           /* without the lock -- only a hint whether to take the lock */
        AdLock();                                            /* the decision is made under the lock: a stop and a fresh write are visible only here */
        if (!gAdStop && gAdPend && !gAdKillNow && AdPendDue(PepNowMs())) AdPendClear();   /* failure => again at the next tick */
        AdUnlock();
        if (!gAdPend) AdTouch();
    }
    if (gAdMode > 3) {
        AdSetWhy(AD_W_MODE);
        return;
    }
    if (gAdKillPar != 0) {
        AdSetWhy(AD_W_KILL);
        return;
    }
    if (gAdStop) {                                           /* without the lock: only a refusal (TRUE never becomes FALSE); the actions below are under the lock */
        AdSetWhy(AD_W_STOP);
        return;
    }
    if (((ULONG)gFailSafe & ~AD_FS_POWER) != 0) {            /* FailSafe happened at some IRQL; release here, PASSIVE */
        AdD0Exit();
        AdSetWhy(AD_W_STOP);
        return;
    }
    if (gClean != 0 || gNoMmio != 0) return;                 /* sleep / shutdown: no MMIO from the tick */
    if (AdOther()) {
        AdSetWhy(AD_W_ONE);
        return;
    }
    if (!gAdDryDone) {
        if (gAdMode == 3) return;                            /* service: dry at the first pepif call */
        if ((LONG64)KeQueryInterruptTime() - gDrvStart < (LONG64)AD_DELAY_MS * 10000) {
            AdSetWhy(AD_W_WAIT);
            return;
        }
        AdLock();
        if (!gAdStop) (VOID)AdDry();
        AdUnlock();
        return;
    }
    if (gAdMode != 2 || gAdPhase >= 4) return;
    AdLock();
    if (!gAdStop) AdSelfTest();
    AdUnlock();
}

/* PepFlushLocked (PASSIVE). The module was never switched on and there was no kill => no value at all. */
static VOID AdFlush(_In_ WDFKEY Key)
{
    if (!gAdEver || InterlockedCompareExchange(&gAdDirty, 0, 0) <= 0) return;
    InterlockedDecrement(&gAdDirty);
    PutU(Key, L"Adsp_Mode", gAdMode);
    PutU(Key, L"Adsp_Why", gAdWhy);
    PutU(Key, L"Adsp_Phase", gAdPhase);
    PutU(Key, L"Adsp_WrAllowed", (ULONG)ADSP_WR_ALLOWED);
    PutU(Key, L"Adsp_Live", (ULONG)gAdLive);
    PutU(Key, L"Adsp_MapRc", gAdMapRc);
    PutU(Key, L"Adsp_Seh", gAdSeh);
    PutU(Key, L"Adsp_Stop", (ULONG)gAdStop | ((ULONG)gAdDropped << 1) | (gAdAutoN << 8));
    PutU(Key, L"Adsp_PendPrev", gAdPendPrev);
    PutU(Key, L"Adsp_PendSt", (ULONG)gAdPendSt);
    PutU(Key, L"Adsp_PendNow", (ULONG)gAdPend);
    PutU(Key, L"Adsp_ClrSt", (ULONG)gAdClrSt);
    PutU(Key, L"Adsp_KillNow", (ULONG)gAdKillNow);
    PutU(Key, L"Adsp_KillSt", (ULONG)gAdKillSt);
    PutU(Key, L"Adsp_KeySt", (ULONG)gAdKeySt);
    PutU(Key, L"Adsp_IfLast", gAdIfLast);
    PutB(Key, L"Adsp_IfN", gAdIfN, sizeof(gAdIfN));
    PutU(Key, L"Adsp_QiN", gAdQiN);
#if AD_SVC_BUILD
    if (gAdMode == 3) PutU(Key, L"Adsp_DiSt", (ULONG)gAdDiSt);       /* 3.0.0.30: only build E and only mode 3 */
#endif
    if (gAdDryDone) PutB(Key, L"Adsp_Dry", &gAdDry.P, sizeof(gAdDry.P));
    if (gAdLive) PutB(Key, L"Adsp_St", &gAd.P, sizeof(gAd.P));
}

#endif /* PIPAPEP_ADSP_H */
