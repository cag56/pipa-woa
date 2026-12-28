// SPDX-License-Identifier: MIT
/*
 * pipapep_tscap.h — модуль «TSENS-кап» 75/80 °C (3.0.0.26, NOTES.md §10.26). Включається в pipapep.c ОДИН раз, після
 * pipapep_qc.h. Логіка — peptscap.h (чиста, тестується на хості test/tscapsim.c); тут лише реєстр, публікація стелі,
 * readback і облік.
 *
 * ВИМКНЕНО ТИПОВО: TsCapMode=0 (або немає) => у DriverEntry лише читання параметрів, тік одразу виходить,
 *   gTsCapIdx[] = PEP_NO_CAP назавжди, PepDomCap дає те саме, що 3.0.0.22.
 * 1 = лише лог (машина станів «у тіні», стелю не публікуємо). 2 = у збірці з TSC_CAP_ALLOWED 0 (типово) діє як 1; з 1 — кап, лише з TsCapKey = 0x32504143, E2 увімкнено,
 *   PepFailSafe не спрацював, підтвердження E2_TryIdx не триває і TsCap_Pend=1 уже на диску.
 * Режим фіксується в DriverEntry; на льоту (раз на 5 с) його можна лише ЗНИЗИТИ (до ребуту назад не піднімається).
 *
 * Запис у залізо: ЖОДНОГО власного. Модуль змінює лише gTsCapIdx[] (стеля в PepDomCap), індекс у +0x320 пише наявний
 *   PepApplyDomain (E2). LMh, TSENS, dcvs_ctrl не чіпаємо. Читання: сирі STATUS TSENS0, які цього тіку вже прочитав
 *   PepTsSample (R2), і +0x320 через READONLY-відображення R1 (readback).
 * Відкат: стелю знято => PepApplyDomain того ж тіку повертає домен до поточного запиту ядра (gCpuWant; запити під капом
 *   не губляться) з наявними стелями; підтвердження — readback, TsCap_Rbk*.
 * Readback: 3 розбіжності +0x320 з LastIdx поспіль при активному капі => PepFailSafe(FS_TSCAP) (безпечні індекси, більше
 *   ніяких записів до ребуту) і TsCapMode=0, TsCap_AutoKill=1.
 * Авто-kill: перед першою стелею буту TsCap_Pend=1 + ZwFlushKey; 0 — через 120 с без FailSafe або при чистому вимкненні.
 *   DriverEntry бачить Pend != 0 => TsCapMode=0, TsCap_AutoKill=1 (скидає людина).
 * Усе — PASSIVE (DriverEntry, таймер 1 с, shutdown). Без WMI, без потоків, без очікувань, нічого до PepDelayS.
 */
#ifndef PIPAPEP_TSCAP_H
#define PIPAPEP_TSCAP_H

C_ASSERT(TSC_DOMS == EPSS_DOMAINS);
C_ASSERT(TSC_SENS == TSENS_SENSORS);
C_ASSERT(TSC_NOCAP == (ULONG)PEP_NO_CAP);
C_ASSERT(TSC_ROWS_MAX == EPSS_ROWS_MAX);
C_ASSERT(TSC_ST_VALID == TSENS_VALID);

#define TSC_POLL_TICKS   5UL             /* живе перечитування TsCapMode */
#define TSC_PEND_MS      120000UL        /* стільки без FailSafe після першої стелі => Pend=0 */
#define TSC_PEND_TRIES   30UL            /* невдалих записів Pend поспіль => кап цього буту не вмикаємо */
#define TSC_RBK_TICKS    5UL             /* стільки тіків чекаємо збігу після зняття стелі */
#define TSC_FS_POWER     (FS_D0EXIT | FS_SYSSTATE | FS_UNLOAD | FS_SPIN)   /* звичайне вимкнення — не провал капу */

typedef struct _TSC_REC {                /* 16 байт, little-endian */
    ULONG  UpS;
    SHORT  T[EPSS_DOMAINS];              /* °C*10, 0x8000 — немає */
    UCHAR  Cap[EPSS_DOMAINS];            /* обчислена стеля (255 — без) */
    UCHAR  Lvl;                          /* біти 1:0 / 3:2 / 5:4 — рівень або 3 = Fault; біт 7 — стеля справді діє */
    USHORT Bad;                          /* маска поганих датчиків */
} TSC_REC;
C_ASSERT(sizeof(TSC_REC) == 16);
#define TSC_RING_N 32

