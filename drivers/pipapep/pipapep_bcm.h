// SPDX-License-Identifier: MIT
/*
 * pipapep_bcm.h -- 3.0.0.33, модуль «DDR/BCM» (NOTES §10.33; plans/ddr-bcm-design-20261215.md). Включається ОДИН раз у pipapep.c
 * після pipapep_adsp.h. Чиста логіка -- pepbcm.h (хост-тести test/bcmsim.c). Нових потоків/таймерів/DDI немає: усе -- у таймері
 * pipapep (1 с, PASSIVE). Сповіщення ядра (0x18, 0x27, 0x28) лише ставлять прапорці gBcm (Interlocked), без MMIO.
 *
 *   Services\pipapep\Parameters (читаються ЛИШЕ в DriverEntry; INF нічого з цього не ставить):
 *     BcmMode     відсутній / 0 / будь-що, крім 1 і 2 => gBcm.On = 0: жоден рядок модуля не виконується (=> поведінка 3.0.0.32).
 *                 1 -- раз на бут (не раніше BCM_DELAY_MS): cmd-db (SH4/SH0/MC0/ACV: адреси, unit/width/vcd), RSC DRV_ID/CFG,
 *                      стан TCS1, «поточні голоси» (адреси BCM у командах TCS0..8), план слів трьох рівнів. ЛИШЕ ЧИТАННЯ.
 *                 2 -- як 1, потім запис голосів у TCS1, але ЛИШЕ коли ще й BcmWriteOk = 1 (подвійне блокування);
 *                      без BcmWriteOk = 1 -- лише 1 (Bcm_Why = NOWR).
 *     BcmWriteOk  1 -- дозвіл запису (разом з BcmMode 2). Будь-що інше => записів немає.
 *     BcmFixLvl   0 floor 1017 / 1 normal 2092 (типово) / 2 perf 2736 (лише з BcmPerfTop = 1).
 *     BcmPerfTop  1 -- дозволити рівень 2736 МГц (LPDDR5 на pipa не підтверджено: типово 0).
 *     BcmT1 / BcmT2 / BcmHyst / BcmMinS  -- кап TSENS (°C*10; типово 750 / 800 / 50 / 10 тіків).
 *     Bcm_AutoKill (пише драйвер) -- 1 => модуль нічого не робить, доки людина не поставить 0.
 *   Bcm_Pend=1 (з ZwFlushKey) ДО першого MMIO (dry) і ДО першого запису; знімається через BCM_CONFIRM_MS після dry (режим 1) /
 *   через BCM_PEND_WR_MS після озброєння без помилок (режим 2). Старт з Bcm_Pend != 0 => Bcm_AutoKill=1 (бут із модулем упав).
 *
 * !!! ЗАПИС (BcmMode 2 + BcmWriteOk 1) ПОТРЕБУЄ рев'ю opus, бенчмарку Windows і Y власника. Код зібрано, але заблоковано подвійно. !!!
 *
 * Вимкнути: reg add HKLM\SYSTEM\CurrentControlSet\Services\pipapep\Parameters /v BcmMode /t REG_DWORD /d 0 /f (і BcmWriteOk 0).
 * Запис -- ЛИШЕ TCS1 APPS RSC DRV2 (0x18220FA0..) і DRV IRQ_CLEAR значенням 0x2 (біт TCS1); TCS0/2..8, PMIC, SPMI -- ніколи.
 */
#ifndef PIPAPEP_BCM_H
#define PIPAPEP_BCM_H

#define BCM_DELAY_MS     120000UL        /* dry -- не раніше, від DriverEntry */
#define BCM_CONFIRM_MS   60000UL         /* після dry (режим 1) => Bcm_Pend = 0 */
#define BCM_PEND_WR_MS   600000UL        /* після озброєння без помилок (режим 2) => Bcm_Pend = 0 */
#define BCM_DOWN_TICKS   3UL             /* вниз (не тепловий) -- лише після 3 тіків поспіль нижчої цілі */
#define BCM_STALE_100NS  (3LL * 10000000LL)   /* TSENS старіший за 3 с => поганий тік */
#define BCM_TAG          'mcBP'
#define BCM_FS_POWER     (FS_D0EXIT | FS_SYSSTATE | FS_UNLOAD | FS_SPIN)
#define BCM_MEM_TS       1u              /* mem-thermal: tsens1 #3 (sm8250.dtsi:6929-6932) */
#define BCM_MEM_SENSOR   3u

