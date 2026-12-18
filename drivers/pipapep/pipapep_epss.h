// SPDX-License-Identifier: MIT
/*
 * pipapep_epss.h — модуль 3 «EPSS напряму» (3.0.0.27, NOTES.md §10.27). Включається в pipapep.c ОДИН раз, після
 * pipapep_tscap.h. Логіка — pepepss.h + peptscap.h (чисті, хост-тести test/epsssim.c, test/epssglue.c).
 *
 * ВИМКНЕНО ТИПОВО: EpssMode=0 (або немає) => у DriverEntry лише читання параметрів, тік одразу виходить; у Device
 *   Parameters два значення Epss_Mode, Epss_Why. Жодного відображення, MMIO, запису.
 * 1 = лише лог: НОВОГО MMIO немає — беремо +0x320/+0x20, які цього тіку вже прочитав PepLmh (R1), і STATUS TSENS0,
 *   які вже прочитав PepTsSample (R2). Смуги температури, секунди LMh, сторонні зміни +0x320, тіньова ціль режиму 2.
 * 2 = у збірці з EPS_WR_ALLOWED 0 (типово) діє як 1. З 1 — запис фіксованого рядка LUT (EpssIdx, типово 13/9/8)
 *   у +0x320 тим самим PepHwSetIdx, що й E2, ЛИШЕ якщо: EpssKey = 0x32535045, біта E2 у цьому буті немає (і E2 не діє),
 *   R1+R2 є і LUT точно збіглася, PepFailSafe не спрацював, >= 120 с від DriverEntry, TSENS цього тіку свіжий, засувок
 *   HOT/MAP/RB/TSBAD немає, RpmhMode = 0 (один ризиковий модуль на бут; TSENS-кап діє лише з E2), Epss_Pend=1 уже на диску.
 * Стелі режиму 2: min(EpssIdx, PepMaxIdx, 16/11/10, стеля TSENS-капу 75/80 °C за параметрами TsCap* (власний екземпляр
 *   машини станів peptscap.h, тож працює і з TsCapMode=0)). Fault датчика => не вище рядка UEFI.
 * Аварійна зупинка (T >= PepTempSoft на будь-якому домені чи загальна, 3 розбіжності readback поспіль, TSENS
 *   TSENS_BAD_RUN тіків поспіль) => PepFailSafe(FS_EPSS) (рядки UEFI, більше жодних записів до ребуту), EpssMode=0,
 *   Epss_AutoKill=1. Зниження EpssMode на льоту => відкат до рядків UEFI (PepHwRestore), readback Epss_Rbk*.
 * Авто-kill: перед першим записом буту Epss_Pend=1 + ZwFlushKey; 0 — через 120 с без FailSafe або при чистому вимкненні.
 *   DriverEntry бачить Pend != 0 => EpssMode=0, Epss_AutoKill=1 (скидає людина).
 * Усе — PASSIVE (DriverEntry, таймер 1 с, shutdown); запис — у секції gInFlight на DISPATCH, як у E2. Без потоків,
 * очікувань і WMI. Інших адрес, ніж EPSS 0x18591000/2000/3000 (+0x320), модуль не пише і не відображає.
 */
#ifndef PIPAPEP_EPSS_H
#define PIPAPEP_EPSS_H

#include "pepepss.h"

C_ASSERT(EPS_DOMS == EPSS_DOMAINS);
C_ASSERT(EPS_NONE == (ULONG)PEP_NO_CAP);

#define EPS_POLL_TICKS   5UL             /* живе перечитування EpssMode */
#define EPS_WAIT_MS      120000UL        /* перший запис — не раніше, від DriverEntry */
#define EPS_PEND_MS      120000UL        /* стільки без FailSafe після першого запису => Pend=0 */
#define EPS_PEND_TRIES   30UL
#define EPS_RBK_TICKS    5UL             /* стільки тіків чекаємо рядка UEFI після відкату */
#define EPS_FS_POWER     (FS_D0EXIT | FS_SYSSTATE | FS_UNLOAD | FS_SPIN)   /* звичайне вимкнення — не провал */
#define EPS_NOIDX        0xFFFFFFFFUL