static TSC_RAW    gTscRaw;
static TSC_CFG    gTscCfg;
static ULONG      gTscMode = 0;          /* режим цього буту (лише вниз) */
static ULONG      gTscKill = 0, gTscPendPrev = 0, gTscKillNow = 0;
static NTSTATUS   gTscKillSt = PEP_NOT_TRIED, gTscPendSt = PEP_NOT_TRIED, gTscPendClrSt = PEP_NOT_TRIED;
static ULONG      gTscWhy = TSC_W_OFF;
static volatile BOOLEAN gTscPend = FALSE, gTscPendClr = FALSE;
static volatile LONG gTscShut = 0;                 /* TscShutdown почався: засувка до ребуту (пише лише Interlocked) */
static ULONG      gTscPendMs = 0, gTscPendFail = 0;
static volatile BOOLEAN gTscPendDirty = FALSE;           /* запис Pend=1 не вдався, але значення могло лишитись у вулику (Assign
                                                    * пройшов, ZwFlushKey — ні): стелі не було => повернути 0 */
static ULONG      gTscPendUndoN = 0;
static TSC_SENSOR gTscSens[TSC_SENS];
static TSC_SAMPLE gTscSmp;
static TSC_DOM    gTscDom[EPSS_DOMAINS];
static ULONG      gTscCap[EPSS_DOMAINS] = { PEP_NO_CAP, PEP_NO_CAP, PEP_NO_CAP };   /* обчислена (і в режимі 1) */
static ULONG      gTscTickN = 0, gTscBadS = 0, gTscStuckSeen = 0, gTscFrozenS = 0, gTscActS = 0;
static ULONG      gTscLvlS[EPSS_DOMAINS][4];       /* секунд на рівні 0/1/2/Fault */
static ULONG      gTscChg[EPSS_DOMAINS];
static LONG       gTscTmax[EPSS_DOMAINS] = { TSC_NONE, TSC_NONE, TSC_NONE };
static TSC_REC    gTscRing[TSC_RING_N];
static ULONG      gTscRingPos = 0;
static unsigned int gTscRbRun[EPSS_DOMAINS];
static ULONG      gTscRbOk = 0, gTscRbBad = 0, gTscRbSkip = 0, gTscRbLast = 0xFFFFFFFFUL;
static ULONG      gTscPre[EPSS_DOMAINS] = { 0xFFFFFFFFUL, 0xFFFFFFFFUL, 0xFFFFFFFFUL };   /* LastIdx<<16 | запит ДО капу */
static ULONG      gTscPost[EPSS_DOMAINS] = { 0xFFFFFFFFUL, 0xFFFFFFFFUL, 0xFFFFFFFFUL };  /* readback<<16 | очікуваний після зняття */
static ULONG      gTscRbkPend = 0, gTscRbkTick[EPSS_DOMAINS], gTscRbkOk = 0, gTscRbkBad = 0;

/* ---------------- параметри ---------------- */

static VOID TscReadU(_In_ WDFKEY Key, _In_ PCUNICODE_STRING Name, _In_ ULONG Bit, _Inout_ TSC_RAW *R, _Out_ unsigned int *Dst)
{
    ULONG v = 0;
    *Dst = 0;
    if (NT_SUCCESS(WdfRegistryQueryULong(Key, Name, &v))) {        /* інший тип => помилка => «немає» */
        *Dst = v;
        R->Have |= Bit;
    }
}

static VOID TscReadIdx(_In_ WDFKEY Key, _In_ PCUNICODE_STRING Name, _In_ ULONG Bit, _Inout_ TSC_RAW *R,
                       _Out_writes_(EPSS_DOMAINS) unsigned char *Dst)
{
    UCHAR b[8];
    ULONG len = 0, type = 0, d;

    for (d = 0; d < EPSS_DOMAINS; d++) Dst[d] = 0;
    if (NT_SUCCESS(WdfRegistryQueryValue(Key, Name, sizeof(b), b, &len, &type)) && type == REG_BINARY &&
        len == EPSS_DOMAINS) {
        for (d = 0; d < EPSS_DOMAINS; d++) Dst[d] = b[d];
        R->Have |= Bit;
    }
}