#define BCM_W_OFF        1UL
#define BCM_W_KILL       2UL
#define BCM_W_WAIT       3UL
#define BCM_W_PEND       5UL             /* Bcm_Pend не записався */
#define BCM_W_DRY        6UL             /* dry зроблено (режим 1 -- кінцевий стан) */
#define BCM_W_ONE        7UL             /* діє RpmhMode / EpssMode */
#define BCM_W_NOWR       8UL             /* режим 2 без BcmWriteOk = 1 */
#define BCM_W_DIRTY      9UL             /* dry не чистий: записів не буде */
#define BCM_W_MAP        11UL
#define BCM_W_LIVE       12UL            /* озброєно, голоси пишуться */
#define BCM_W_SYS        13UL            /* 0x27 без 0x28: чекаємо */
#define BCM_W_ERR        15UL            /* засувка помилки => AutoKill */
#define BCM_W_STOP       17UL            /* D0Exit / FailSafe */

typedef struct _BCM_SCR {
    unsigned int Hdr[RPDB_HDR_BYTES / 4];
    RPDB_REC     Rec[RPDB_REC_MAX];
} BCM_SCR;

static ULONG    gBcmMode = 0, gBcmWriteOk = 0, gBcmFixLvl = 1, gBcmPerfTop = 0, gBcmKillPar = 0, gBcmPendPrev = 0, gBcmFails = 0;
static ULONG    gBcmWhy = BCM_W_OFF, gBcmSeh = 0, gBcmMapRc = 0, gBcmDryMs = 0, gBcmArmMs = 0, gBcmCeil = BCM_LVL_FLOOR;
static ULONG    gBcmTarget = BCM_LVL_FLOOR, gBcmDownN = 0, gBcmTmemRaw = 0, gBcmCapRaw = 0;
static LONG     gBcmTmax = 0;
static BOOLEAN  gBcmKillNow = FALSE, gBcmDryDone = FALSE, gBcmLive = FALSE, gBcmPend = FALSE, gBcmStop = FALSE;
static NTSTATUS gBcmPendSt = PEP_NOT_TRIED, gBcmClrSt = PEP_NOT_TRIED, gBcmKillSt = PEP_NOT_TRIED;
static volatile LONG gBcmDirty = 0;
static volatile ULONG *gBcmMap[BCM_W_N];
static ULONG    gBcmMapLen[BCM_W_N];
static BCM_ST   gBcmDry, gBcmSt;
static BCM_CAP  gBcmCap;

static VOID BcmTouch(VOID)
{
    InterlockedExchange(&gBcmDirty, 2);
    InterlockedExchange(&gFlushNow, 1);
}

static VOID BcmSetWhy(_In_ ULONG Why)
{
    if (gBcmWhy == Why) return;
    gBcmWhy = Why;
    BcmTouch();
}