typedef struct _EPS_REC {                /* 16 байт, little-endian: подія запису / відкату / зупинки */
    ULONG  UpS;
    SHORT  T[EPSS_DOMAINS];              /* °C*10, 0x8000 — немає */
    UCHAR  Idx[EPSS_DOMAINS];            /* записані рядки (0xFF — рядок UEFI / не наш) */
    UCHAR  Why;                          /* EPS_W_* на момент події; біт 7 — це відкат */
    USHORT Lvl;                          /* біти 1:0 / 3:2 / 5:4 — рівень або 3 = Fault */
} EPS_REC;
C_ASSERT(sizeof(EPS_REC) == 16);
#define EPS_RING_N 16

static EPS_RAW    gEpsRaw;
static EPS_CFG    gEpsCfg;
static ULONG      gEpsMode = 0;                    /* режим цього буту (лише вниз) */
static ULONG      gEpsKill = 0, gEpsPendPrev = 0, gEpsKillNow = 0, gEpsLatch = 0;
static NTSTATUS   gEpsKillSt = PEP_NOT_TRIED, gEpsPendSt = PEP_NOT_TRIED, gEpsPendClrSt = PEP_NOT_TRIED;
static NTSTATUS   gEpsMapSt = PEP_NOT_TRIED;
static ULONG      gEpsWhy = EPS_W_OFF;
static volatile BOOLEAN gEpsPend = FALSE, gEpsPendClr = FALSE, gEpsPendDirty = FALSE;
static volatile LONG gEpsShut = 0;                 /* EpsShutdown почався: засувка до ребуту */
static ULONG      gEpsPendMs = 0, gEpsPendFail = 0, gEpsPendUndoN = 0;
static TSC_SENSOR gEpsSens[TSC_SENS];
static TSC_SAMPLE gEpsSmp;
static TSC_DOM    gEpsDom[EPSS_DOMAINS];
static ULONG      gEpsCap[EPSS_DOMAINS] = { PEP_NO_CAP, PEP_NO_CAP, PEP_NO_CAP };   /* стеля TSENS (TscDomCap) */
static ULONG      gEpsTgt[EPSS_DOMAINS] = { EPS_NOIDX, EPS_NOIDX, EPS_NOIDX };      /* ціль (і в режимі 1 — тіньова) */
static ULONG      gEpsWr[EPSS_DOMAINS] = { EPS_NOIDX, EPS_NOIDX, EPS_NOIDX };       /* що ми тримаємо в +0x320 */
static ULONG      gEpsWrMask = 0, gEpsRbkPend = 0, gEpsRbkTick[EPSS_DOMAINS];
static ULONG      gEpsTickN = 0, gEpsWouldS = 0, gEpsWrN = 0, gEpsOnS = 0, gEpsRestN = 0, gEpsHotN = 0;
static LONG       gEpsHotT = TSC_NONE;
static ULONG      gEpsLvlS[EPSS_DOMAINS][4];
static ULONG      gEpsBandS[EPSS_DOMAINS][EPS_BANDS], gEpsLmhS[EPSS_DOMAINS][EPS_BANDS];
static LONG       gEpsLmhTmin[EPSS_DOMAINS] = { TSC_NONE, TSC_NONE, TSC_NONE };
static LONG       gEpsTmax[EPSS_DOMAINS] = { TSC_NONE, TSC_NONE, TSC_NONE };
static ULONG      gEpsForN[EPSS_DOMAINS], gEpsForLast[EPSS_DOMAINS] = { EPS_NOIDX, EPS_NOIDX, EPS_NOIDX };
static unsigned int gEpsRbRun[EPSS_DOMAINS];
static ULONG      gEpsRbOk = 0, gEpsRbBad = 0, gEpsRbLast = EPS_NOIDX, gEpsRbkOk = 0, gEpsRbkBad = 0;
static EPS_REC    gEpsRing[EPS_RING_N];
static ULONG      gEpsRingPos = 0;

/* ---------------- параметри ---------------- */