/* PepReadParameters (DriverEntry). */
static VOID TscReadParameters(_In_ WDFKEY Key)
{
    DECLARE_CONST_UNICODE_STRING(nMode, L"TsCapMode");
    DECLARE_CONST_UNICODE_STRING(nKey, L"TsCapKey");
    DECLARE_CONST_UNICODE_STRING(nT1, L"TsCapT1");
    DECLARE_CONST_UNICODE_STRING(nT2, L"TsCapT2");
    DECLARE_CONST_UNICODE_STRING(nHyst, L"TsCapHyst");
    DECLARE_CONST_UNICODE_STRING(nMinS, L"TsCapMinS");
    DECLARE_CONST_UNICODE_STRING(nStuck, L"TsCapStuckS");
    DECLARE_CONST_UNICODE_STRING(nIdx1, L"TsCapIdx1");
    DECLARE_CONST_UNICODE_STRING(nIdx2, L"TsCapIdx2");
    DECLARE_CONST_UNICODE_STRING(nPend, L"TsCap_Pend");
    DECLARE_CONST_UNICODE_STRING(nKill, L"TsCap_AutoKill");
    unsigned int rows[EPSS_DOMAINS];
    ULONG v, d;

    RtlZeroMemory(&gTscRaw, sizeof(gTscRaw));
    TscReadU(Key, &nMode, TSC_P_MODE, &gTscRaw, &gTscRaw.Mode);
    TscReadU(Key, &nKey, TSC_P_KEY, &gTscRaw, &gTscRaw.Key);
    TscReadU(Key, &nT1, TSC_P_T1, &gTscRaw, &gTscRaw.T1);
    TscReadU(Key, &nT2, TSC_P_T2, &gTscRaw, &gTscRaw.T2);
    TscReadU(Key, &nHyst, TSC_P_HYST, &gTscRaw, &gTscRaw.Hyst);
    TscReadU(Key, &nMinS, TSC_P_MINS, &gTscRaw, &gTscRaw.MinS);
    TscReadU(Key, &nStuck, TSC_P_STUCK, &gTscRaw, &gTscRaw.StuckS);
    TscReadIdx(Key, &nIdx1, TSC_P_IDX1, &gTscRaw, gTscRaw.Idx1);
    TscReadIdx(Key, &nIdx2, TSC_P_IDX2, &gTscRaw, gTscRaw.Idx2);
    v = 0;
    gTscPendPrev = NT_SUCCESS(WdfRegistryQueryULong(Key, &nPend, &v)) ? v : 0UL;
    v = 0;
    gTscKill = NT_SUCCESS(WdfRegistryQueryULong(Key, &nKill, &v)) ? v : 0UL;
    for (d = 0; d < EPSS_DOMAINS; d++) rows[d] = gDomRowsExp[d];
    TscParse(&gTscRaw, rows, &gTscCfg);
    gTscMode = gTscCfg.Mode;
    TscSensInit(gTscSens);
    for (d = 0; d < EPSS_DOMAINS; d++) TscDomInit(&gTscDom[d]);
}

/* Модуль вимкнути й на наступні бути (PASSIVE). AllowPend діє лише в DriverEntry. */
static VOID TscKillWrite(VOID)
{
    ULONG z = 0, one = 1;
    NTSTATUS st;

    gTscKillNow = 1;
    gTscKill = 1;
    gTscKillSt = PepParamPutEx(L"TsCapMode", REG_DWORD, &z, sizeof(z), TRUE);
    st = PepParamPutEx(L"TsCap_AutoKill", REG_DWORD, &one, sizeof(one), TRUE);
    /* Pend знімаємо лише коли обидва запобіжники записано; інакше наступний DriverEntry спробує ще раз */
    if (NT_SUCCESS(gTscKillSt) && NT_SUCCESS(st)) (VOID)PepParamPutEx(L"TsCap_Pend", REG_DWORD, &z, sizeof(z), TRUE);
    InterlockedExchange(&gFlushNow, 1);
}

/* DriverEntry після QcEntry: попередній бут поставив стелю і не дожив 120 с / чистого вимкнення. Без MMIO. */
static VOID TscEntry(VOID)
{
    if (gTscPendPrev != 0) TscKillWrite();
}

