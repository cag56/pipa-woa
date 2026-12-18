// SPDX-License-Identifier: MIT
/*
 * pipapep_rpmh.h -- 3.0.0.25, модуль 1 «cmd-db + RPMh» (NOTES §10.25). Включається ОДИН раз у pipapep.c після pipapep_qc.h.
 * Чиста логіка розбору -- rpmh_core.h (хост-тести test/rpmhtest.c). Драйвер НОВИХ потоків, таймерів і DDI не створює: усе --
 * у наявному таймері pipapep (1 с, PASSIVE).
 *
 *   Services\pipapep\Parameters\RpmhMode (REG_DWORD, типово 0; перечитується на льоту раз на QC_POLL_TICKS):
 *     0 -- вимкнено: жодного відображення, MMIO, пулу, значень Rpmh_* у Device Parameters. Лишаються читання RpmhMode раз
 *          на 5 с і одне читання Rpmh_Pend у DriverEntry.
 *     1 -- раз на бут, не раніше RP_DELAY_MS: прочитати cmd-db (0x80860000/0x20000, READONLY|NOCACHE) і записати список.
 *     2 (голоси) і все інше -- ВІДМОВА (Rpmh_Why=4): у цій збірці немає ні коду голосів, ні відображення RSC.
 *   Пише драйвер: Rpmh_Pend (маркер «почато»), Rpmh_AutoKill (1 => модуль не діє, доки людина не поставить 0), Rpmh_Fails.
 *
 * Запобіжник: Rpmh_Pend=1 з ZwFlushKey -- ДО відображення (не записалось => нічого не робимо, повтор наступного тіку);
 * 0 -- через RP_CONFIRM_MS після читання або при чистому вимкненні. Старт з Rpmh_Pend != 0 => бут з читанням впав =>
 * Rpmh_AutoKill=1, Rpmh_Fails+1. Виняток під час читання (SEH) => той самий авто-kill одразу.
 * SEH ловить лише помилку трансляції VA; SError / зовнішній abort від XPU не ловиться нічим -- для нього маркер.
 *
 * NOCACHE обов'язково: Linux відображає cmd-db як WC, не WB, бо XPU може прийняти витіснення чистого рядка кешу за запис у
 * захищену область (secure interrupt). Запасного кешованого чи RW-відображення немає.
 * RSC (0x18200000..0x1822FFFF), TCS, PDC, GCC, TLMM, SPMI модуль НЕ чіпає взагалі.
 */
#include "rpmh_core.h"

#define RP_DB_PHYS       0x80860000ULL   /* живий DT pipa: /reserved-memory/memory@80860000, qcom,cmd-db, no-map */
#define RP_DB_BYTES      0x20000UL
#define RP_DELAY_MS      120000UL        /* після DriverEntry */
#define RP_CONFIRM_MS    60000UL         /* після читання => Rpmh_Pend=0 */
#define RP_BUDGET_US     50000ULL        /* стеля часу одного читання */
#define RP_TAG           'mhRP'

#define RP_RC_NONE       0xFFFFFFFFUL    /* ще не читали в цьому буті */
#define RP_RC_RAM        0x80UL          /* діапазон перетинається з RAM Windows */
#define RP_RC_NOMAP      0x81UL          /* карту фізичної пам'яті не отримано */
#define RP_RC_MAP        0x82UL          /* MmMapIoSpaceEx = NULL */
#define RP_RC_POOL       0x83UL
#define RP_RC_SEH        0x84UL

#define RP_WHY_OFF       1UL
#define RP_WHY_KILL      2UL
#define RP_WHY_WAIT      3UL
#define RP_WHY_MODE      4UL             /* RpmhMode >= 2: голосів у збірці немає */
#define RP_WHY_PEND      5UL             /* Rpmh_Pend не записався на диск */
#define RP_WHY_DONE      6UL             /* читання в цьому буті вже було (результат -- Rpmh_Rc) */