/* ---------------- параметри (DriverEntry, PepReadParameters) ---------------- */
static VOID BcmReadParameters(_In_ WDFKEY Key)
{
    DECLARE_CONST_UNICODE_STRING(nMode, L"BcmMode");
    DECLARE_CONST_UNICODE_STRING(nWr, L"BcmWriteOk");
    DECLARE_CONST_UNICODE_STRING(nLvl, L"BcmFixLvl");
    DECLARE_CONST_UNICODE_STRING(nTop, L"BcmPerfTop");
    DECLARE_CONST_UNICODE_STRING(nT1, L"BcmT1");
    DECLARE_CONST_UNICODE_STRING(nT2, L"BcmT2");
    DECLARE_CONST_UNICODE_STRING(nHy, L"BcmHyst");
    DECLARE_CONST_UNICODE_STRING(nMs, L"BcmMinS");
    DECLARE_CONST_UNICODE_STRING(nKill, L"Bcm_AutoKill");
    DECLARE_CONST_UNICODE_STRING(nPend, L"Bcm_Pend");
    DECLARE_CONST_UNICODE_STRING(nFails, L"Bcm_Fails");
    ULONG v = 0, t1 = 0, t2 = 0, hy = 0, ms = 0;
    BOOLEAN h1, h2, hh, hm;

    gBcmMode = NT_SUCCESS(WdfRegistryQueryULong(Key, &nMode, &v)) ? v : 0UL;
    if (!BcmModeOn(gBcmMode)) {                              /* вимкнено: більше НІЧОГО не читаємо і не робимо */
        gBcm.On = 0;
        return;
    }
    v = 0;
    gBcmWriteOk = (NT_SUCCESS(WdfRegistryQueryULong(Key, &nWr, &v)) && v == 1) ? 1UL : 0UL;
    v = 1;
    gBcmFixLvl = NT_SUCCESS(WdfRegistryQueryULong(Key, &nLvl, &v)) ? v : 1UL;
    v = 0;
    gBcmPerfTop = (NT_SUCCESS(WdfRegistryQueryULong(Key, &nTop, &v)) && v == 1) ? 1UL : 0UL;
    v = 0;
    gBcmKillPar = NT_SUCCESS(WdfRegistryQueryULong(Key, &nKill, &v)) ? v : 0UL;
    v = 0;
    if (NT_SUCCESS(WdfRegistryQueryULong(Key, &nPend, &v))) gBcmPendPrev = v;
    v = 0;
    if (NT_SUCCESS(WdfRegistryQueryULong(Key, &nFails, &v))) gBcmFails = v;
    h1 = NT_SUCCESS(WdfRegistryQueryULong(Key, &nT1, &t1));
    h2 = NT_SUCCESS(WdfRegistryQueryULong(Key, &nT2, &t2));
    hh = NT_SUCCESS(WdfRegistryQueryULong(Key, &nHy, &hy));
    hm = NT_SUCCESS(WdfRegistryQueryULong(Key, &nMs, &ms));
    BcmCapInit(&gBcmCap, h1, t1, h2, t2, hh, hy, hm, ms);
    gBcm.On = 1;
}

/* Bcm_Pend знімаємо ОСТАННІМ і лише коли Bcm_AutoKill записався. Заліза не чіпає. */
static VOID BcmKill(_In_ BOOLEAN Entry)
{
    ULONG z = 0, one = 1;

    if (!gBcm.On || gBcmKillNow) return;
    gBcmKillNow = TRUE;
    gBcmWhy = (gBcmWhy == BCM_W_ERR) ? BCM_W_ERR : BCM_W_KILL;
    gBcmFails++;
    (VOID)PepParamPutEx(L"Bcm_Fails", REG_DWORD, &gBcmFails, sizeof(gBcmFails), Entry);
    gBcmKillSt = PepParamPutEx(L"Bcm_AutoKill", REG_DWORD, &one, sizeof(one), Entry);
    if (NT_SUCCESS(gBcmKillSt)) {
        gBcmClrSt = PepParamPutEx(L"Bcm_Pend", REG_DWORD, &z, sizeof(z), Entry);
        if (NT_SUCCESS(gBcmClrSt)) gBcmPend = FALSE;
    }
    BcmTouch();
}

/* DriverEntry після AdEntry: без MMIO. */
static VOID BcmEntry(VOID)
{
    if (!gBcm.On) return;
    if (gBcmPendPrev != 0) BcmKill(TRUE);
}

static VOID BcmPendSet(VOID)
{
    ULONG one = 1;

    gBcmPend = TRUE;                                         /* і якщо flush не вдався: значення вже може бути у вулику */
    gBcmPendSt = PepParamPut(L"Bcm_Pend", REG_DWORD, &one, sizeof(one));
}

static VOID BcmPendClear(VOID)
{
    ULONG z = 0;

    gBcmClrSt = PepParamPut(L"Bcm_Pend", REG_DWORD, &z, sizeof(z));
    if (NT_SUCCESS(gBcmClrSt)) gBcmPend = FALSE;
}