static VOID TscPendClear(VOID)
{
    ULONG z = 0;

    if (gTscPendDirty && !gTscPend && gTscKillNow == 0) {          /* стеля НЕ діяла: FailSafe тут не наш, знімаємо завжди */
        gTscPendUndoN++;
        gTscPendClrSt = PepParamPut(L"TsCap_Pend", REG_DWORD, &z, sizeof(z));
        if (NT_SUCCESS(gTscPendClrSt)) gTscPendDirty = FALSE;
        return;
    }
    if (!gTscPend || gTscPendClr || gTscKillNow != 0) return;
    if (((ULONG)gFailSafe & ~TSC_FS_POWER) != 0) return;            /* провал => лишаємо, наступний бут вимкне модуль */
    gTscPendClrSt = PepParamPut(L"TsCap_Pend", REG_DWORD, &z, sizeof(z));
    if (NT_SUCCESS(gTscPendClrSt)) gTscPendClr = TRUE;
}

/* IRP_MJ_SHUTDOWN (PASSIVE, реєстр ще пишеться). Спершу прапор, ПОТІМ перевірка Pend; у TscTick навпаки (спершу Pend,
 * потім прапор) => хоч одна сторона бачить іншу і повертає 0. Без очікування на таймер. */
static VOID TscShutdown(VOID)
{
    InterlockedExchange(&gTscShut, 1);
    TscPendClear();
}

/* ---------------- публікація стелі ---------------- */

/* Запит ядра до домену: максимум бажань CPU; ніхто не голосував => безпечний індекс (як PepApplyDomain). */
static ULONG TscWant(_In_ ULONG Dom)
{
    LONG w = -1;
    ULONG i;
    for (i = 0; i < gDomCpus[Dom]; i++) {
        LONG c = gCpuWant[gDomFirst[Dom] + i];
        if (c > w) w = c;
    }
    return (w < 0) ? gDom[Dom].Safe[0] : (ULONG)w;
}

static VOID TscPublish(_In_ ULONG Dom, _In_ ULONG Cap)
{
    LONG old = gTsCapIdx[Dom];

    if (Cap > PEP_NO_CAP) Cap = PEP_NO_CAP;
    if ((LONG)Cap == old) return;
    if (old == (LONG)PEP_NO_CAP) {                                  /* без стелі -> стеля: запам'ятати стан ДО капу */
        gTscPre[Dom] = (((ULONG)gDom[Dom].LastIdx & 0xFFFFUL) << 16) | (TscWant(Dom) & 0xFFFFUL);
        gTscRbkPend &= ~(1UL << Dom);
    } else if (Cap == PEP_NO_CAP) {                                 /* відкат: підтвердити після найближчого запису */
        gTscRbkPend |= 1UL << Dom;
        gTscRbkTick[Dom] = 0;
    }
    InterlockedExchange(&gTsCapIdx[Dom], (LONG)Cap);
}

static VOID TscRingAdd(VOID)
{
    TSC_REC *r = &gTscRing[gTscRingPos % TSC_RING_N];
    ULONG d;

    r->UpS = PepNowMs() / 1000UL;
    r->Lvl = 0;
    for (d = 0; d < EPSS_DOMAINS; d++) {
        r->T[d] = (SHORT)((gTscSmp.T[d] == TSC_NONE) ? -32768 : gTscSmp.T[d]);
        r->Cap[d] = (UCHAR)gTscCap[d];
        r->Lvl |= (UCHAR)(((gTscDom[d].Fault != 0) ? 3UL : gTscDom[d].Lvl) << (2 * d));
        if (gTsCapIdx[d] != (LONG)PEP_NO_CAP) r->Lvl |= 0x80;
    }
    r->Bad = (USHORT)gTscSmp.BadMask;
    gTscRingPos++;
    PepTouch();
}

static VOID TscPollMode(VOID)
{
    DECLARE_CONST_UNICODE_STRING(nMode, L"TsCapMode");
    DECLARE_CONST_UNICODE_STRING(nKey, L"TsCapKey");
    TSC_RAW r;
    WDFKEY key;
    ULONG m;

    if (!NT_SUCCESS(WdfDriverOpenParametersRegistryKey(WdfGetDriver(), KEY_READ, WDF_NO_OBJECT_ATTRIBUTES, &key))) return;
    RtlZeroMemory(&r, sizeof(r));
    TscReadU(key, &nMode, TSC_P_MODE, &r, &r.Mode);
    TscReadU(key, &nKey, TSC_P_KEY, &r, &r.Key);
    WdfRegistryClose(key);
    m = TscModeDown(gTscMode, TscMode(&r));
    if (m != gTscMode) {
        gTscMode = m;
        InterlockedExchange(&gFlushNow, 1);
    }
}