static VOID PutQ(_In_ WDFKEY Key, _In_ PCWSTR Name, _In_ LONG64 Val);   /* pipapep.c */
C_ASSERT(sizeof(RPDB_REC) == 28 && sizeof(RPDB_WANT) == 52 && sizeof(RPDB_STAT) == 80);

/* Лише запит «що є в cmd-db». smpf2 (PM8009) у DT pipa НЕМАЄ: рядок тут саме щоб модуль сказав N=0 або N>0. */
static const CHAR gRpNames[][9] = {
    "smpa4", "smpa5", "smpa6", "smpc8", "ldoa16", "ldoa5", "ldoa9", "smpf2",
    "gfx.lvl", "cx.lvl", "mx.lvl", "mmcx.lvl", "lcx.lvl", "lmx.lvl", "xo.lvl",
    "MC0", "SH0", "ACV", "CN0", "CE0", "QUP0"
};
#define RP_WANT_N        ARRAYSIZE(gRpNames)

typedef struct _RP_OUT {                 /* nonpaged, лише після ввімкнення */
    ULONG     Hdr[RPDB_HDR_BYTES / 4];
    RPDB_STAT St;
    RPDB_WANT Want[RP_WANT_N];
    RPDB_REC  Rec[RPDB_REC_MAX];
} RP_OUT;
typedef struct _RP_RDCTX { volatile ULONG *Map; LONG64 End; } RP_RDCTX;

static ULONG    gRpMode = 0, gRpKillPar = 0, gRpPendPrev = 0, gRpFails = 0;
static ULONG    gRpWhy = RP_WHY_OFF, gRpRc = RP_RC_NONE, gRpSeh = 0, gRpUs = 0, gRpRunMs = 0;
static LONG64   gRpUtc = 0;
static BOOLEAN  gRpEver = FALSE, gRpKillNow = FALSE, gRpDone = FALSE, gRpPend = FALSE;
static NTSTATUS gRpPendSt = PEP_NOT_TRIED, gRpClrSt = PEP_NOT_TRIED, gRpKillSt = PEP_NOT_TRIED;
static volatile LONG gRpDirty = 0;       /* скільки ще флашів писати Rpmh_* */
static RP_OUT  *gRpOut = NULL;
static volatile LONG gRpShut = 0, gRpBusy = 0;   /* RpShutdown почався / RpTick між маркером і кінцем читання */

static VOID RpTouch(VOID)
{
    gRpEver = TRUE;
    InterlockedExchange(&gRpDirty, 2);
    InterlockedExchange(&gFlushNow, 1);
}

static VOID RpSetWhy(_In_ ULONG Why)
{
    if (gRpWhy == Why) return;
    gRpWhy = Why;
    if (gRpEver) RpTouch();
}

/* ---------------- параметри ---------------- */
static VOID RpReadLive(_In_ WDFKEY Key)
{
    DECLARE_CONST_UNICODE_STRING(nMode, L"RpmhMode");
    DECLARE_CONST_UNICODE_STRING(nKill, L"Rpmh_AutoKill");
    ULONG v = 0, mode;

    mode = NT_SUCCESS(WdfRegistryQueryULong(Key, &nMode, &v)) ? v : 0UL;
    if (mode != gRpMode) {
        gRpMode = mode;
        RpTouch();
    }
    if (mode == 0) return;
    v = 0;
    gRpKillPar = NT_SUCCESS(WdfRegistryQueryULong(Key, &nKill, &v)) ? v : 0UL;
}

static VOID RpReadParameters(_In_ WDFKEY Key)
{
    DECLARE_CONST_UNICODE_STRING(nPend, L"Rpmh_Pend");
    DECLARE_CONST_UNICODE_STRING(nFails, L"Rpmh_Fails");
    ULONG v = 0;

    if (NT_SUCCESS(WdfRegistryQueryULong(Key, &nPend, &v))) gRpPendPrev = v;
    if (gRpPendPrev != 0) {
        v = 0;
        if (NT_SUCCESS(WdfRegistryQueryULong(Key, &nFails, &v))) gRpFails = v;
    }
    RpReadLive(Key);
}