/* ---------------- доступ до заліза ---------------- */
/* __try ловить лише помилку трансляції; SError / external abort ARM64 -- bugcheck, від нього лише маркер Bcm_Pend. */
static int BcmIoRd(void *Ctx, unsigned int Win, unsigned int Off, unsigned int *Val)
{
    volatile ULONG *b = (Win < BCM_W_N) ? gBcmMap[Win] : NULL;

    UNREFERENCED_PARAMETER(Ctx);
    if (b == NULL || Off >= gBcmMapLen[Win] || (Off & 3u) != 0) return 0;
    __try {
        *Val = READ_REGISTER_ULONG(b + Off / 4u);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        gBcmSeh = (ULONG)GetExceptionCode();
        return 0;
    }
    return 1;
}

/* ЄДИНЕ місце запису в залізо в модулі. Рубежі після BcmWr/BcmWlOk: повторна BcmWlOk (лише TCS1 + IRQ_CLEAR 0x2), вікно RSC
 * відображене RW (лише BcmArm), gBcmLive, режим 2, BcmWriteOk 1. ПОТРЕБУЄ рев'ю opus, бенчмарку Windows і Y власника. */
static int BcmIoWr(void *Ctx, unsigned int Win, unsigned int Off, unsigned int Val)
{
    volatile ULONG *b = (Win == BCM_W_RSC) ? gBcmMap[BCM_W_RSC] : NULL;

    UNREFERENCED_PARAMETER(Ctx);
    if (!gBcm.On || !gBcmLive || gBcmMode != 2 || gBcmWriteOk != 1) return 0;
    if (b == NULL || Off >= BCM_RSC_WR_BYTES || !BcmWlOk(Win, Off, BCM_ACC_WR, Val)) return 0;
    __try {
        WRITE_REGISTER_ULONG(b + Off / 4u, Val);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        gBcmSeh = (ULONG)GetExceptionCode();
        return 0;
    }
    return 1;
}

static void BcmIoWait(void *Ctx, unsigned int Us)
{
    UNREFERENCED_PARAMETER(Ctx);
    KeStallExecutionProcessor(Us);
}

static const BCM_IO gBcmIoRo = { NULL, BcmIoRd, NULL, BcmIoWait };      /* dry: функції запису немає взагалі */
static const BCM_IO gBcmIoRw = { NULL, BcmIoRd, BcmIoWr, BcmIoWait };

static VOID BcmUnmap(_In_ ULONG Win)
{
    if (gBcmMap[Win] != NULL) MmUnmapIoSpace((PVOID)gBcmMap[Win], gBcmMapLen[Win]);
    gBcmMap[Win] = NULL;
    gBcmMapLen[Win] = 0;
}

/* ---------------- dry (режими 1 і 2): маркер, відображення READONLY, читання, план ---------------- */
static VOID BcmDry(VOID)
{
    PHYSICAL_ADDRESS pa;
    BCM_SCR *scr;

    if (gBcmDryDone) return;
    BcmPendSet();
    if (!NT_SUCCESS(gBcmPendSt)) {
        BcmSetWhy(BCM_W_PEND);
        return;
    }
    gBcmDryDone = TRUE;                                      /* раз на бут, хай чим скінчиться */
    gBcmDryMs = PepNowMs();
    BcmInit(&gBcmDry, &gBcmIoRo, 0);
    gBcmMapRc = RpRamCheck();                                /* cmd-db не в RAM Windows (pipapep_rpmh.h) */
    scr = (gBcmMapRc == 0) ? (BCM_SCR *)ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*scr), BCM_TAG) : NULL;
    if (scr == NULL) {
        if (gBcmMapRc == 0) gBcmMapRc = RP_RC_POOL;
        BcmSetWhy(BCM_W_MAP);
        return;
    }
    pa.QuadPart = (LONGLONG)BCM_CMDDB_PHYS;
    gBcmMap[BCM_W_CMDDB] = (volatile ULONG *)MmMapIoSpaceEx(pa, BCM_CMDDB_BYTES, PAGE_READONLY | PAGE_NOCACHE);
    gBcmMapLen[BCM_W_CMDDB] = BCM_CMDDB_BYTES;
    pa.QuadPart = (LONGLONG)BCM_RSC_PHYS;
    gBcmMap[BCM_W_RSC] = (volatile ULONG *)MmMapIoSpaceEx(pa, BCM_RSC_RD_BYTES, PAGE_READONLY | PAGE_NOCACHE);
    gBcmMapLen[BCM_W_RSC] = BCM_RSC_RD_BYTES;
    if (gBcmMap[BCM_W_CMDDB] == NULL || gBcmMap[BCM_W_RSC] == NULL) {
        BcmUnmap(BCM_W_CMDDB);
        BcmUnmap(BCM_W_RSC);
        ExFreePool(scr);
        gBcmMapRc = RP_RC_MAP;
        BcmSetWhy(BCM_W_MAP);
        return;
    }
    if (BcmDbScan(&gBcmDry, scr->Hdr, scr->Rec) && BcmRscCheck(&gBcmDry) && BcmReadState(&gBcmDry) && BcmPlan(&gBcmDry)) {
        (VOID)BcmApply(&gBcmDry, BCM_LVL_NORMAL);           /* Live 0: лише план записів (Bcm_Dry.Plan) */
    }
    BcmUnmap(BCM_W_CMDDB);
    BcmUnmap(BCM_W_RSC);
    ExFreePool(scr);
    if (gBcmSeh != 0) {                                      /* виняток під час читання => авто-kill одразу */
        gBcmWhy = BCM_W_ERR;
        BcmKill(FALSE);
        return;
    }
    BcmSetWhy(BCM_W_DRY);
    BcmTouch();
}