/* Таймер, PASSIVE, після PepThermal/PepLmh і ДО PepApplyDomain цього тіку. */
static VOID TscTick(VOID)
{
    unsigned int raw[TSC_SENS];
    ULONG d, n, any = 0, bad = 0, chg = 0, act = 0, why, one = 1;

    /* вимкнено: ані реєстру, ані розрахунків (після вимкнення на льоту — лише дочекатись зняття TsCap_Pend) */
    if (gTscMode == 0 && gTscWhy == TSC_W_OFF && ((!gTscPend && !gTscPendDirty) || gTscPendClr || gTscKillNow != 0)) return;
    if (gTscMode != 0 && (gTick % TSC_POLL_TICKS) == 0) TscPollMode();

    if (gTscMode != 0 && (gModeEff & PM_R2) != 0) {
        for (n = 0; n < TSC_SENS; n++) raw[n] = (gTs[0] != NULL) ? gTsRaw[0][n] : 0UL;   /* прочитано цього тіку */
        TscSensStep(&gTscCfg, gTscSens, raw, &gTscSmp);
        gTscTickN++;
        gTscStuckSeen |= gTscSmp.StuckMask;
        if (gTscSmp.Frozen != 0) gTscFrozenS++;
        for (d = 0; d < EPSS_DOMAINS; d++) {
            if (gTscSmp.T[d] > gTscTmax[d]) gTscTmax[d] = gTscSmp.T[d];
            if (TscDomStep(&gTscCfg, &gTscDom[d], gTscSmp.T[d], gTscSmp.Bad[d]) != 0) {
                gTscChg[d]++;
                chg = 1;
            }
            gTscLvlS[d][(gTscDom[d].Fault != 0) ? 3 : gTscDom[d].Lvl]++;
            gTscCap[d] = TscDomCap(&gTscCfg, &gTscDom[d], d, gDom[d].Safe[0], gDom[d].Rows);
            if (gTscCap[d] != PEP_NO_CAP) any = 1;
            bad |= gTscSmp.Bad[d];
        }
        if (bad != 0) gTscBadS++;
    }

    why = TscGate(gTscMode, gTscKill, (ULONG)gE2On, (ULONG)gFailSafe, gTryPend);
    if (why == TSC_W_ON && any != 0 && !gTscPend) {                 /* перша стеля буту: спершу Pend=1 на диск */
        why = TSC_W_PEND;
        if (InterlockedCompareExchange(&gTscShut, 0, 0) != 0) {
            why = TSC_W_SHUT;                                       /* Pend=1 уже не було б кому зняти */
        } else if (gTscPendFail < TSC_PEND_TRIES) {
            gTscPendSt = PepParamPut(L"TsCap_Pend", REG_DWORD, &one, sizeof(one));
            if (NT_SUCCESS(gTscPendSt)) {
                gTscPend = TRUE;
                gTscPendDirty = FALSE;
                gTscPendMs = PepNowMs();
                why = TSC_W_ON;
                if (InterlockedCompareExchange(&gTscShut, 0, 0) != 0) {   /* вимкнення почалось під час запису */
                    gTscPend = FALSE;
                    gTscPendDirty = TRUE;                           /* стелі немає; кінець цього ж тіку поверне 0 */
                    why = TSC_W_SHUT;
                }
            } else {
                gTscPendFail++;
                gTscPendDirty = TRUE;                               /* кінець цього ж тіку поверне 0 (TscPendClear) */
            }
        }
    }
    gTscWhy = why;
    for (d = 0; d < EPSS_DOMAINS; d++) {
        TscPublish(d, (why == TSC_W_ON) ? gTscCap[d] : PEP_NO_CAP);
        if (gTsCapIdx[d] != (LONG)PEP_NO_CAP) act = 1;
    }
    if (act != 0) gTscActS++;
    if (chg != 0) TscRingAdd();
    /* Pend=0 після невдалого запису ще не на диску: спроби щотіку, після 2*TSC_PEND_TRIES — раз на хвилину; і в shutdown */
    if (gTscPendDirty && !gTscPend && (gTscPendUndoN < 2 * TSC_PEND_TRIES || (gTick % 60) == 0)) TscPendClear();
    if (gTscPend && !gTscPendClr && PepNowMs() - gTscPendMs >= TSC_PEND_MS) TscPendClear();
}