static VOID EpsReadU(_In_ WDFKEY Key, _In_ PCUNICODE_STRING Name, _In_ ULONG Bit, _Inout_ EPS_RAW *R, _Out_ unsigned int *Dst)
{
    ULONG v = 0;
    *Dst = 0;
    if (NT_SUCCESS(WdfRegistryQueryULong(Key, Name, &v))) {
        *Dst = v;
        R->Have |= Bit;
    }
}

/* PepReadParameters (DriverEntry). */
static VOID EpsReadParameters(_In_ WDFKEY Key)
{
    DECLARE_CONST_UNICODE_STRING(nMode, L"EpssMode");
    DECLARE_CONST_UNICODE_STRING(nKey, L"EpssKey");
    DECLARE_CONST_UNICODE_STRING(nIdx, L"EpssIdx");
    DECLARE_CONST_UNICODE_STRING(nPend, L"Epss_Pend");
    DECLARE_CONST_UNICODE_STRING(nKill, L"Epss_AutoKill");
    unsigned int rows[EPSS_DOMAINS];
    UCHAR b[8];
    ULONG v, d, len = 0, type = 0;

    RtlZeroMemory(&gEpsRaw, sizeof(gEpsRaw));
    EpsReadU(Key, &nMode, EPS_P_MODE, &gEpsRaw, &gEpsRaw.Mode);
    EpsReadU(Key, &nKey, EPS_P_KEY, &gEpsRaw, &gEpsRaw.Key);
    if (NT_SUCCESS(WdfRegistryQueryValue(Key, &nIdx, sizeof(b), b, &len, &type)) && type == REG_BINARY &&
        len == EPSS_DOMAINS) {
        for (d = 0; d < EPSS_DOMAINS; d++) gEpsRaw.Idx[d] = b[d];
        gEpsRaw.Have |= EPS_P_IDX;
    }
    v = 0;
    gEpsPendPrev = NT_SUCCESS(WdfRegistryQueryULong(Key, &nPend, &v)) ? v : 0UL;
    v = 0;
    gEpsKill = NT_SUCCESS(WdfRegistryQueryULong(Key, &nKill, &v)) ? v : 0UL;
    for (d = 0; d < EPSS_DOMAINS; d++) rows[d] = gDomRowsExp[d];
    EpsParse(&gEpsRaw, rows, &gEpsCfg);
    gEpsMode = gEpsCfg.Mode;
    TscSensInit(gEpsSens);
    for (d = 0; d < EPSS_DOMAINS; d++) TscDomInit(&gEpsDom[d]);
}

/* Модуль вимкнути й на наступні бути (PASSIVE). */
static VOID EpsKillWrite(VOID)
{
    ULONG z = 0, one = 1;
    NTSTATUS st;

    gEpsKillNow = 1;
    gEpsKill = 1;
    gEpsKillSt = PepParamPutEx(L"EpssMode", REG_DWORD, &z, sizeof(z), TRUE);
    st = PepParamPutEx(L"Epss_AutoKill", REG_DWORD, &one, sizeof(one), TRUE);
    if (NT_SUCCESS(gEpsKillSt) && NT_SUCCESS(st)) (VOID)PepParamPutEx(L"Epss_Pend", REG_DWORD, &z, sizeof(z), TRUE);
    InterlockedExchange(&gFlushNow, 1);
}

/* DriverEntry після TscEntry: попередній бут писав і не дожив 120 с / чистого вимкнення. Без MMIO. */
static VOID EpsEntry(VOID)
{
    if (gEpsPendPrev != 0) EpsKillWrite();
}

static VOID EpsPendClear(VOID)
{
    ULONG z = 0;

    if (gEpsPendDirty && !gEpsPend && gEpsKillNow == 0) {          /* запису не було: знімаємо завжди */
        gEpsPendUndoN++;
        gEpsPendClrSt = PepParamPut(L"Epss_Pend", REG_DWORD, &z, sizeof(z));
        if (NT_SUCCESS(gEpsPendClrSt)) gEpsPendDirty = FALSE;
        return;
    }
    if (!gEpsPend || gEpsPendClr || gEpsKillNow != 0) return;
    if (((ULONG)gFailSafe & ~EPS_FS_POWER) != 0) return;            /* провал => лишаємо, наступний бут вимкне модуль */
    gEpsPendClrSt = PepParamPut(L"Epss_Pend", REG_DWORD, &z, sizeof(z));
    if (NT_SUCCESS(gEpsPendClrSt)) gEpsPendClr = TRUE;
}

