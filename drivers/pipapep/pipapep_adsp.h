// SPDX-License-Identifier: MIT
/*
 * pipapep_adsp.h -- 3.0.0.30, модуль 4 «ADSP rails»: AOP QMP load_state adsp on/off і голоси RPMh LCX/LMX (бут C плану звуку S1,
 * сервіс pepif v2 для pipadsp у буті E). NOTES §10.28. Включається ОДИН раз у pipapep.c після pipapep_epss.h. Чиста логіка --
 * pepadsp.h (хост-модель test/adspsim.c, мутанти test/adspmut.py). Нових потоків і таймерів немає: таймер pipapep (1 с, PASSIVE)
 * і потік викликача pepif; серіалізація -- KMUTEX gAdMx.
 *
 * Збірка (макроси компілятора; значень ключів у git НЕМАЄ):
 *   ADSP_WR_ALLOWED 0 (типово, звичайна збірка) -- у коді модуля НЕМАЄ функції запису (AdIoWr / WRITE_REGISTER_ULONG), відображення
 *     PAGE_READWRITE, відображення IPCC і тіла AdArm: усе це стоїть під #if ADSP_WR_ALLOWED. PA_IO.Wr = NULL, тож навіть помилка
 *     логіки з Live = 1 дала б PA_E_IO, а не запис. Режими 2 і 3 діють як 1 / без pepif.
 *   ADSP_WR_ALLOWED 1 -- лише окрема збірка після рев'ю, разом з ключем ззовні: -DADSP_TEST_KEY=0x... (бут C, режим 2) і / або
 *     -DADSP_SVC_KEY=0x... (бут E, режим 3). Ключ, якого не задано, дорівнює 0 => свого режиму запису в цій збірці немає (збірка
 *     бута C не може стати сервісом pepif). Без жодного ключа збірка з 1 не компілюється (#error).
 *
 *   Services\pipapep\Parameters\AdspMode (REG_DWORD, типово 0; читається ЛИШЕ в DriverEntry -- наживо режим не міняється, план §5):
 *     0 -- вимкнено: жодного відображення, MMIO, пулу, значень Adsp_*; pepif не віддається.
 *     1 -- dry, раз на бут, не раніше AD_DELAY_MS: відображення ЛИШЕ на читання (cmd-db, MSGRAM, сторінка RSC; IPCC не
 *          відображається), lcx.lvl/lmx.lvl з cmd-db, DRV_ID, стан каналу QMP, стан TCS0, план записів => Adsp_Dry.
 *     2 -- самоперевірка бута C: dry як у 1; реальні дії ЛИШЕ якщо збірка з ADSP_WR_ALLOWED 1 і ADSP_TEST_KEY != 0, AdspTestKey =
 *          ADSP_TEST_KEY (одноразовий: драйвер пише 0 з ZwFlushKey ДО першої дії) і dry чистий: повний handshake QMP, load_state
 *          on -> 10 с -> load_state off (у C немає Pin / Hold, тож off шлеться завжди), голос top/top -> 10 с -> Drop (обидві
 *          рейки в 0). Інакше діє як 1 (Adsp_Why 8 / 9 / 10).
 *     3 -- сервіс pepif v2 {5ceceab2-...} для pipadsp: віддається лише якщо збірка з ADSP_WR_ALLOWED 1 і ADSP_SVC_KEY != 0 і
 *          AdspSvcKey = ADSP_SVC_KEY (одноразовий так само); dry і RW-відображення -- при першому виклику.
 *     інше -- відмова (Adsp_Why = 4).
 *   AdspUpOk = 1 -- дозволити канал, де всі слова стану вже UP (без handshake). Типово 0: такий канал = відмова.
 *   Пише драйвер: Adsp_Pend (маркер), Adsp_AutoKill (1 => модуль не діє, доки людина не поставить 0), Adsp_Fails.
 *
 * Запобіжник: Adsp_Pend = 1 з ZwFlushKey ДО першого відображення; 0 -- через AD_CONFIRM_MS після dry, через AD_PEND_WR_MS після
 * останнього реального запису або при чистому вимкненні. Старт з Adsp_Pend != 0 => Adsp_AutoKill = 1, Adsp_Fails + 1.
 * Озброєння (AdArm) без маркера на диску неможливе: якщо його вже знято, він ставиться знову до стирання ключа; не записався --
 * дії немає (Adsp_Why 5). Маркер -- єдиний захист від SError / abort шини на ARM64: SEH (__try) їх не ловить, буде bugcheck.
 * Засувка помилки (Err*) => AutoKill одразу; сам AutoKill заліза НЕ чіпає.
 * Зняття: Drop і load_state off -- окремі операції; автозняття (обидві) лише на D0Exit і FailSafe і лише для клієнтів без
 * Pin/Hold. IRP_MJ_SHUTDOWN заліза не чіпає. Один ризиковий модуль на бут: з RpmhMode != 0 або EpssMode != 0 модуль чекає.
 * Зупинка (gAdStop) ставиться лише під gAdMx і до ребуту не знімається. Кожне рішення ДІЯТИ (dry, самоперевірка, зняття маркера,
 * виклик pepif) перевіряє gAdStop під gAdMx; читання без замка дозволене лише для відмови (TRUE уже не стане FALSE).
 * Адреси: лише вікна pepadsp.h (білий список PaWlOk). SEND_ID IPCC пише тільки цей модуль.
 *
 * 3.0.0.30 (гілка pep-mod-30, план pipadsp 0.3 Р1, NOTES §10.30): транспорт pepif. pipadsp шукає стек pipapep через
 *   IoGetDeviceInterfaces({5ceceab2-...}) і шле IRP_MN_QUERY_INTERFACE на вершину стека (AdQueryInterface -- без змін). Device
 *   interface реєструє AdDeviceAdd (PepEvtDeviceAdd, після WdfDeviceCreate) ЛИШЕ у збірці бута E (ADSP_WR_ALLOWED 1 і ADSP_SVC_KEY
 *   != 0; у типовій збірці і збірці бута C цього коду немає -- cc -E) і ЛИШЕ з AdspMode 3, правильним AdspSvcKey і без kill. Інакше
 *   інтерфейсу немає => pipadsp: STATUS_NOT_FOUND => ворота PEPIF, жодної дії. Поза AdspMode 3 модуль поводиться як у 3.0.0.29.
 */