/* ---------------- readback і підтвердження відкату ---------------- */

/* Одне читання +0x320 (у per-core — усіх ядер домену). TSC_RB_*; *Rb — прочитане (перше розбіжне). */
static ULONG TscReadback(_In_ ULONG Dom, _Out_ PULONG Rb)
{
    PEP_DOM *D = &gDom[Dom];
    ULONG i, n = D->PerCore ? gDomCpus[Dom] : 1UL, v = TSC_RB_SKIP, k;

    *Rb = 0xFFFFFFFFUL;
    for (k = 0; k < 3 && v != TSC_RB_OK; k++) {                     /* до 3 спроб: PERF_SET міг саме писати */
        LONG before, after, busy;
        ULONG rb = 0;
        if (k != 0) KeStallExecutionProcessor(5);
        busy = InterlockedCompareExchange(&gInFlight, 0, 0);
        before = InterlockedCompareExchange(&D->LastIdx, 0, 0);
        for (i = 0; i < n; i++) {
            rb = PepRd(D->Ro, EPSS_PERF + 4 * i);
            if ((LONG)rb != before) break;
        }
        after = InterlockedCompareExchange(&D->LastIdx, 0, 0);
        busy |= InterlockedCompareExchange(&gInFlight, 0, 0);
        *Rb = rb;
        v = TscRbVerdict((int)before, rb, (int)after, (busy != 0) ? 1U : 0U);
    }
    return v;
}

/* Таймер, PASSIVE, одразу ПІСЛЯ блоку PepApplyDomain (поза секцією запису). Лише читання. */
static VOID TscVerify(VOID)
{
    ULONG d, v, rb, want, cap;

    if (gTscMode == 0 && gTscRbkPend == 0) return;
    if (gE2On == 0 || gFailSafe != 0) return;                       /* E2 вимкнено / усе вже на безпечних індексах */
    for (d = 0; d < EPSS_DOMAINS; d++) {
        if (gDom[d].Ro == NULL || gDom[d].LastIdx < 0) continue;
        v = TscReadback(d, &rb);
        if (v == TSC_RB_SKIP) {
            gTscRbSkip++;
        } else if (v == TSC_RB_OK) {
            gTscRbOk++;
        } else {
            gTscRbBad++;
            gTscRbLast = (d << 24) | (((ULONG)gDom[d].LastIdx & 0xFFUL) << 16) | (rb & 0xFFFFUL);
        }
        if (TscRbStep(&gTscRbRun[d], v) != 0 && gTsCapIdx[d] != (LONG)PEP_NO_CAP) {
            PepFailSafe(FS_TSCAP);                                  /* залізо не тримає наш запит: безпечні індекси */
            TscKillWrite();
            return;
        }
        if ((gTscRbkPend & (1UL << d)) != 0 && v == TSC_RB_OK) {    /* відкат: запит = запит ядра з наявними стелями */
            want = TscWant(d);
            cap = PepDomCap(d);
            if (want > cap) want = cap;
            gTscPost[d] = ((rb & 0xFFFFUL) << 16) | (want & 0xFFFFUL);
            if (rb == want) {
                gTscRbkOk++;
                gTscRbkPend &= ~(1UL << d);
            } else if (++gTscRbkTick[d] >= TSC_RBK_TICKS) {
                gTscRbkBad++;
                gTscRbkPend &= ~(1UL << d);
            }
            PepTouch();
        }
    }
}

/* ---------------- діагностика (PepFlushLocked, PASSIVE) ---------------- */