/* IRP_MJ_SHUTDOWN (PASSIVE): спершу засувка, потім Pend. Рядки UEFI повертає PepFailSafe(FS_D0EXIT) з D0Exit. */
static VOID EpsShutdown(VOID)
{
    InterlockedExchange(&gEpsShut, 1);
    EpsPendClear();
}

static VOID EpsPollMode(VOID)
{
    DECLARE_CONST_UNICODE_STRING(nMode, L"EpssMode");
    DECLARE_CONST_UNICODE_STRING(nKey, L"EpssKey");
    EPS_RAW r;
    WDFKEY key;
    ULONG m;

    if (!NT_SUCCESS(WdfDriverOpenParametersRegistryKey(WdfGetDriver(), KEY_READ, WDF_NO_OBJECT_ATTRIBUTES, &key))) return;
    RtlZeroMemory(&r, sizeof(r));
    EpsReadU(key, &nMode, EPS_P_MODE, &r, &r.Mode);
    EpsReadU(key, &nKey, EPS_P_KEY, &r, &r.Key);
    WdfRegistryClose(key);
    m = EpsModeDown(gEpsMode, EpsMode(&r));
    if (m != gEpsMode) {
        gEpsMode = m;
        InterlockedExchange(&gFlushNow, 1);
    }
}

/* ---------------- спостереження і readback (лише вже прочитані значення) ---------------- */

static VOID EpsRingAdd(_In_ ULONG Why)
{
    EPS_REC *r = &gEpsRing[gEpsRingPos % EPS_RING_N];
    ULONG d;

    r->UpS = PepNowMs() / 1000UL;
    r->Why = (UCHAR)Why;
    r->Lvl = 0;
    for (d = 0; d < EPSS_DOMAINS; d++) {
        r->T[d] = (SHORT)((gEpsSmp.T[d] == TSC_NONE) ? -32768 : gEpsSmp.T[d]);
        r->Idx[d] = (UCHAR)((gEpsWr[d] == EPS_NOIDX) ? 0xFFUL : gEpsWr[d]);
        r->Lvl |= (USHORT)(((gEpsDom[d].Fault != 0) ? 3UL : gEpsDom[d].Lvl) << (2 * d));
    }
    gEpsRingPos++;
    PepTouch();
}

/* Усі домени придатні для запису: enable, LUT точно як очікувана, Ro, рядок UEFI у межах (як PepE2Init). R1+R2 перевіряє
 * викликач (hw у EpsTick). */
static ULONG EpsHwOk(VOID)
{
    ULONG d, i;

    for (d = 0; d < EPSS_DOMAINS; d++) {
        const PEP_DOM *D = &gDom[d];
        if (D->Ro == NULL || !D->Enabled || !D->LutOk || !D->LutMatch || D->Rows == 0) return 0;
        for (i = 0; i < gDomCpus[d]; i++) {
            if (D->Safe[D->PerCore ? i : 0] >= D->Rows) return 0;
        }
    }
    return 1;
}

static VOID EpsObserve(VOID)
{
    unsigned int raw[TSC_SENS];
    ULONG d, n, b;

    for (n = 0; n < TSC_SENS; n++) raw[n] = (gTs[0] != NULL) ? gTsRaw[0][n] : 0UL;   /* прочитано цього тіку */
    TscSensStep(&gTscCfg, gEpsSens, raw, &gEpsSmp);
    gEpsTickN++;
    for (d = 0; d < EPSS_DOMAINS; d++) {
        const PEP_DOM *D = &gDom[d];
        int t = gEpsSmp.T[d];
        ULONG req = D->Perf, l = D->State & 0xFFUL;

        if (t != TSC_NONE && t > gEpsTmax[d]) gEpsTmax[d] = t;
        (VOID)TscDomStep(&gTscCfg, &gEpsDom[d], t, gEpsSmp.Bad[d]);
        gEpsLvlS[d][(gEpsDom[d].Fault != 0) ? 3 : gEpsDom[d].Lvl]++;
        gEpsCap[d] = TscDomCap(&gTscCfg, &gEpsDom[d], d, D->Safe[0], D->Rows);
        if (D->Ro == NULL || !D->Enabled) continue;
        b = EpsBand(t);
        gEpsBandS[d][b]++;
        if (D->LutMatch && req < D->Rows && EpsLmh(req, D->Rows, D->Src[req], D->L[req], l) != 0) {
            gEpsLmhS[d][b]++;
            if (t != TSC_NONE && (gEpsLmhTmin[d] == TSC_NONE || t < gEpsLmhTmin[d])) gEpsLmhTmin[d] = t;
        }
        if (EpsForeign(((gWroteMask & (1L << d)) != 0) ? 1U : 0U, (ULONG)gE2On, req, D->Safe[0]) != 0) {
            gEpsForN[d]++;
            gEpsForLast[d] = (gTick << 8) | (req & 0xFFUL);
        }
    }
}

