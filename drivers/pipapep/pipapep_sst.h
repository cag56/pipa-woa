// SPDX-License-Identifier: MIT
/*
 * pipapep_sst.h -- 3.0.0.34, модулі сну M1 «SlpStats» і M2 «SlpQuiet» (NOTES §10.34; plans/sleep-m1-20261217.md).
 * Включається ОДИН раз у pipapep.c після pipapep_bcm.h. Чиста логіка -- pepsst.h (хост-тести test/sstsim.c, test/sstguard.py).
 * Нових потоків/таймерів/DDI немає: усе -- у таймері pipapep (PASSIVE). Сповіщення ядра (0x18, 0x27, 0x28) лише ставлять
 * прапорці gSlg (Interlocked), без MMIO і реєстру.
 *
 *   Services\pipapep\Parameters (читаються ЛИШЕ в DriverEntry; INF нічого з цього не ставить):
 *     SlpStats   лише 1 вмикає M1: rpmh sleep stats AOP @0x0C3F0000 (READONLY-відображення 0x400 Б, читаються лише +0x04,
 *                +0x1C, +0x48..+0xA7). Знімки: база (>= SST_DELAY_MS від DriverEntry), вхід/вихід low-power epoch (перший
 *                тік після 0x18), періодично поза epoch. ЖОДНОГО запису в залізо.
 *     SlpQuiet   лише 1 вмикає M2: у epoch і коли жоден модуль керування не активний -- тік 30 с, без PepFlush.
 *     Sst_AutoKill (пише драйвер) -- 1 => M1 нічого не читає, доки людина не поставить 0.
 *   Sst_Pend=1 (ZwFlushKey) ДО першого MMIO; 3.0.0.35: знімається ЛИШЕ після першої вдалої пари IN/OUT (читання в epoch
 *   теж пройшло). Старт з Sst_Pend != 0 => Sst_AutoKill=1 (бут із M1 упав на читанні, у т.ч. в стандбаї).
 *
 * Вимкнути: reg add HKLM\SYSTEM\CurrentControlSet\Services\pipapep\Parameters /v SlpStats /t REG_DWORD /d 0 /f
 *           reg add HKLM\SYSTEM\CurrentControlSet\Services\pipapep\Parameters /v SlpQuiet /t REG_DWORD /d 0 /f
 */
#ifndef PIPAPEP_SST_H
#define PIPAPEP_SST_H

#define SST_DELAY_MS     60000UL         /* база -- не раніше, від DriverEntry */
#define SST_LAST_TICKS   60UL            /* періодичний знімок поза epoch (тіків) */

#define SST_W_OFF        1UL
#define SST_W_KILL       2UL
#define SST_W_WAIT       3UL
#define SST_W_PEND       5UL             /* Sst_Pend не записався: MMIO немає */
#define SST_W_OK         6UL             /* знімок валідний */
#define SST_W_MAP        11UL            /* MmMapIoSpaceEx = NULL */
#define SST_W_RAM        12UL            /* діапазон у RAM Windows => не читаємо ніколи */
#define SST_W_RD         13UL            /* читання не вдалося (білий список / розмір) */
#define SST_W_INVAL      14UL            /* типи записів не друковані ASCII (розкладка не та) */
#define SST_W_ERR        15UL            /* виняток під час читання => AutoKill */

static ULONG    gSstWhy = SST_W_OFF, gSstSeh = 0, gSstMapRc = 0, gSstKillPar = 0, gSstPendPrev = 0, gSstFails = 0;
static ULONG    gSstN = 0, gSstEpN = 0, gSstEpMiss = 0, gSstBaseMs = 0, gSstLastTick = 0, gSstInOk = 0, gSstRamRc = 0;
static BOOLEAN  gSstKillNow = FALSE, gSstBaseDone = FALSE, gSstPend = FALSE, gSstRamDone = FALSE;
static NTSTATUS gSstPendSt = PEP_NOT_TRIED, gSstClrSt = PEP_NOT_TRIED, gSstKillSt = PEP_NOT_TRIED;
static volatile LONG gSstDirty = 0;
static SST_SNAP  gSstBase, gSstIn, gSstOut, gSstLast;
static SST_DELTA gSstD, gSstSum;
static ULONG    gSlqBusy = 0, gSlqBusyEp = 0xFFFFFFFFUL, gSlqBusyOr = 0, gSlqQuietN = 0, gSlqNormN = 0;