static BOOLEAN BcmDryClean(VOID)
{
    const BCM_P *p = &gBcmDry.P;
    return (BOOLEAN)(p->DbOk != 0 && p->RscOk != 0 && p->PlanOk != 0 && p->ErrAll == 0 && p->ErrT == 0 && p->PlanN != 0);
}

/* ---------------- озброєння запису (лише режим 2 + BcmWriteOk 1) ---------------- */
/* ПОТРЕБУЄ рев'ю opus, бенчмарку Windows і Y власника. */
static BOOLEAN BcmArm(VOID)
{
    PHYSICAL_ADDRESS pa;
    ULONG k;

    if (gBcmLive) return TRUE;
    if (gBcmMode != 2 || gBcmWriteOk != 1) {
        BcmSetWhy(BCM_W_NOWR);
        return FALSE;
    }
    if (!gBcmDryDone || gBcmKillNow || !BcmDryClean()) {
        BcmSetWhy(gBcmKillNow ? gBcmWhy : BCM_W_DIRTY);
        return FALSE;
    }
    if (!gBcmPend) BcmPendSet();                             /* жодного запису без маркера на диску */
    if (!gBcmPend || !NT_SUCCESS(gBcmPendSt)) {
        BcmSetWhy(BCM_W_PEND);
        return FALSE;
    }
    pa.QuadPart = (LONGLONG)BCM_RSC_PHYS;
    gBcmMap[BCM_W_RSC] = (volatile ULONG *)MmMapIoSpaceEx(pa, BCM_RSC_WR_BYTES, PAGE_READWRITE | PAGE_NOCACHE);
    gBcmMapLen[BCM_W_RSC] = BCM_RSC_WR_BYTES;
    if (gBcmMap[BCM_W_RSC] == NULL) {
        gBcmMapLen[BCM_W_RSC] = 0;
        gBcmMapRc = RP_RC_MAP;
        BcmSetWhy(BCM_W_MAP);
        return FALSE;
    }
    BcmInit(&gBcmSt, &gBcmIoRw, 1);
    gBcmSt.P.DbRc = gBcmDry.P.DbRc;
    gBcmSt.P.DbOk = gBcmDry.P.DbOk;
    for (k = 0; k < BCM_N; k++) {
        gBcmSt.P.Addr[k] = gBcmDry.P.Addr[k];
        gBcmSt.P.Unit[k] = gBcmDry.P.Unit[k];
        gBcmSt.P.Width[k] = gBcmDry.P.Width[k];
        gBcmSt.P.Vcd[k] = gBcmDry.P.Vcd[k];
        gBcmSt.P.AuxLen[k] = gBcmDry.P.AuxLen[k];
    }
    gBcmLive = TRUE;
    gBcmArmMs = PepNowMs();
    if (!BcmRscCheck(&gBcmSt) || !BcmPlan(&gBcmSt)) {        /* RSC ще раз (тепер через RW-відображення), той самий план */
        gBcmWhy = BCM_W_ERR;
        BcmKill(FALSE);
        return FALSE;
    }
    BcmSetWhy(BCM_W_LIVE);
    return TRUE;
}