/* +0x320 цього тіку (PepLmh) проти того, що ми записали минулого тіку. Повертає 1 — аварійна зупинка. */
static ULONG EpsVerify(VOID)
{
    ULONG d, v;

    for (d = 0; d < EPSS_DOMAINS; d++) {
        const PEP_DOM *D = &gDom[d];
        if (D->Ro == NULL || !D->Enabled) continue;
        if (gEpsWr[d] != EPS_NOIDX) {
            v = (D->Perf == gEpsWr[d]) ? TSC_RB_OK : TSC_RB_BAD;
            if (v == TSC_RB_OK) {
                gEpsRbOk++;
            } else {
                gEpsRbBad++;
                gEpsRbLast = (d << 24) | ((gEpsWr[d] & 0xFFUL) << 16) | (D->Perf & 0xFFFFUL);
            }
            if (TscRbStep(&gEpsRbRun[d], v) != 0) return 1;
        } else if ((gEpsRbkPend & (1UL << d)) != 0) {              /* відкат: чекаємо рядка UEFI */
            if (D->Perf == D->Safe[0]) {
                gEpsRbkOk++;
                gEpsRbkPend &= ~(1UL << d);
            } else if (++gEpsRbkTick[d] >= EPS_RBK_TICKS) {
                gEpsRbkBad++;
                gEpsRbkPend &= ~(1UL << d);
            }
        }
    }
    return 0;
}

/* ---------------- запис / відкат (PASSIVE викликач; секція — DISPATCH, як E2) ---------------- */

static VOID EpsWrite(VOID)
{
    KIRQL old;
    ULONG d;

    KeRaiseIrql(DISPATCH_LEVEL, &old);
    InterlockedIncrement(&gInFlight);
    if (gFailSafe == 0) {
        for (d = 0; d < EPSS_DOMAINS; d++) {
            ULONG t = gEpsTgt[d];
            if (t == EPS_NOIDX || t >= gDom[d].Rows || t == gEpsWr[d]) continue;
            InterlockedOr(&gWroteMask, 1L << d);                    /* ДО запису: fail-safe знатиме, що відновлювати */
            if (InterlockedCompareExchange(&gFailSafe, 0, 0) != 0) break;
            PepHwSetIdx(d, t);
            InterlockedExchange(&gDom[d].LastIdx, (LONG)t);
            gEpsWr[d] = t;
            gEpsWrMask |= 1UL << d;
            gEpsRbkPend &= ~(1UL << d);
            gEpsWrN++;
            InterlockedIncrement(&gPerfWrites);
            if (InterlockedCompareExchange(&gFailSafe, 0, 0) != 0) {   /* fail-safe настав під час запису */
                PepHwRestore(d);
                InterlockedIncrement(&gRestorePost);
            }
        }
    }
    InterlockedDecrement(&gInFlight);
    KeLowerIrql(old);
}