/* Позначити журнал брудним. gFlushNow -- лише поза epoch (у стандбаї M1 сам флаш не провокує). */
static VOID SstTouch(VOID)
{
    InterlockedExchange(&gSstDirty, 2);
    if (gSlg.Epoch == 0 && gSlg.Sys == 0) InterlockedExchange(&gFlushNow, 1);
}

static VOID SstSetWhy(_In_ ULONG Why)
{
    if (gSstWhy == Why) return;
    gSstWhy = Why;
    SstTouch();
}

/* ---------------- параметри (DriverEntry, PepReadParameters) ---------------- */
static VOID SlgReadParameters(_In_ WDFKEY Key)
{
    DECLARE_CONST_UNICODE_STRING(nS, L"SlpStats");
    DECLARE_CONST_UNICODE_STRING(nQ, L"SlpQuiet");
    DECLARE_CONST_UNICODE_STRING(nKill, L"Sst_AutoKill");
    DECLARE_CONST_UNICODE_STRING(nPend, L"Sst_Pend");
    DECLARE_CONST_UNICODE_STRING(nFails, L"Sst_Fails");
    ULONG s = 0xFFFFFFFFUL, q = 0xFFFFFFFFUL, v = 0;

    if (NT_SUCCESS(WdfRegistryQueryULong(Key, &nS, &v))) s = v;
    v = 0;
    if (NT_SUCCESS(WdfRegistryQueryULong(Key, &nQ, &v))) q = v;
    SlgInit(&gSlg, s, q);
    if (!gSlg.SstOn) return;                                 /* M1 вимкнено: більше НІЧОГО не читаємо */
    v = 0;
    gSstKillPar = NT_SUCCESS(WdfRegistryQueryULong(Key, &nKill, &v)) ? v : 0UL;
    v = 0;
    if (NT_SUCCESS(WdfRegistryQueryULong(Key, &nPend, &v))) gSstPendPrev = v;
    v = 0;
    if (NT_SUCCESS(WdfRegistryQueryULong(Key, &nFails, &v))) gSstFails = v;
}

/* Sst_Pend знімаємо ОСТАННІМ і лише коли Sst_AutoKill записався. Заліза не чіпає. */
static VOID SstKill(_In_ BOOLEAN Entry)
{
    ULONG z = 0, one = 1;

    if (!gSlg.SstOn || gSstKillNow) return;
    gSstKillNow = TRUE;
    gSstWhy = (gSstWhy == SST_W_ERR) ? SST_W_ERR : SST_W_KILL;
    gSstFails++;
    (VOID)PepParamPutEx(L"Sst_Fails", REG_DWORD, &gSstFails, sizeof(gSstFails), Entry);
    gSstKillSt = PepParamPutEx(L"Sst_AutoKill", REG_DWORD, &one, sizeof(one), Entry);
    if (NT_SUCCESS(gSstKillSt)) {
        gSstClrSt = PepParamPutEx(L"Sst_Pend", REG_DWORD, &z, sizeof(z), Entry);
        if (NT_SUCCESS(gSstClrSt)) gSstPend = FALSE;
    }
    SstTouch();
}

/* DriverEntry після BcmEntry: без MMIO. */
static VOID SlgEntry(VOID)
{
    if (!gSlg.SstOn) return;
    if (gSstPendPrev != 0) SstKill(TRUE);
}

static VOID SstPendSet(VOID)
{
    ULONG one = 1;

    gSstPend = TRUE;
    gSstPendSt = PepParamPut(L"Sst_Pend", REG_DWORD, &one, sizeof(one));
}