static VOID TscFlush(_In_ WDFKEY Key)
{
    ULONG d, cfg[8];

    PutU(Key, L"TsCap_Mode", gTscMode);
    PutU(Key, L"TsCap_Why", gTscWhy);
    if (gTscCfg.Mode == 0 && gTscKill == 0 && gTscPendPrev == 0) return;   /* типово: лише два значення */
    PutU(Key, L"TsCap_ModeRaw", ((gTscRaw.Have & TSC_P_MODE) != 0) ? gTscRaw.Mode : 0xFFFFFFFFUL);
    PutU(Key, L"TsCap_Rej", gTscCfg.Rej);
    cfg[0] = (ULONG)gTscCfg.T1;
    cfg[1] = (ULONG)gTscCfg.T2;
    cfg[2] = (ULONG)gTscCfg.Hyst;
    cfg[3] = gTscCfg.MinS;
    cfg[4] = gTscCfg.StuckS;
    cfg[5] = ((ULONG)gTscCfg.Idx1[2] << 16) | ((ULONG)gTscCfg.Idx1[1] << 8) | gTscCfg.Idx1[0];
    cfg[6] = ((ULONG)gTscCfg.Idx2[2] << 16) | ((ULONG)gTscCfg.Idx2[1] << 8) | gTscCfg.Idx2[0];
    cfg[7] = ((gDom[2].Safe[0] & 0xFFUL) << 16) | ((gDom[1].Safe[0] & 0xFFUL) << 8) | (gDom[0].Safe[0] & 0xFFUL);
    PutB(Key, L"TsCap_Cfg", cfg, sizeof(cfg));
    PutU(Key, L"TsCap_Kill", gTscKill);
    PutU(Key, L"TsCap_KillNow", gTscKillNow);
    PutU(Key, L"TsCap_KillSt", (ULONG)gTscKillSt);
    PutU(Key, L"TsCap_PendPrev", gTscPendPrev);
    PutU(Key, L"TsCap_PendOn", gTscPend ? (gTscPendClr ? 2UL : 1UL) : 0UL);
    PutU(Key, L"TsCap_PendSt", (ULONG)gTscPendSt);
    PutU(Key, L"TsCap_PendFailN", gTscPendFail);
    PutU(Key, L"TsCap_PendDirty", gTscPendDirty ? 1UL : 0UL);
    PutU(Key, L"TsCap_PendClrSt", (ULONG)gTscPendClrSt);
    PutU(Key, L"TsCap_TickN", gTscTickN);
    PutU(Key, L"TsCap_BadS", gTscBadS);
    PutU(Key, L"TsCap_BadMask", gTscSmp.BadMask);
    PutU(Key, L"TsCap_StuckSeen", gTscStuckSeen);
    PutU(Key, L"TsCap_FrozenS", gTscFrozenS);
    PutU(Key, L"TsCap_ActS", gTscActS);
    PutB(Key, L"TsCap_T", gTscSmp.T, sizeof(gTscSmp.T));
    PutB(Key, L"TsCap_Tmax", gTscTmax, sizeof(gTscTmax));
    PutB(Key, L"TsCap_LvlS", gTscLvlS, sizeof(gTscLvlS));
    PutB(Key, L"TsCap_Chg", gTscChg, sizeof(gTscChg));
    PutU(Key, L"TsCap_Calc", (gTscCap[2] << 16) | (gTscCap[1] << 8) | gTscCap[0]);
    d = (((ULONG)gTsCapIdx[2] & 0xFFUL) << 16) | (((ULONG)gTsCapIdx[1] & 0xFFUL) << 8) | ((ULONG)gTsCapIdx[0] & 0xFFUL);
    PutU(Key, L"TsCap_Eff", d);
    PutU(Key, L"TsCap_RbOk", gTscRbOk);
    PutU(Key, L"TsCap_RbBad", gTscRbBad);
    PutU(Key, L"TsCap_RbSkip", gTscRbSkip);
    PutU(Key, L"TsCap_RbLast", gTscRbLast);
    PutB(Key, L"TsCap_Pre", gTscPre, sizeof(gTscPre));
    PutB(Key, L"TsCap_Post", gTscPost, sizeof(gTscPost));
    PutU(Key, L"TsCap_RbkOk", gTscRbkOk);
    PutU(Key, L"TsCap_RbkBad", gTscRbkBad);
    PutU(Key, L"TsCap_RingPos", gTscRingPos);
    if (gTscRingPos != 0) PutB(Key, L"TsCap_Ring", gTscRing, sizeof(gTscRing));
}

#endif /* PIPAPEP_TSCAP_H */