/* Rpmh_Pend знімаємо ОСТАННІМ і лише коли Rpmh_AutoKill записався: інакше kill повториться на наступному старті. */
static VOID RpKill(_In_ BOOLEAN Entry)
{
    ULONG z = 0, one = 1;

    gRpKillNow = TRUE;                                       /* у цьому буті не знімається навіть Rpmh_AutoKill=0 */
    gRpWhy = RP_WHY_KILL;
    gRpFails++;
    (VOID)PepParamPutEx(L"Rpmh_Fails", REG_DWORD, &gRpFails, sizeof(gRpFails), Entry);
    gRpKillSt = PepParamPutEx(L"Rpmh_AutoKill", REG_DWORD, &one, sizeof(one), Entry);
    if (NT_SUCCESS(gRpKillSt)) {
        gRpClrSt = PepParamPutEx(L"Rpmh_Pend", REG_DWORD, &z, sizeof(z), Entry);
        if (NT_SUCCESS(gRpClrSt)) gRpPend = FALSE;
    }
    PcieRing(QC_EV_RPMH, gRpWhy, gRpFails, (ULONG)gRpKillSt);
    RpTouch();
}

/* DriverEntry після QcEntry: без MMIO; з Rpmh_Pend = 0 -- одразу вихід. */
static VOID RpEntry(VOID)
{
    if (gRpPendPrev != 0) RpKill(TRUE);
}

static VOID RpPendClear(VOID)
{
    ULONG z = 0;

    gRpClrSt = PepParamPut(L"Rpmh_Pend", REG_DWORD, &z, sizeof(z));
    if (NT_SUCCESS(gRpClrSt)) gRpPend = FALSE;
}

/* IRP_MJ_SHUTDOWN (PASSIVE): чисте вимкнення -- не причина для авто-kill. Незаписаний kill => маркер лишаємо.
 * gClean=1 ставлять уже після нас, тож власна засувка: нового читання не буде, розпочате зупиняє RpMmioRd, чекаємо його
 * <= 0,5 с. Не дочекались => маркер лишаємо (fail-safe: зайвий авто-kill, а не втрачений). */
static VOID RpShutdown(VOID)
{
    LARGE_INTEGER d;
    ULONG i;

    InterlockedExchange(&gRpShut, 1);
    d.QuadPart = -100000;                                    /* 10 мс */
    for (i = 0; i < 50 && InterlockedCompareExchange(&gRpBusy, 0, 0) != 0; i++) KeDelayExecutionThread(KernelMode, FALSE, &d);
    if (InterlockedCompareExchange(&gRpBusy, 0, 0) != 0) return;
    if (gRpPend && !gRpKillNow) RpPendClear();
}

/* ---------------- читання ---------------- */
/* 0 -- діапазон не належить RAM Windows. */
static ULONG RpRamCheck(VOID)
{
    PPHYSICAL_MEMORY_RANGE r = MmGetPhysicalMemoryRanges();
    ULONG i, rc = 0;

    if (r == NULL) return RP_RC_NOMAP;
    for (i = 0; r[i].BaseAddress.QuadPart != 0 || r[i].NumberOfBytes.QuadPart != 0; i++) {
        ULONG64 b = (ULONG64)r[i].BaseAddress.QuadPart, e = b + (ULONG64)r[i].NumberOfBytes.QuadPart;
        if (b < RP_DB_PHYS + RP_DB_BYTES && RP_DB_PHYS < e) rc = RP_RC_RAM;
    }
    ExFreePool(r);
    return rc;
}