static VOID SstPendClear(VOID)
{
    ULONG z = 0;

    gSstClrSt = PepParamPut(L"Sst_Pend", REG_DWORD, &z, sizeof(z));
    if (NT_SUCCESS(gSstClrSt)) gSstPend = FALSE;
    SstTouch();
}

/* 0 -- діапазон SST не належить RAM Windows. */
static ULONG SstRamCheck(VOID)
{
    PPHYSICAL_MEMORY_RANGE r = MmGetPhysicalMemoryRanges();
    ULONG i, rc = 0;

    if (r == NULL) return RP_RC_NOMAP;
    for (i = 0; r[i].BaseAddress.QuadPart != 0 || r[i].NumberOfBytes.QuadPart != 0; i++) {
        ULONG64 b = (ULONG64)r[i].BaseAddress.QuadPart, e = b + (ULONG64)r[i].NumberOfBytes.QuadPart;
        if (b < (ULONG64)SST_PHYS + SST_MAP_BYTES && (ULONG64)SST_PHYS < e) rc = RP_RC_RAM;
    }
    ExFreePool(r);
    return rc;
}

/* ---------------- доступ до заліза: ЛИШЕ читання ---------------- */
/* __try ловить лише помилку трансляції; SError / external abort ARM64 -- bugcheck, від нього лише маркер Sst_Pend. */
static int SstIoRd(void *Ctx, sst_u Off, sst_u *Val)
{
    volatile ULONG *b = (volatile ULONG *)Ctx;

    if (b == NULL || Off >= SST_MAP_BYTES || !SstWlOk(Off)) return 0;   /* білий список удруге */
    __try {
        *Val = (sst_u)READ_REGISTER_ULONG(b + Off / 4u);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        gSstSeh = (ULONG)GetExceptionCode();
        return 0;
    }
    return 1;
}

/* Один знімок: READONLY-відображення -> 26 читань -> зняти відображення. PASSIVE (таймер). */
static BOOLEAN SstSnap(_Out_ SST_SNAP *S)
{
    PHYSICAL_ADDRESS pa;
    LARGE_INTEGER f, t;
    volatile ULONG *m;
    sst_u ok;

    RtlZeroMemory(S, sizeof(*S));
    if (!gSstRamDone) {
        gSstRamDone = TRUE;
        gSstRamRc = SstRamCheck();
    }
    if (gSstRamRc != 0) {
        SstSetWhy(SST_W_RAM);
        return FALSE;
    }
    pa.QuadPart = (LONGLONG)SST_PHYS;
    m = (volatile ULONG *)MmMapIoSpaceEx(pa, SST_MAP_BYTES, PAGE_READONLY | PAGE_NOCACHE);
    if (m == NULL) {
        gSstMapRc = RP_RC_MAP;
        SstSetWhy(SST_W_MAP);
        return FALSE;
    }
    t = KeQueryPerformanceCounter(&f);
    ok = SstRead(S, SstIoRd, (void *)m, (sst_q)t.QuadPart, (sst_q)f.QuadPart);
    MmUnmapIoSpace((PVOID)m, SST_MAP_BYTES);
    gSstN++;
    if (gSstSeh != 0) {                                      /* виняток під час читання => авто-kill одразу */
        gSstWhy = SST_W_ERR;
        SstKill(FALSE);
        return FALSE;
    }
    SstSetWhy(!ok ? SST_W_RD : S->Valid ? SST_W_OK : SST_W_INVAL);
    SstTouch();
    return (BOOLEAN)(ok != 0);
}