#ifndef PIPAPEP_ADSP_H
#define PIPAPEP_ADSP_H

#include "pepadsp.h"

#ifndef ADSP_WR_ALLOWED
#define ADSP_WR_ALLOWED  0               /* 1 -- лише окрема збірка бута C / E після рев'ю */
#endif
/* Ключі -- лише ззовні (-DADSP_TEST_KEY=0x... / -DADSP_SVC_KEY=0x...: випадкове число з BUILD-INFO збірки, у git його немає).
 * Не задано => 0 => цього режиму запису в збірці немає. Типових «відомих» ключів у коді немає. */
#ifndef ADSP_TEST_KEY
#define ADSP_TEST_KEY    0
#endif
#ifndef ADSP_SVC_KEY
#define ADSP_SVC_KEY     0
#endif
#if ADSP_WR_ALLOWED && (ADSP_TEST_KEY) == 0 && (ADSP_SVC_KEY) == 0
#error "ADSP_WR_ALLOWED 1 needs a random non-zero ADSP_TEST_KEY or ADSP_SVC_KEY passed from outside git (NOTES 10.28.8)"
#endif

#define AD_DELAY_MS      120000UL        /* dry -- не раніше, від DriverEntry */
#define AD_CONFIRM_MS    60000UL         /* після dry без реальних записів => Adsp_Pend = 0 */
#define AD_PEND_WR_MS    300000UL        /* після останнього реального запису (design §3.5) */
#define AD_HOLD_MS       10000UL         /* самоперевірка: on -> 10 с -> off; голос -> 10 с -> Drop */
#define AD_TAG           'dsAP'
#define AD_FS_POWER      (FS_D0EXIT | FS_SYSSTATE | FS_UNLOAD | FS_SPIN)