/* Відкат до рядків UEFI без fail-safe (зниження EpssMode наживо). Після FailSafe не потрібен: PepFailSafe уже відновив. */
static VOID EpsRestore(_In_ ULONG Why)
{
    KIRQL old;
    ULONG d;

    if (gFailSafe == 0) {
        KeRaiseIrql(DISPATCH_LEVEL, &old);
        InterlockedIncrement(&gInFlight);
        if (gFailSafe == 0) {
            for (d = 0; d < EPSS_DOMAINS; d++) {
                if ((gEpsWrMask & (1UL << d)) == 0) continue;
                PepHwRestore(d);
                gEpsRbkPend |= 1UL << d;
                gEpsRbkTick[d] = 0;
            }
        }
        InterlockedDecrement(&gInFlight);
        KeLowerIrql(old);
    }
    for (d = 0; d < EPSS_DOMAINS; d++) gEpsWr[d] = EPS_NOIDX;
    gEpsWrMask = 0;
    gEpsRestN++;
    EpsRingAdd(Why | 0x80UL);
}

/* Аварійна зупинка: рядки UEFI (PepFailSafe), засувка, авто-kill. */
static VOID EpsAbort(_In_ ULONG Latch)
{
    ULONG d;

    gEpsLatch = Latch;
    PepFailSafe(FS_EPSS);
    for (d = 0; d < EPSS_DOMAINS; d++) gEpsWr[d] = EPS_NOIDX;
    gEpsWrMask = 0;
    EpsKillWrite();
    EpsRingAdd(Latch | 0x80UL);
}

static BOOLEAN EpsMapRw(VOID)
{
    ULONG d;
    BOOLEAN fb;

    for (d = 0; d < EPSS_DOMAINS; d++) {
        if (gDom[d].Rw != NULL) continue;
        gDom[d].Rw = PepMap(gEpssPhys[d], TRUE, &fb);
        if (gDom[d].Rw == NULL) {
            PepUnmapRw();                                           /* нічого ще не записано */
            gEpsMapSt = (NTSTATUS)(0xC0000000UL | d);
            return FALSE;
        }
        gMapMask |= 1UL << (8 + d);
    }
    gEpsMapSt = STATUS_SUCCESS;
    return TRUE;
}