/* ---------------- тік M1 (PepEvtTimer, PASSIVE, після BcmTick) ---------------- */
static VOID SstTick(VOID)
{
    ULONG one = 1, now, act, epoch, ok;

    if (!gSlg.SstOn) return;
    if (gSstKillNow) {                                       /* kill не на диску => повторюємо */
        if (!NT_SUCCESS(gSstKillSt)) {
            gSstKillSt = PepParamPut(L"Sst_AutoKill", REG_DWORD, &one, sizeof(one));
            if (NT_SUCCESS(gSstKillSt)) SstPendClear();
        }
        return;
    }
    if (gSstKillPar != 0) {
        SstSetWhy(SST_W_KILL);
        return;
    }
    if (gClean != 0 || gNoMmio != 0 || gSlg.Sys != 0) return;   /* сон / вимкнення: жодного MMIO */
    now = PepNowMs();
    epoch = (ULONG)gSlg.Epoch;
    act = SstWhat(gSstBaseDone, (LONG64)KeQueryInterruptTime() - gDrvStart >= (LONG64)SST_DELAY_MS * 10000, epoch,
                  (sst_u)gSlg.WantIn, (sst_u)gSlg.WantOut, gTick - gSstLastTick, SST_LAST_TICKS);
    switch (act) {
    case SST_A_BASE:
        SstPendSet();                                        /* жодного MMIO без маркера на диску */
        if (!NT_SUCCESS(gSstPendSt)) {
            SstSetWhy(SST_W_PEND);
            return;
        }
        gSstBaseDone = TRUE;                                 /* раз на бут, хай чим скінчиться */
        gSstBaseMs = now;
        gSstLastTick = gTick;
        if (SstSnap(&gSstBase)) gSstLast = gSstBase;
        break;
    case SST_A_IN:
        InterlockedExchange(&gSlg.WantIn, 0);
        gSstInOk = SstSnap(&gSstIn) ? 1UL : 0UL;
        break;
    case SST_A_OUT:
        InterlockedExchange(&gSlg.WantOut, 0);
        ok = SstSnap(&gSstOut) ? 1UL : 0UL;
        if (ok) {
            if (gSstInOk) {
                SstDelta(&gSstIn, &gSstOut, &gSstD, &gSstSum);
                gSstEpN++;
            } else {
                gSstEpMiss++;
            }
            gSstLast = gSstOut;
            gSstLastTick = gTick;
        }
        /* 3.0.0.35: маркер -- лише після першої вдалої пари IN/OUT (поза epoch за визначенням OUT) */
        if (SstPendClearOk((sst_u)gSstPend, act, gSstInOk, ok) && !gSstKillNow) SstPendClear();
        gSstInOk = 0;
        break;
    case SST_A_LAST:
        gSstLastTick = gTick;
        (VOID)SstSnap(&gSstLast);
        break;
    default:
        if (!gSstBaseDone) SstSetWhy(SST_W_WAIT);
        break;
    }
}

/* ---------------- M2: чи тихий цей тік (кінець PepEvtTimer) ---------------- */
/* TRUE => PepEvtTimer НЕ флашить і переозброюється на SLQ_TICK_MS. Будь-який «зайнятий» біт => FALSE (звичайний тік). */
static BOOLEAN SlqQuiet(VOID)
{
    ULONG b = 0;

    if (!gSlg.SlqOn) return FALSE;
    if (gSlg.Epoch == 0) b |= SLQ_B_NOEPOCH;
    if (gSlg.Sys != 0) b |= SLQ_B_SYS;
    if (gE2On != 0) b |= SLQ_B_E2;
    if (gFailSafe != 0 && gWroteMask != 0 && gRestoreRetry < PEP_RESTORE_RETRY) b |= SLQ_B_FAILSAFE;
    if (gEpsMode != 0) b |= SLQ_B_EPSS;
    if (gTscMode != 0) b |= SLQ_B_TSCAP;
    if (gRpMode != 0) b |= SLQ_B_RPMH;
    if (gAdMode != 0) b |= SLQ_B_ADSP;
    if (gBcm.On && gBcmMode == 2) b |= SLQ_B_BCMWR;
    if (gSe6NoGate == 1 && gSe6On != 0) b |= SLQ_B_SE6KEEP;
    if (!gHwDone) b |= SLQ_B_HWWAIT;
    if (gEarlyFlush && gEfOkMs == 0xFFFFFFFFUL) b |= SLQ_B_EARLYFL;
    if (gSe6TriesPend != 0 && gSe6Durable == 0) b |= SLQ_B_SE6DUR;
    if (gClean != 0) b |= SLQ_B_CLEAN;
    if (InterlockedCompareExchange(&gFlushNow, 0, 0) != 0) b |= SLQ_B_FLUSHNOW;
    gSlqBusy = b;
    if (gSlg.Epoch != 0) {                                   /* для журналу: що заважало саме в стандбаї */
        gSlqBusyEp = b;
        gSlqBusyOr |= b;
    }
    if (SlqPeriod(1u, b, PEP_TICK_MS) != SLQ_TICK_MS) {
        if (gSlg.Epoch != 0) gSlqNormN++;
        return FALSE;
    }
    gSlqQuietN++;
    return TRUE;
}