/* ---------------- TSENS => стеля (лише читання глобальних значень PepThermal; свого MMIO немає) ---------------- */
static VOID BcmCapTick(VOID)
{
    LONG t = (LONG)0x80000000, m;
    ULONG d, raw, valid = 1;

    if ((LONG64)KeQueryInterruptTime() - gThermOkTime > BCM_STALE_100NS || gTsBadRun != 0) valid = 0;
    for (d = 0; d < EPSS_DOMAINS; d++) {
        m = gTsDom[d];
        if (m == (LONG)0x80000000) valid = 0;
        else if (m > t) t = m;
    }
    raw = gTsRaw[BCM_MEM_TS][BCM_MEM_SENSOR];                /* mem-thermal: STATUS як Sn_STATUS (11:0 °C*10, b21 valid) */
    gBcmTmemRaw = raw;
    if ((raw & TSENS_VALID) == 0) {
        valid = 0;
    } else {
        m = (LONG)(raw & 0xFFFUL);
        if ((m & 0x800) != 0) m -= 0x1000;
        if (m < TSENS_T_MIN || m > TSENS_T_MAX) valid = 0;
        else if (m > t) t = m;
    }
    gBcmTmax = t;
    m = (LONG)BcmCapStep(&gBcmCap, valid, (int)t);
    if ((ULONG)m != gBcmCeil) BcmTouch();
    gBcmCeil = (ULONG)m;
}

/* ---------------- зупинка ---------------- */
/* D0Exit (PASSIVE): лише засувка (нових записів до ребуту немає). Заліза не чіпає. */
static VOID BcmD0Exit(VOID)
{
    if (!gBcm.On) return;
    gBcmStop = TRUE;
    BcmTouch();
}

static VOID BcmAfter(VOID)
{
    if (gBcmLive && (gBcmSt.P.ErrAll != 0 || gBcmSt.P.ErrT != 0) && !gBcmKillNow) {
        gBcmWhy = BCM_W_ERR;
        BcmKill(FALSE);
    }
    BcmTouch();
}

/* ---------------- тік (PepEvtTimer, PASSIVE, після EpsTick) ---------------- */
static VOID BcmTick(VOID)
{
    ULONG one = 1, now, tgt;

    if (!gBcm.On) return;
    if (gBcmKillNow) {                                       /* kill не на диску => повторюємо */
        if (!NT_SUCCESS(gBcmKillSt)) {
            gBcmKillSt = PepParamPut(L"Bcm_AutoKill", REG_DWORD, &one, sizeof(one));
            if (NT_SUCCESS(gBcmKillSt)) {
                BcmPendClear();
                BcmTouch();
            }
        }
        return;
    }
    if (gBcmKillPar != 0) {
        BcmSetWhy(BCM_W_KILL);
        return;
    }
    if (gBcmStop) {
        BcmSetWhy(BCM_W_STOP);
        return;
    }
    if (((ULONG)gFailSafe & ~BCM_FS_POWER) != 0) {
        gBcmStop = TRUE;
        BcmSetWhy(BCM_W_STOP);
        return;
    }
    if (gClean != 0 || gNoMmio != 0) return;                 /* сон / вимкнення: жодного MMIO з тіку */
    BcmCapTick();                                            /* і в режимі 1: стеля в журнал */
    now = PepNowMs();
    if (gBcmPend && gBcmDryDone && !gBcmLive && now - gBcmDryMs >= BCM_CONFIRM_MS) BcmPendClear();
    if (gBcmPend && gBcmLive && gBcmSt.P.ErrAll == 0 && gBcmSt.P.ErrT == 0 && now - gBcmArmMs >= BCM_PEND_WR_MS) BcmPendClear();
    if (!gBcmDryDone) {
        if ((LONG64)KeQueryInterruptTime() - gDrvStart < (LONG64)BCM_DELAY_MS * 10000) {
            BcmSetWhy(BCM_W_WAIT);
            return;
        }
        BcmDry();
        return;
    }
    if (gBcmMode != 2) return;
    if (gBcmWriteOk != 1) {
        BcmSetWhy(BCM_W_NOWR);
        return;
    }
    if (gRpMode != 0 || gEpsMode != 0) {                     /* один ризиковий модуль RSC/EPSS за раз */
        BcmSetWhy(BCM_W_ONE);
        return;
    }
    if (gBcm.Sys != 0) {
        BcmSetWhy(BCM_W_SYS);
        return;
    }
    if (!gBcmLive && !BcmArm()) return;
    tgt = BcmTarget(gBcmFixLvl, gBcmPerfTop, (ULONG)gBcm.Epoch, gBcmCeil);
    gBcmTarget = tgt;
    if (tgt == gBcmSt.P.Hw) {
        gBcmDownN = 0;
        return;
    }
    /* спуск не через кап (стеля не нижча за поточний рівень) -- лише після BCM_DOWN_TICKS тіків поспіль; тепловий -- одразу */
    if (gBcmSt.P.Hw != BCM_HW_NONE && tgt < gBcmSt.P.Hw && gBcmSt.P.Hw <= gBcmCeil && ++gBcmDownN < BCM_DOWN_TICKS) return;
    gBcmDownN = 0;
    (VOID)BcmApply(&gBcmSt, tgt);
    BcmAfter();
}