/* Таймер, PASSIVE, у блоці gHwDone після TscTick (PepThermal і PepLmh цього тіку вже прочитали TSENS і +0x320/+0x20). */
static VOID EpsTick(VOID)
{
    ULONG d, why, need = 0, hot, e2, one = 1;
    BOOLEAN hw = ((gModeEff & (PM_R1 | PM_R2)) == (PM_R1 | PM_R2));
    LONG64 now = (LONG64)KeQueryInterruptTime();

    if (gEpsMode == 0 && gEpsWhy == EPS_W_OFF && gEpsWrMask == 0 && gEpsRbkPend == 0 &&
        ((!gEpsPend && !gEpsPendDirty) || gEpsPendClr || gEpsKillNow != 0)) return;
    if (gEpsMode != 0 && (gTick % EPS_POLL_TICKS) == 0) EpsPollMode();
    if (gFailSafe != 0 && gEpsWrMask != 0) {                       /* PepFailSafe уже повернув рядки UEFI: ми їх не тримаємо */
        for (d = 0; d < EPSS_DOMAINS; d++) gEpsWr[d] = EPS_NOIDX;
        gEpsWrMask = 0;
        gEpsRbkPend = 0;
    }

    if (hw && (gEpsMode != 0 || gEpsWrMask != 0 || gEpsRbkPend != 0)) {
        EpsObserve();
        if (EpsVerify() != 0 && gEpsWrMask != 0) {                 /* залізо не тримає наш рядок */
            EpsAbort(EPS_W_RB);
        }
    }
    e2 = (gE2Req || gE2On != 0 || (gModeEff & PM_E2) != 0) ? 1UL : 0UL;
    hot = EpsHot(gEpsSmp.T, (gTsBadRun == 0) ? (int)gTlast : TSC_NONE, (int)gTempSoft);
    if (hot != 0 && gEpsMode != 0) {
        gEpsHotN++;                                                /* у режимі 1 — лише лічильник */
        gEpsHotT = gTlast;
        if (gEpsWrMask != 0) EpsAbort(EPS_W_HOT);
        else if (gEpsMode == 2 && e2 == 0 && gEpsLatch == 0) gEpsLatch = EPS_W_HOT;   /* ще не писали: засувка до ребуту */
    }
    if (gEpsWrMask != 0 && gTsBadRun >= TSENS_BAD_RUN) EpsAbort(EPS_W_TSBAD);

    why = EpsGate(gEpsMode, gEpsKill, gEpsLatch, (gFailSafe != 0) ? 1U : 0U, e2, hw ? EpsHwOk() : 0U,
                  (now - gDrvStart < (LONG64)EPS_WAIT_MS * 10000) ? 1U : 0U,
                  (gTsBadRun == 0 && gTs[0] != NULL && now - gThermOkTime <= PEP_STALE_100NS) ? 1U : 0U);

    for (d = 0; d < EPSS_DOMAINS; d++) {                           /* ціль (у режимі 1 — тіньова) */
        const PEP_DOM *D = &gDom[d];
        ULONG cur;
        gEpsTgt[d] = (hw && D->Rows != 0) ? EpsTarget(&gEpsCfg, d, D->MaxIdx, D->Rows, gEpsCap[d]) : EPS_NOIDX;
        cur = (gEpsWr[d] != EPS_NOIDX) ? gEpsWr[d] : D->Safe[0];
        if (gEpsTgt[d] != EPS_NOIDX && gEpsTgt[d] != cur) need = 1;
    }
    if (need != 0 && gEpsMode != 0) gEpsWouldS++;

    /* ворота закрито, а ми тримаємо рядки => відкат (FailSafe уже відновив сам) */
    if (why != EPS_W_ON && why != EPS_W_TS && why != EPS_W_PEND && gEpsWrMask != 0) {
        if (gFailSafe != 0) {
            for (d = 0; d < EPSS_DOMAINS; d++) gEpsWr[d] = EPS_NOIDX;
            gEpsWrMask = 0;
        } else {
            EpsRestore(why);
        }
    }

    if (why == EPS_W_ON && gRpMode != 0) why = EPS_W_ONE;          /* cmd-db (.25) у цьому буті: EPSS не пише */
    if (why == EPS_W_ON && need != 0 && !gEpsPend) {               /* перший запис буту: спершу Pend=1 на диск */
        why = EPS_W_PEND;
        if (InterlockedCompareExchange(&gEpsShut, 0, 0) != 0) {
            why = EPS_W_SHUT;
        } else if (gEpsPendFail < EPS_PEND_TRIES) {
            gEpsPendSt = PepParamPut(L"Epss_Pend", REG_DWORD, &one, sizeof(one));
            if (NT_SUCCESS(gEpsPendSt)) {
                gEpsPend = TRUE;
                gEpsPendDirty = FALSE;
                gEpsPendMs = PepNowMs();
                why = EPS_W_ON;
                if (InterlockedCompareExchange(&gEpsShut, 0, 0) != 0) {
                    gEpsPend = FALSE;
                    gEpsPendDirty = TRUE;
                    why = EPS_W_SHUT;
                }
            } else {
                gEpsPendFail++;
                gEpsPendDirty = TRUE;
            }
        }
    }
    if (why == EPS_W_ON && need != 0 && InterlockedCompareExchange(&gEpsShut, 0, 0) != 0) why = EPS_W_SHUT;
    if (why == EPS_W_ON && need != 0) {
        if (!EpsMapRw()) {
            gEpsLatch = EPS_W_MAP;
            why = EPS_W_MAP;
        } else {
            EpsWrite();
            EpsRingAdd(why);
        }
    }
    if (why != gEpsWhy) InterlockedExchange(&gFlushNow, 1);
    gEpsWhy = why;
    if (gEpsWrMask != 0) gEpsOnS++;
    if (gEpsPendDirty && !gEpsPend && (gEpsPendUndoN < 2 * EPS_PEND_TRIES || (gTick % 60) == 0)) EpsPendClear();
    if (gEpsPend && !gEpsPendClr && PepNowMs() - gEpsPendMs >= EPS_PEND_MS) EpsPendClear();
}

/* ---------------- діагностика (PepFlushLocked, PASSIVE) ---------------- */

static ULONG EpsPack(_In_reads_(EPSS_DOMAINS) const ULONG *v)
{
    return ((v[2] & 0xFFUL) << 16) | ((v[1] & 0xFFUL) << 8) | (v[0] & 0xFFUL);
}