/* ---------------- журнал (PepFlushLocked, PASSIVE) -- лише поза epoch / системним станом ---------------- */
static VOID SlgFlush(_In_ WDFKEY Key)
{
    if (!gSlg.On || gSlg.Epoch != 0 || gSlg.Sys != 0) return;
    if (InterlockedCompareExchange(&gSstDirty, 0, 0) <= 0 && (gTick % 10) != 0) return;
    if (InterlockedCompareExchange(&gSstDirty, 0, 0) > 0) InterlockedDecrement(&gSstDirty);
    PutU(Key, L"Slg_Raw", (gSlg.SstRaw & 0xFFFFUL) | ((ULONG)gSlg.SlqRaw << 16));
    PutU(Key, L"Slg_EpochN", (ULONG)gSlg.EpochN);
    PutU(Key, L"Slg_SysN", (ULONG)gSlg.SysN);
    if (gSlg.SlqOn) {
        PutU(Key, L"Slq_BusyEp", gSlqBusyEp);               /* останній у epoch (0xFFFFFFFF -- epoch ще не було) */
        PutU(Key, L"Slq_BusyOr", gSlqBusyOr);               /* OR усіх у epoch */
        PutU(Key, L"Slq_QuietN", gSlqQuietN);
        PutU(Key, L"Slq_NormN", gSlqNormN);
    }
    if (!gSlg.SstOn) return;
    PutU(Key, L"Sst_Why", gSstWhy);
    PutU(Key, L"Sst_MapRc", gSstMapRc);
    PutU(Key, L"Sst_RamRc", gSstRamRc);
    PutU(Key, L"Sst_Seh", gSstSeh);
    PutU(Key, L"Sst_PendPrev", gSstPendPrev);
    PutU(Key, L"Sst_PendSt", (ULONG)gSstPendSt);
    PutU(Key, L"Sst_PendNow", (ULONG)gSstPend);
    PutU(Key, L"Sst_ClrSt", (ULONG)gSstClrSt);
    PutU(Key, L"Sst_KillNow", (ULONG)gSstKillNow);
    PutU(Key, L"Sst_KillSt", (ULONG)gSstKillSt);
    PutU(Key, L"Sst_N", gSstN);
    PutU(Key, L"Sst_EpN", gSstEpN);
    PutU(Key, L"Sst_EpMiss", gSstEpMiss);
    if (gSstBaseDone) {
        PutU(Key, L"Sst_Agree", (gSstBase.Ok && gSstBase.Off04 == SST_AGREE_VAL) ? 1UL : 0UL);
        PutB(Key, L"Sst_Base", &gSstBase, sizeof(gSstBase));
        PutB(Key, L"Sst_Last", &gSstLast, sizeof(gSstLast));
    }
    if (gSstEpN != 0 || gSstEpMiss != 0) {
        PutB(Key, L"Sst_In", &gSstIn, sizeof(gSstIn));
        PutB(Key, L"Sst_Out", &gSstOut, sizeof(gSstOut));
        PutB(Key, L"Sst_D", &gSstD, sizeof(gSstD));
        PutB(Key, L"Sst_Sum", &gSstSum, sizeof(gSstSum));
    }
}

#endif /* PIPAPEP_SST_H */