/* Off/Words уже звірено з Size у RpRd. Час, вимкнення/сон -- відмова (RPDB_E_READ). */
static int RpMmioRd(void *Ctx, unsigned int Off, unsigned int *Dst, unsigned int Words)
{
    RP_RDCTX *c = (RP_RDCTX *)Ctx;
    unsigned int i;

    if (gRpShut != 0 || gClean != 0 || gNoMmio != 0 || KeQueryPerformanceCounter(NULL).QuadPart > c->End) return 0;
    for (i = 0; i < Words; i++) Dst[i] = READ_REGISTER_ULONG(c->Map + Off / 4u + i);
    return 1;
}

static VOID RpRun(VOID)
{
    PHYSICAL_ADDRESS pa;
    LARGE_INTEGER f, t0;
    RP_RDCTX c;
    ULONG i, j;

    gRpRc = RpRamCheck();
    if (gRpRc != 0) return;
    gRpOut = (RP_OUT *)ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*gRpOut), RP_TAG);   /* обнулено; до кінця буту */
    if (gRpOut == NULL) {
        gRpRc = RP_RC_POOL;
        return;
    }
    for (i = 0; i < RP_WANT_N; i++) {
        for (j = 0; j < 8 && gRpNames[i][j] != 0; j++) gRpOut->Want[i].Id[j] = (UCHAR)gRpNames[i][j];
    }
    pa.QuadPart = (LONGLONG)RP_DB_PHYS;
    c.Map = (volatile ULONG *)MmMapIoSpaceEx(pa, RP_DB_BYTES, PAGE_READONLY | PAGE_NOCACHE);
    if (c.Map == NULL) {
        gRpRc = RP_RC_MAP;
        return;
    }
    t0 = KeQueryPerformanceCounter(&f);
    c.End = t0.QuadPart + (LONG64)(RP_BUDGET_US * (ULONG64)f.QuadPart / 1000000ULL);
    __try {
        gRpRc = RpDbScan(RpMmioRd, &c, RP_DB_BYTES, (unsigned int *)gRpOut->Hdr, gRpOut->Rec, gRpOut->Want,
                         (unsigned int)RP_WANT_N, &gRpOut->St);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        gRpSeh = (ULONG)GetExceptionCode();
        gRpRc = RP_RC_SEH;
    }
    gRpUs = (ULONG)((ULONG64)(KeQueryPerformanceCounter(NULL).QuadPart - t0.QuadPart) * 1000000ULL / (ULONG64)f.QuadPart);
    MmUnmapIoSpace((PVOID)c.Map, RP_DB_BYTES);
}

/* Маркер, читання, підсумок. Лише з RpTick під gRpBusy. */
static VOID RpOnce(VOID)
{
    LARGE_INTEGER utc;
    ULONG one = 1;

    gRpPend = TRUE;                                          /* і якщо flush не вдався: значення вже може бути у вулику */
    gRpPendSt = PepParamPut(L"Rpmh_Pend", REG_DWORD, &one, sizeof(one));
    if (!NT_SUCCESS(gRpPendSt)) {
        RpSetWhy(RP_WHY_PEND);
        return;
    }
    RpRun();
    KeQuerySystemTimePrecise(&utc);
    gRpUtc = utc.QuadPart;
    gRpRunMs = PepNowMs();
    gRpDone = TRUE;
    if (gRpRc == RP_RC_SEH) {
        RpKill(FALSE);
        return;
    }
    gRpWhy = RP_WHY_DONE;
    PcieRing(QC_EV_RPMH, gRpWhy | (gRpRc << 8), (gRpOut != NULL) ? gRpOut->St.Total : 0UL,
             (gRpOut != NULL) ? (gRpOut->St.DupSame | (gRpOut->St.DupDiff << 16)) : 0UL);
    RpTouch();
}