static VOID EpsFlush(_In_ WDFKEY Key)
{
    ULONG idx[EPSS_DOMAINS], d;

    PutU(Key, L"Epss_Mode", gEpsMode);
    PutU(Key, L"Epss_Why", gEpsWhy);
    if (gEpsCfg.Mode == 0 && gEpsKill == 0 && gEpsPendPrev == 0) return;   /* типово: лише два значення */
    for (d = 0; d < EPSS_DOMAINS; d++) idx[d] = gEpsCfg.Idx[d];
    PutU(Key, L"Epss_ModeRaw", ((gEpsRaw.Have & EPS_P_MODE) != 0) ? gEpsRaw.Mode : 0xFFFFFFFFUL);
    PutU(Key, L"Epss_Rej", gEpsCfg.Rej);
    PutU(Key, L"Epss_WrAllowed", (ULONG)EPS_WR_ALLOWED);
    PutU(Key, L"Epss_Cfg", EpsPack(idx));
    PutU(Key, L"Epss_Latch", gEpsLatch);
    PutU(Key, L"Epss_Kill", gEpsKill);
    PutU(Key, L"Epss_KillNow", gEpsKillNow);
    PutU(Key, L"Epss_KillSt", (ULONG)gEpsKillSt);
    PutU(Key, L"Epss_PendPrev", gEpsPendPrev);
    PutU(Key, L"Epss_PendOn", gEpsPend ? (gEpsPendClr ? 2UL : 1UL) : 0UL);
    PutU(Key, L"Epss_PendSt", (ULONG)gEpsPendSt);
    PutU(Key, L"Epss_PendFailN", gEpsPendFail);
    PutU(Key, L"Epss_PendDirty", gEpsPendDirty ? 1UL : 0UL);
    PutU(Key, L"Epss_PendClrSt", (ULONG)gEpsPendClrSt);
    PutU(Key, L"Epss_MapSt", (ULONG)gEpsMapSt);
    PutU(Key, L"Epss_TickN", gEpsTickN);
    PutU(Key, L"Epss_WouldS", gEpsWouldS);
    PutU(Key, L"Epss_WrN", gEpsWrN);
    PutU(Key, L"Epss_OnS", gEpsOnS);
    PutU(Key, L"Epss_RestN", gEpsRestN);
    PutU(Key, L"Epss_HotN", gEpsHotN);
    PutU(Key, L"Epss_HotT", (ULONG)gEpsHotT);
    PutU(Key, L"Epss_Tgt", EpsPack(gEpsTgt));
    PutU(Key, L"Epss_Wr", EpsPack(gEpsWr));
    PutU(Key, L"Epss_Cap", EpsPack(gEpsCap));
    PutB(Key, L"Epss_T", gEpsSmp.T, sizeof(gEpsSmp.T));
    PutB(Key, L"Epss_Tmax", gEpsTmax, sizeof(gEpsTmax));
    PutB(Key, L"Epss_LvlS", gEpsLvlS, sizeof(gEpsLvlS));
    PutB(Key, L"Epss_BandS", gEpsBandS, sizeof(gEpsBandS));
    PutB(Key, L"Epss_LmhS", gEpsLmhS, sizeof(gEpsLmhS));
    PutB(Key, L"Epss_LmhTmin", gEpsLmhTmin, sizeof(gEpsLmhTmin));
    PutB(Key, L"Epss_ForN", gEpsForN, sizeof(gEpsForN));
    PutB(Key, L"Epss_ForLast", gEpsForLast, sizeof(gEpsForLast));
    PutU(Key, L"Epss_RbOk", gEpsRbOk);
    PutU(Key, L"Epss_RbBad", gEpsRbBad);
    PutU(Key, L"Epss_RbLast", gEpsRbLast);
    PutU(Key, L"Epss_RbkOk", gEpsRbkOk);
    PutU(Key, L"Epss_RbkBad", gEpsRbkBad);
    PutU(Key, L"Epss_RingPos", gEpsRingPos);
    if (gEpsRingPos != 0) PutB(Key, L"Epss_Ring", gEpsRing, sizeof(gEpsRing));
}

#endif /* PIPAPEP_EPSS_H */