#define AD_W_OFF         1UL
#define AD_W_KILL        2UL
#define AD_W_WAIT        3UL
#define AD_W_MODE        4UL             /* невідомий AdspMode */
#define AD_W_PEND        5UL             /* Adsp_Pend не записався на диск */
#define AD_W_DRY         6UL             /* dry зроблено; результат -- Adsp_Dry */
#define AD_W_ONE         7UL             /* діє інший ризиковий модуль (RpmhMode / EpssMode) */
#define AD_W_NOWR        8UL             /* режим 2/3 без ADSP_WR_ALLOWED або без ключа: лише dry */
#define AD_W_DIRTY       9UL             /* dry не чистий: реальних дій немає */
#define AD_W_KEY         10UL            /* ключ не вдалося стерти з диска */
#define AD_W_MAP         11UL            /* відображення / пул / RAM */
#define AD_W_T_ON        12UL            /* самоперевірка: load_state on надіслано, тримаємо */
#define AD_W_T_VOTE      13UL            /* самоперевірка: голос top/top стоїть, тримаємо */
#define AD_W_T_PASS      14UL            /* самоперевірка пройшла повністю */
#define AD_W_ERR         15UL            /* засувка помилки => AutoKill */
#define AD_W_SVC         16UL            /* сервіс pepif озброєний */
#define AD_W_STOP        17UL            /* D0Exit / вимкнення / FailSafe: до ребуту нових дій немає */

/* Контракт pepif v2: ТОЙ САМИЙ текст у pipadsp/pipadsp_pepif.h (гілка pipadsp). */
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

typedef struct _AD_SCR {                 /* тимчасовий пул для RpDbScan */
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
static volatile ULONG *gAdMap[PA_W_N];   /* база вікна (зсув 0); TCS і RSC -- одна сторінка */
static PVOID    gAdPage[3];              /* MSGRAM, RSC, IPCC: що саме відображено (для unmap) */
static PA_ST    gAdDry, gAd;
static KMUTEX   gAdMx;
static int      gAdCtx;                  /* Context інтерфейсу */

/* 3.0.0.30: збірка бута E -- єдина, де є device interface pepif (і значення Adsp_DiSt). */
#define AD_SVC_BUILD     (ADSP_WR_ALLOWED && (ADSP_SVC_KEY) != 0)
#if AD_SVC_BUILD
#define AD_DI_OTHER      ((NTSTATUS)0xE0300001L)  /* Adsp_DiSt: інтерфейс не створено, бо діє інший ризиковий модуль (EpssMode / RpmhMode != 0); не NTSTATUS системи */
static NTSTATUS gAdDiSt = PEP_NOT_TRIED;  /* WdfDeviceCreateDeviceInterface {5ceceab2}; PEP_NOT_TRIED -- не кликали */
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

/* Чи може ця збірка з цими параметрами взагалі писати (режим 2 -- ключ тесту, режим 3 -- ключ сервісу). Ключ збірки 0 (не
 * задано) => гілки режиму немає: значення 0 у реєстрі (або відсутнє) ніколи не збігається з ключем. */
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

/* ---------------- параметри, авто-kill ---------------- */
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
    if (gAdMode == 0) return;                                /* вимкнено: більше нічого не читаємо */
    v = 0;
    gAdKillPar = NT_SUCCESS(WdfRegistryQueryULong(Key, &nKill, &v)) ? v : 0UL;
    v = 0;
    gAdKeyT = NT_SUCCESS(WdfRegistryQueryULong(Key, &nKeyT, &v)) ? v : 0UL;
    v = 0;
    gAdKeyS = NT_SUCCESS(WdfRegistryQueryULong(Key, &nKeyS, &v)) ? v : 0UL;
    v = 0;
    gAdUpOk = (NT_SUCCESS(WdfRegistryQueryULong(Key, &nUp, &v)) && v == 1) ? 1UL : 0UL;
}

/* Adsp_Pend знімаємо ОСТАННІМ і лише коли Adsp_AutoKill записався. Заліза не чіпає (і під піном теж). */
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

/* DriverEntry після EpsEntry: без MMIO. */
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

/* ---------------- доступ до заліза ---------------- */
/* __try тут ловить лише те, що Windows подає як виняток (напр. помилку трансляції зі знятим відображенням). Відмову самої шини
 * на ARM64 (SError / external abort: закритий XPU регістр, вимкнений домен) SEH НЕ ловить -- це bugcheck; від нього захищають
 * лише маркер Adsp_Pend (=> AutoKill на наступному буті) і попередній dry тих самих адрес на читання. */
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