/* PepEvtTimer, після QcTick (PASSIVE, один потік). */
static VOID RpTick(VOID)
{
    ULONG one = 1;

    if (gRpKillNow) {                                        /* kill не на диску => повторюємо; маркер лишається */
        if (!NT_SUCCESS(gRpKillSt)) {
            gRpKillSt = PepParamPut(L"Rpmh_AutoKill", REG_DWORD, &one, sizeof(one));
            if (NT_SUCCESS(gRpKillSt)) {
                RpPendClear();
                RpTouch();
            }
        }
        return;
    }
    if (gRpPend && gRpDone && PepNowMs() - gRpRunMs >= RP_CONFIRM_MS) {
        RpPendClear();                                       /* невдача => повтор наступного тіку */
        if (!gRpPend) RpTouch();
    }
    if (gRpMode == 0) {
        RpSetWhy(RP_WHY_OFF);
        return;
    }
    if (gRpMode != 1) {
        RpSetWhy(RP_WHY_MODE);
        return;
    }
    if (gRpKillPar != 0) {
        RpSetWhy(RP_WHY_KILL);
        return;
    }
    if (gRpDone) {
        RpSetWhy(RP_WHY_DONE);
        return;
    }
    if ((LONG64)KeQueryInterruptTime() - gDrvStart < (LONG64)RP_DELAY_MS * 10000) {
        RpSetWhy(RP_WHY_WAIT);
        return;
    }
    if (gClean != 0 || gNoMmio != 0) return;                 /* вимкнення / сон / fail-safe: жодного MMIO */
    InterlockedExchange(&gRpBusy, 1);                        /* спершу Busy, потім перевірка Shut (у RpShutdown -- навпаки) */
    if (InterlockedCompareExchange(&gRpShut, 0, 0) == 0) RpOnce();
    InterlockedExchange(&gRpBusy, 0);
}

/* PepFlushLocked (PASSIVE). Модуль ніколи не вмикали і kill не було => жодного значення. Далі -- по 2 флаші на подію. */
static VOID RpFlush(_In_ WDFKEY Key)
{
    if (!gRpEver || InterlockedCompareExchange(&gRpDirty, 0, 0) <= 0) return;
    InterlockedDecrement(&gRpDirty);
    PutU(Key, L"Rpmh_Mode", gRpMode);
    PutU(Key, L"Rpmh_Why", gRpWhy);
    PutU(Key, L"Rpmh_Rc", gRpRc);
    PutU(Key, L"Rpmh_VoteAllowed", 0UL);
    PutU(Key, L"Rpmh_Us", gRpUs);
    PutU(Key, L"Rpmh_RunMs", gRpRunMs);
    PutQ(Key, L"Rpmh_RunUtc", gRpUtc);                       /* 0 => результат нижче -- з попереднього буту */
    PutU(Key, L"Rpmh_Seh", gRpSeh);
    PutU(Key, L"Rpmh_PendPrev", gRpPendPrev);
    PutU(Key, L"Rpmh_PendSt", (ULONG)gRpPendSt);
    PutU(Key, L"Rpmh_PendNow", (ULONG)gRpPend);
    PutU(Key, L"Rpmh_ClrSt", (ULONG)gRpClrSt);
    PutU(Key, L"Rpmh_KillNow", (ULONG)gRpKillNow);
    PutU(Key, L"Rpmh_KillSt", (ULONG)gRpKillSt);
    if (!gRpDone || gRpOut == NULL) return;
    PutB(Key, L"Rpmh_Hdr", gRpOut->Hdr, sizeof(gRpOut->Hdr));
    PutB(Key, L"Rpmh_Stat", &gRpOut->St, sizeof(gRpOut->St));
    PutB(Key, L"Rpmh_Want", gRpOut->Want, sizeof(gRpOut->Want));
    if (gRpOut->St.Total != 0) PutB(Key, L"Rpmh_Tab", gRpOut->Rec, gRpOut->St.Total * (ULONG)sizeof(RPDB_REC));
}