/* ---------------- журнал (PepFlushLocked, PASSIVE) ---------------- */
static VOID BcmFlush(_In_ WDFKEY Key)
{
    if (!gBcm.On) return;
    if (InterlockedCompareExchange(&gBcmDirty, 0, 0) <= 0 && (gTick % 10) != 0) return;
    if (InterlockedCompareExchange(&gBcmDirty, 0, 0) > 0) InterlockedDecrement(&gBcmDirty);
    PutU(Key, L"Bcm_Mode", gBcmMode);
    PutU(Key, L"Bcm_WriteOk", gBcmWriteOk);
    PutU(Key, L"Bcm_Why", gBcmWhy);
    PutU(Key, L"Bcm_Live", (ULONG)gBcmLive);
    PutU(Key, L"Bcm_MapRc", gBcmMapRc);
    PutU(Key, L"Bcm_Seh", gBcmSeh);
    PutU(Key, L"Bcm_PendPrev", gBcmPendPrev);
    PutU(Key, L"Bcm_PendSt", (ULONG)gBcmPendSt);
    PutU(Key, L"Bcm_PendNow", (ULONG)gBcmPend);
    PutU(Key, L"Bcm_ClrSt", (ULONG)gBcmClrSt);
    PutU(Key, L"Bcm_KillNow", (ULONG)gBcmKillNow);
    PutU(Key, L"Bcm_KillSt", (ULONG)gBcmKillSt);
    PutU(Key, L"Bcm_Stop", (ULONG)gBcmStop);
    PutU(Key, L"Bcm_Ceil", gBcmCeil);
    PutU(Key, L"Bcm_Target", gBcmTarget);
    PutU(Key, L"Bcm_Tmax", (ULONG)gBcmTmax);                 /* °C*10 */
    PutU(Key, L"Bcm_TmemRaw", gBcmTmemRaw);
    PutU(Key, L"Bcm_Sys", ((ULONG)gBcm.Sys) | ((ULONG)gBcm.SysN << 8));
    PutU(Key, L"Bcm_Epoch", ((ULONG)gBcm.Epoch) | ((ULONG)gBcm.EpochN << 8));
    PutB(Key, L"Bcm_Cap", &gBcmCap, sizeof(gBcmCap));
    if (gBcmDryDone) PutB(Key, L"Bcm_Dry", &gBcmDry.P, sizeof(gBcmDry.P));
    if (gBcmLive) {
        PutU(Key, L"Bcm_Hw", gBcmSt.P.Hw);
        PutB(Key, L"Bcm_St", &gBcmSt.P, sizeof(gBcmSt.P));
    }
}

#endif /* PIPAPEP_BCM_H */