/* ЄДИНЕ місце запису в залізо в модулі. У збірці з ADSP_WR_ALLOWED 0 цієї функції немає (перевіряє adspmut.py: gcc -E).
 * Рубежі після PaWlOk: вікно відображене, екземпляр Live, зсув у межах вікна (cmd-db і RSC не пишуться ніколи). Про __try -- вище. */
#if ADSP_WR_ALLOWED
static int AdIoWr(void *Ctx, unsigned int Win, unsigned int Off, unsigned int Val)
{
    static const unsigned int span[PA_W_N] = { 0u, PA_MSGRAM_BYTES, 4u, PA_TCS_BYTES, 0u };
    volatile ULONG *b = (Win < PA_W_N) ? gAdMap[Win] : NULL;

    UNREFERENCED_PARAMETER(Ctx);
    if (b == NULL || !gAdLive) return 0;                     /* dry-відображення -- лише на читання; другий рубіж */
    if (Off >= span[Win] || (Off & 3u) != 0) return 0;       /* поза вікном: сторінка відображена ширше, ніж дозволено писати */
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
    NULL,                                                    /* функції запису немає: PaWr з Live = 1 дав би PA_E_IO */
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

/* Сторінки MSGRAM і RSC (TCS0 у тій самій сторінці) -- на читання. Write (лише збірка з ADSP_WR_ALLOWED 1): ті самі сторінки
 * PAGE_READWRITE і сторінка IPCC. У збірці з 0 коду RW-відображення та відображення IPCC немає, Write => відмова. */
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

/* ---------------- dry: маркер, відображення на читання, cmd-db, план ---------------- */
/* Під gAdMx. TRUE => dry зроблено (результат у gAdDry); FALSE => повтор наступного разу або kill. */
static BOOLEAN AdDry(VOID)
{
    PHYSICAL_ADDRESS pa;
    AD_SCR *scr;
    PVOID db;
    ULONG one = 1;

    if (gAdDryDone) return TRUE;
    gAdPend = TRUE;                                          /* і якщо flush не вдався: значення вже може бути у вулику */
    gAdPendSt = PepParamPut(L"Adsp_Pend", REG_DWORD, &one, sizeof(one));
    if (!NT_SUCCESS(gAdPendSt)) {
        AdSetWhy(AD_W_PEND);
        return FALSE;
    }
    gAdDryDone = TRUE;                                       /* раз на бут, хай чим скінчиться */
    gAdDryMs = PepNowMs();
    PaInit(&gAdDry, &gAdIo, 0);
    gAdMapRc = RpRamCheck();                                 /* cmd-db не в RAM Windows (pipapep_rpmh.h) */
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
    if (gAdSeh != 0) {                                       /* виняток під час читання => авто-kill одразу (SError SEH не ловить) */
        gAdWhy = AD_W_ERR;
        AdKill(FALSE);
        return TRUE;
    }
    AdSetWhy(AD_W_DRY);
    AdTouch();
    return TRUE;
}

/* Під gAdMx, після AdDry. Ключ стерто з диска ДО першого запису; RW-відображення; свіжий екземпляр Live.
 * У збірці з ADSP_WR_ALLOWED 0 тіла немає: gAdLive ніколи не стає TRUE. */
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
    /* Жодного запису без маркера на диску. Між dry і озброєнням тік міг зняти Adsp_Pend (минуло AD_CONFIRM_MS: сон / вихід з D0
     * у режимі 2, повтор після невдачі в режимі 3) => ставимо знову (PepParamPut = запис + ZwFlushKey) ДО стирання ключа. */
    if (!gAdPend) {
        gAdPend = TRUE;                                      /* і якщо flush не вдався: значення вже може бути у вулику */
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
    gAdKeyT = gAdKeyS = 0;                                   /* одноразовий: другого озброєння в цьому буті немає */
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

/* Після кожної дії Live: засувка помилки => AutoKill (без доступу до заліза). */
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

/* ---------------- зупинка ---------------- */
/* D0Exit (PASSIVE, ДО PepFailSafe(FS_D0EXIT)) і FailSafe з тіку: засувка до ребуту; автозняття раз і лише без Pin/Hold. */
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

/* IRP_MJ_SHUTDOWN (PASSIVE): заліза не чіпає. Чисте вимкнення -- не причина для авто-kill. */
static VOID AdShutdown(VOID)
{
    if (gAdMode == 0 && !gAdPend) return;
    AdLock();
    gAdStop = TRUE;
    if (gAdPend && !gAdKillNow) AdPendClear();
    AdUnlock();
}

/* ---------------- pepif v2 (потік pipadsp, PASSIVE) ---------------- */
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

/* Замок узято. TRUE => gAd озброєний і дія дозволена. */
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

/* Пін -- без заліза; приймається і після зупинки (щоб D0Exit, який уже чекає на замок, нічого не зняв). */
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

/* IRP_MN_QUERY_INTERFACE з QcQueryInterface (PASSIVE). TRUE => GUID наш і оброблено. Рішення -- лише за тим, що прочитано в
 * DriverEntry: без режиму 3, дозволу збірки, ключа або з kill інтерфейсу немає (pipadsp => DSP_W_PEPIF, старту немає). */
static BOOLEAN AdQueryInterface(_In_ PIO_STACK_LOCATION S, _Out_ NTSTATUS *St)
{
    const GUID *g = S->Parameters.QueryInterface.InterfaceType;
    AD_PEPIF *itf = (AD_PEPIF *)S->Parameters.QueryInterface.Interface;

    *St = STATUS_NOT_SUPPORTED;
    if (gAdMode != 3 || g == NULL || !IsEqualGUID(g, &GUID_PIPADSP_PEPIF)) return FALSE;   /* не режим 3 => як .27 */
    gAdQiN++;
    if (!AdCanWrite() || gAdKillPar != 0 || gAdKillNow || gAdStop || itf == NULL ||
        S->Parameters.QueryInterface.Size != sizeof(AD_PEPIF) || S->Parameters.QueryInterface.Version != AD_PEPIF_VERSION) {
        return TRUE;                                         /* наш GUID, але відмова: далі по стеку не передаємо */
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

/* 3.0.0.30: device interface pepif {5ceceab2} -- щоб pipadsp знайшов цей стек (IoGetDeviceInterfaces => QUERY_INTERFACE).
 * PepEvtDeviceAdd, ПІСЛЯ WdfDeviceCreate (PASSIVE). Рішення -- лише за тим, що прочитано в DriverEntry (ті самі умови, що в
 * AdQueryInterface, крім gAdStop, якого до DeviceAdd бути не може). KMDF сам вмикає інтерфейс, коли пристрій стартує, і вимикає при
 * видаленні. Невдача -- лише значення Adsp_DiSt: DeviceAdd її не бачить (PEP не можна лишити без пристрою). Раз на завантаження.
 * Поза збіркою бута E тіла немає; поза AdspMode 3 -- вихід першим рядком (жодного стану, значення, виклику). */
static VOID AdDeviceAdd(_In_ WDFDEVICE Dev)
{
#if AD_SVC_BUILD
    if (gAdMode != 3) return;
    if (gAdDiSt != PEP_NOT_TRIED) return;
    if (AdCanWrite() && gAdKillPar == 0 && !gAdKillNow) {
        if (AdOther()) gAdDiSt = AD_DI_OTHER;                /* EpssMode / RpmhMode != 0: pepif відмовляв би кожному виклику -- інтерфейсу немає */
        else gAdDiSt = WdfDeviceCreateDeviceInterface(Dev, &GUID_PIPADSP_PEPIF, NULL);
    }
    AdTouch();                                               /* режим 3: Adsp_* (і Adsp_DiSt) на диск і без викликів pipadsp */
#else
    UNREFERENCED_PARAMETER(Dev);
#endif
}

/* ---------------- самоперевірка бута C (режим 2), по кроку на тік, під gAdMx ---------------- */
static VOID AdSelfTest(VOID)
{
    unsigned int r;

    switch (gAdPhase) {
    case 0:
        if (!AdArm()) {
            gAdPhase = 9;                                    /* лишилось dry; причина -- у Adsp_Why */
            return;
        }
        r = PaLoad(&gAd, PA_CL_ADSP, 1u, gAdUpOk);
        gAdHoldMs = PepNowMs();
        gAdPhase = (r == PA_R_OK) ? 1UL : 8UL;
        if (r == PA_R_OK) AdSetWhy(AD_W_T_ON);
        break;
    case 1:
        if (PepNowMs() - gAdHoldMs < AD_HOLD_MS) return;
        r = PaLoad(&gAd, PA_CL_ADSP, 0u, gAdUpOk);           /* бут C без PAS: off шлеться ЗАВЖДИ (Pin / Hold тут немає) */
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
    if (gAdPhase == 8 && !gAdKillNow) {                      /* відмова без засувки (не мало б статися) */
        gAdWhy = AD_W_ERR;
        AdKill(FALSE);
    }
}

/* Пізні ЧИТАННЯ після тайм-ауту COMPL (+1, +10, +60 с): лише PaRd (STATUS, CMD_STATUS, IRQ_STATUS), жодного запису; працюють і
 * після kill / засувки (заради діагностики), але не під час сну / вимкнення (gClean / gNoMmio). Замок як у решті тіку. */
static VOID AdLate(VOID)
{
    if (!gAdLive || gAd.P.TLateOn == 0 || gAd.P.TLateN >= PA_LATE_N) return;
    if (gClean != 0 || gNoMmio != 0) return;
    if (!PaLateDue(&gAd)) return;
    AdLock();
    if (gClean == 0 && gNoMmio == 0 && PaLate(&gAd) != 0) AdTouch();
    AdUnlock();
}

/* Чи минув час зняття маркера. Остаточно -- лише під gAdMx і з часом, прочитаним під замком: gAdWrMs міняє потік pepif / D0Exit,
 * і «Now, узятий до замка, мінус новіший gAdWrMs» дало б велике беззнакове число, тобто хибне «пора». */
static BOOLEAN AdPendDue(_In_ ULONG Now)
{
    if (!gAdLive) return (BOOLEAN)(Now - gAdDryMs >= AD_CONFIRM_MS);
    return (BOOLEAN)(gAdWrMs != 0 && Now - gAdWrMs >= AD_PEND_WR_MS);
}

/* PepEvtTimer після RpTick (PASSIVE). AdspMode = 0 => одразу вихід. */
static VOID AdTick(VOID)
{
    ULONG one = 1, now;

    AdLate();                                                /* лише читання; до kill-гілки, бо вона виходить */
    if (gAdKillNow) {                                        /* kill не на диску => повторюємо; маркер лишається */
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
    if (gAdPend && gAdDryDone && AdPendDue(now)) {           /* без замка -- лише підказка, чи брати замок */
        AdLock();                                            /* рішення -- під замком: зупинку і свіжий запис видно лише тут */
        if (!gAdStop && gAdPend && !gAdKillNow && AdPendDue(PepNowMs())) AdPendClear();   /* невдача => повтор наступного тіку */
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
    if (gAdStop) {                                           /* без замка: лише відмова (TRUE не стає FALSE); дії нижче -- під замком */
        AdSetWhy(AD_W_STOP);
        return;
    }
    if (((ULONG)gFailSafe & ~AD_FS_POWER) != 0) {            /* FailSafe стався на будь-якому IRQL; знімаємо тут, PASSIVE */
        AdD0Exit();
        AdSetWhy(AD_W_STOP);
        return;
    }
    if (gClean != 0 || gNoMmio != 0) return;                 /* сон / вимкнення: жодного MMIO з тіку */
    if (AdOther()) {
        AdSetWhy(AD_W_ONE);
        return;
    }
    if (!gAdDryDone) {
        if (gAdMode == 3) return;                            /* сервіс: dry при першому виклику pepif */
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

/* PepFlushLocked (PASSIVE). Модуль ніколи не вмикали і kill не було => жодного значення. */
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
    if (gAdMode == 3) PutU(Key, L"Adsp_DiSt", (ULONG)gAdDiSt);       /* 3.0.0.30: лише збірка E і лише режим 3 */
#endif
    if (gAdDryDone) PutB(Key, L"Adsp_Dry", &gAdDry.P, sizeof(gAdDry.P));
    if (gAdLive) PutB(Key, L"Adsp_St", &gAd.P, sizeof(gAd.P));
}

#endif /* PIPAPEP_ADSP_H */
