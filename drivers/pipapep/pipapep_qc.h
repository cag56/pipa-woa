// SPDX-License-Identifier: MIT
/*
 * pipapep_qc.h -- 3.0.0.22 (NOTES §10.22): хвиля 4a0 Wi-Fi (QCA6390) -- інтерфейси Qualcomm PEP, WLAN_EN, логи PCIe0
 * (лише GCC/TLMM), окреме кільце UAR7/GENI, продакшн-профіль. Включається ОДИН раз у pipapep.c, ПІСЛЯ pipapep_se6.h
 * (використовує SE6_REC/SE6_RING, gSe6Lock, Se6Snap, Se6Rd/Se6Wr).
 *
 * УСЕ НОВЕ ВИМКНЕНЕ ЗА ЗАМОВЧУВАННЯМ (INF: 0) і читається НА ЛЬОТУ: таймер (PASSIVE, 1 с) раз на QC_POLL_TICKS (5 с)
 * перечитує Services\pipapep\Parameters (WlanEnMode, WlanEn_AutoKill, Pep_QcIfaces, ProdProfile, ProdFlushMin, Uar7SnapS,
 * Pcie4a0S). Перевстановлення й ребут не потрібні (сам .sys .22 — потрібен ребут, див. README).
 *
 *   WlanEnMode = 1: GPIO20 (WLAN_EN) => io = 2 (OUT=1) ПОТІМ ctl = 0x3C3 (func0, PU, 16 мА, OE) -- як Linux
 *     (gpio20 out high func0 16mA pull up), без low-імпульсу; читання назад, подія WLEN у Pcie_Ring. Раз на бут.
 *     Перед записом WlanEn_Pend=1 з ZwFlushKey (не вдалось => не пишемо, повтор наступного тіку); через 30 с => 0.
 *     Старт з WlanEn_Pend=1 (бут не дожив 30 с) => WlanEnMode=0, WlanEn_AutoKill=1 (знімає лише людина).
 *     1 -> 0 НЕ опускає WLAN_EN (лише подія), щоб не смикати живлення чипа.
 *   Pep_QcIfaces = 1: device interface {55beca03} (IoRegisterDeviceInterface на PDO лише при першому вмиканні +
 *     IoSetDeviceInterfaceState TRUE/FALSE за параметром, лише після D0Entry) і IRP_MN_QUERY_INTERFACE
 *     {a0e1dd36} 0x28/v1 (1 функція), {99f8bbdb-...d76c} і {...e76c} 0x38/v1 (3 функції). Функції-заглушки: лічильник,
 *     IRQL і аргументи у Pcie_Ring; STATUS_SUCCESS на PASSIVE, STATUS_ACCESS_DENIED (0xC0000022) вище. Запит при 0 =>
 *     не обробляємо (далі по стеку). r2 (рев'ю): буфер за аргументом НЕ читаємо взагалі -- MmIsAddressValid не захищає
 *     від MMIO/device memory; події BUF0 і L2PIN та значення Qc_Buf прибрано, BUF1 лише з B=0xFF і NTSTATUS.
 *     Pep_QcIfaces = 2: код {b923df84}/{a1a32ce8} є, але в .22 ЗАБЛОКОВАНО (QC_L2_ALLOWED 0): діє як 1 + подія QC_L2OFF
 *     («level 2 disabled in .22»); переклад PERST pin 35 -> 79 у r2 прибрано (потребував читання буфера).
 *   Pcie4a0S = 1..60: раз на N с знімок ЛИШЕ GCC/TLMM (завжди під клоком; READONLY-відображення): TLMM GPIO20/79/80/81
 *     ctl+io, GCC PCIE_0_GDSCR 0x16B004, CBCR pcie_0 slv_q2a/slv_axi/mstr_axi/cfg_ahb/aux/pipe, phy_aux 0x16F004,
 *     phy_refgen 0x16F02C, clkref 0x18C004, голос 0x152008. Зміни => PCIE_CHG у Pcie_Ring. PARF/PHY/DBI НЕ ЧИТАЄМО.
 *   Uar7SnapS = 1..60: раз на N с, лише коли SE6 обслуговується (Se6Enable=1, відображення живі) і під gSe6Lock
 *     Se6Snap дав Why=0 (m_ahb/s_ahb/core/core_2x/CBCR s6/RCG увімкнені -- та сама перевірка, що Se6_Live у .21):
 *     GENI_STATUS, GENI_IOS (біт1 IO2 = CTS, біт0 = RX), UART_MANUAL_RFR (RTS), M_CMD0, M_IRQ_STATUS, S_CMD0,
 *     S_IRQ_STATUS, TX/RX_FIFO_STATUS => окреме кільце Uar7_Ring (32 x 48 Б; лише зміни або раз на 60 с).
 *   Se6WaitDurableMs (pipapep_se6.h): r2 -- ВИМКНЕНО на етапі компіляції (SE6_WAIT_ALLOWED 0), значення ігнорується.
 *   ProdProfile = 1: Device Parameters пишемо лише на подію (gFlushNow) і раз на ProdFlushMin хв (типово 10, 1..60;
 *     нові події кілець -- не частіше ніж раз на 60 с), ZwFlushKey лише з подією або періодичним флашем, Se6RingZw
 *     діє як 0, періодичний E1_Last* -- раз на ProdFlushMin хв. 0 = як .21 (Pep_* раз на 2 с, ZwFlushKey раз на 30 с,
 *     кільце SE6 щосекунди).
 *
 * Пастки (рішення власника): жодного RMW спільних регістрів GCC (0x52008 лише ЧИТАЄМО); єдиний запис -- GPIO20 (TLMM,
 *   окремий регістр піна) під gSe6Lock. Жодного SPMI, жодних звернень через qcgpio/GIO0, жодних PARF/PHY/DBI.
 */

/* ---------------- GUID ---------------- */
static const GUID GUID_QC_PEP_DI =      /* {55beca03-ba2c-4fbc-9efc-ee8eca56f0c7}: device interface qcpep */
    { 0x55beca03, 0xba2c, 0x4fbc, { 0x9e, 0xfc, 0xee, 0x8e, 0xca, 0x56, 0xf0, 0xc7 } };
static const GUID GUID_QC_A0E1 =        /* {a0e1dd36-dfb9-4c0e-bbaa-78f0746be181}: 0x28/v1, f(AeoB) */
    { 0xa0e1dd36, 0xdfb9, 0x4c0e, { 0xbb, 0xaa, 0x78, 0xf0, 0x74, 0x6b, 0xe1, 0x81 } };
static const GUID GUID_QC_99F8_D =      /* {99f8bbdb-5b65-444b-adbe-5b87efedd76c}: 0x38/v1, 3 функції */
    { 0x99f8bbdb, 0x5b65, 0x444b, { 0xad, 0xbe, 0x5b, 0x87, 0xef, 0xed, 0xd7, 0x6c } };
static const GUID GUID_QC_99F8_E =      /* {99f8bbdb-5b65-444b-adbe-5b87efede76c}: варіант з qcpep */
    { 0x99f8bbdb, 0x5b65, 0x444b, { 0xad, 0xbe, 0x5b, 0x87, 0xef, 0xed, 0xe7, 0x6c } };
static const GUID GUID_QC_PPX_NOTIFY =  /* {b923df84-dc45-48da-a023-65a59ee2e62a}: рівень 2 (заблоковано в .22) */
    { 0xb923df84, 0xdc45, 0x48da, { 0xa0, 0x23, 0x65, 0xa5, 0x9e, 0xe2, 0xe6, 0x2a } };
static const GUID GUID_QC_PPX_DDI =     /* {a1a32ce8-899d-4b9b-b089-ba84d1da5caf}: рівень 2, 0x28/v1 */
    { 0xa1a32ce8, 0x899d, 0x4b9b, { 0xb0, 0x89, 0xba, 0x84, 0xd1, 0xda, 0x5c, 0xaf } };

#define QC_L2_ALLOWED    0               /* .22: рівень 2 лише лог */
#define QC_POLL_TICKS    5               /* перечитування Parameters, тіків (с) */
#define QC_PROD_RING_S   60              /* ProdProfile: флаш через нові події кілець не частіше, с */

/* ---------------- Pcie_Ring: 16 + 64 x 24 Б (той самий формат, що Se6_Ring; інший Magic) ---------------- */
#define PCIE_RING_MAGIC  0x52494350UL    /* "PCIR" */
typedef struct _QC_RING_LIVE {
    SE6_REC R[SE6_RING_N];
    volatile LONG Seq;                   /* останній виданий Seq */
    volatile LONG Flushed;               /* Seq на момент останнього знімка в реєстр */
} QC_RING_LIVE;
static QC_RING_LIVE gPcieRing;
static SE6_RING gPcieRingSnap;           /* лише під gFlushLock (PepFlushLocked) */

/* Типи подій Pcie_Ring (Type у старших 16 бітах Tci). */
#define QC_EV_LEVEL      1   /* A: Pep_QcIfaces як прочитано, B: ефективний рівень, C: попередній ефективний          */
#define QC_EV_L2OFF      2   /* A: 2 -- «level 2 disabled in .22» (діє рівень 1)                                    */
#define QC_EV_DI         3   /* A: бажаний стан 0/1, B: NTSTATUS IoRegisterDeviceInterface, C: IoSetDeviceInterfaceState */
#define QC_EV_QI         4   /* A: if | handled<<8 | Version<<16, B: Size запиту, C: NTSTATUS відповіді (0xFFFFFFFF -- далі по стеку) */
#define QC_EV_CALL       5   /* A: fn | n<<16, B/C: arg0 (молодші/старші 32 біти); IRQL -- у Tci                    */
#define QC_EV_ARGS       6   /* A/B: arg1 (мол./ст.), C: arg2 (мол.)                                               */
#define QC_EV_BUF0       7   /* r2: НЕ пишеться (буфер не читаємо); номер зарезервовано                            */
#define QC_EV_BUF1       8   /* r2: A: 0, B: 0xFF (буфер не читаємо), C: повернений NTSTATUS                        */
#define QC_EV_WLEN       9   /* A: код (WLEN_*), B: ctl | io<<16 ДО, C: ctl | io<<16 ПІСЛЯ                          */
#define QC_EV_PCIE_CHG  10   /* A: індекс DWORD у PCIE_SNAP, B: було, C: стало                                     */
#define QC_EV_PCIE_ON   11   /* A: Pcie4a0S, B: маска відображень, C: 0                                            */
#define QC_EV_PROD      12   /* A: ProdProfile, B: ProdFlushMin, C: попередній ProdProfile                         */
#define QC_EV_L2PIN     13   /* r2: НЕ пишеться (переклад pin потребував читання буфера); номер зарезервовано       */
#define QC_EV_UAR7      14   /* A: Uar7SnapS, B: Se6_On, C: 0 (зміна параметра)                                   */
#define QC_EV_RPMH      15   /* 3.0.0.25. A: Rpmh_Why | Rpmh_Rc<<8, B: записів cmd-db (kill: Rpmh_Fails), C: DupSame | DupDiff<<16 (kill: NTSTATUS) */

/* коди WLEN (A) */
#define WLEN_ALREADY     0   /* ctl уже 0x3C3 і OUT=1 -- не писали */
#define WLEN_WROTE       1   /* io=2, ctl=0x3C3 записано */
#define WLEN_BADRB       0x100   /* | : після запису читання назад не збіглося */
#define WLEN_IGN_LOW     0x10    /* WlanEnMode 1 -> 0: не опускаємо, лише лог */
#define WLEN_KILL        0x20    /* авто-kill на старті (WlanEn_Pend=1 з попереднього буту) */

/* Будь-який IRQL <= HIGH_LEVEL, без блокувань і алокацій (як Se6Ring). */
static VOID QcRingAdd(_Inout_ QC_RING_LIVE *L, _In_ ULONG Type, _In_ ULONG A, _In_ ULONG B, _In_ ULONG C)
{
    LONG s = InterlockedIncrement(&L->Seq);
    SE6_REC *r = &L->R[((ULONG)s - 1UL) % SE6_RING_N];

    InterlockedExchange((volatile LONG *)&r->Seq, 0);
    r->Ms = (ULONG)(KeQueryInterruptTime() / 10000);
    r->Tci = ((Type & 0xFFFFUL) << 16) | ((KeGetCurrentProcessorNumberEx(NULL) & 0xFFUL) << 8) |
             ((ULONG)KeGetCurrentIrql() & 0xFFUL);
    r->A = A;
    r->B = B;
    r->C = C;
    InterlockedExchange((volatile LONG *)&r->Seq, s);
}

/* PASSIVE (під gFlushLock): узгоджений знімок, як Se6RingSnapshot. */
static VOID QcRingSnapshot(_Inout_ QC_RING_LIVE *L, _Out_ SE6_RING *d, _In_ ULONG Magic)
{
    ULONG i, s1, s2;

    d->Magic = Magic;
    d->Layout = PEP_BUILD;
    d->Seq = (ULONG)InterlockedCompareExchange(&L->Seq, 0, 0);
    d->Torn = 0;
    for (i = 0; i < SE6_RING_N; i++) {
        s1 = (ULONG)InterlockedCompareExchange((volatile LONG *)&L->R[i].Seq, 0, 0);
        d->R[i].Ms = L->R[i].Ms;
        d->R[i].Tci = L->R[i].Tci;
        d->R[i].A = L->R[i].A;
        d->R[i].B = L->R[i].B;
        d->R[i].C = L->R[i].C;
        s2 = (ULONG)InterlockedCompareExchange((volatile LONG *)&L->R[i].Seq, 0, 0);
        if (s1 != s2 || (s1 != 0 && ((s1 - 1UL) % SE6_RING_N) != i)) {
            d->R[i].Seq = 0;
            d->Torn++;
        } else {
            d->R[i].Seq = s1;
        }
    }
    InterlockedExchange(&L->Flushed, (LONG)d->Seq);
}

static BOOLEAN QcRingDirty(_In_ QC_RING_LIVE *L)
{
    return (BOOLEAN)(InterlockedCompareExchange(&L->Seq, 0, 0) != InterlockedCompareExchange(&L->Flushed, 0, 0));
}

#define PcieRing(t, a, b, c) QcRingAdd(&gPcieRing, (ULONG)(t), (ULONG)(a), (ULONG)(b), (ULONG)(c))

/* ---------------- параметри (на льоту) ---------------- */
static ULONG    gWlanEnModeRaw = 0;              /* Parameters\WlanEnMode (немає => 0) */
static ULONG    gWlanKillPar = 0;                /* Parameters\WlanEn_AutoKill (живий; != 0 => WlanEnMode ігнорується) */
static ULONG    gWlanPendPrev = 0;               /* Parameters\WlanEn_Pend на старті (лише DriverEntry) */
static ULONG    gQcLevelRaw = 0;                 /* Parameters\Pep_QcIfaces як прочитано */
static volatile LONG gQcLevel = 0;               /* ефективний рівень 0/1 (2 => 1 у .22) */
static volatile LONG gProd = 0;                  /* Parameters\ProdProfile 0/1 */
static ULONG    gProdFlushMin = 10;              /* Parameters\ProdFlushMin 1..60 */
static ULONG    gUar7SnapS = 0;                  /* Parameters\Uar7SnapS 0..60 */
static ULONG    gPcieS = 0;                      /* Parameters\Pcie4a0S 0..60 */
static ULONG    gParPollN = 0;                   /* скільки разів перечитано */
static NTSTATUS gParPollSt = PEP_NOT_TRIED;      /* статус останнього відкриття ключа */
static ULONG    gProdLastTick = 0, gProdFlushN = 0;
static KSPIN_LOCK gQcLock;                       /* знімки PCIE_SNAP і Uar7_Ring (таймер <-> PepFlush) */

/* ---------------- WLAN_EN (GPIO20) ---------------- */
#define QC_PA_TLMM_N     0x0F900000ULL   /* tlmm north (pinctrl-sm8250.c: GPIO20/79/80/81 = NORTH), ctl = +0x1000*n, io = +4 */
#define QC_WLEN_GPIO     20
#define QC_WLEN_CFG      SE6_TLMM(0, 3, 7, 1)   /* func0, pull-up, 16 мА, OE = 0x3C3 (Linux: out high func0 16mA pull up) */
#define QC_TLMM_OUT      0x2UL           /* io біт1 = GPIO_OUT */
static PUCHAR   gWlanPin = NULL;                 /* RW-відображення сторінки GPIO20 (лише після WlanEnMode=1) */
static ULONG    gWlanApplied = 0;                /* 1 -- застосовано в цьому буті */
static ULONG    gWlanWhy = 1;                    /* 0 застосовано; 1 WlanEnMode!=1; 2 WlanEn_AutoKill; 3 1->0 (лише лог);
                                                  * 5 відображення; 6 WlanEn_Pend не записався (повтор) */
static ULONG    gWlanCtl0 = 0xFFFFFFFFUL, gWlanIo0 = 0xFFFFFFFFUL, gWlanCtl1 = 0xFFFFFFFFUL, gWlanIo1 = 0xFFFFFFFFUL;
static ULONG    gWlanMs = 0xFFFFFFFFUL, gWlanCode = 0xFFFFFFFFUL, gWlanPendFailN = 0;
static NTSTATUS gWlanPendSt = PEP_NOT_TRIED, gWlanPendClrSt = PEP_NOT_TRIED, gWlanKillSt = PEP_NOT_TRIED;
static BOOLEAN  gWlanPendClr = FALSE, gWlanLowLogged = FALSE;
static ULONG    gWlanAutoKillNow = 0;

/* ---------------- інтерфейси Qualcomm PEP ---------------- */
#define QC_IF_A0E1       0
#define QC_IF_99F8_D     1
#define QC_IF_99F8_E     2
#define QC_IF_PPX        3               /* рівень 2 */
#define QC_IF_N          4
#define QC_FN_N          8               /* 0: a0e1.f0; 1..3: 99f8 d76c f0..f2; 4..6: 99f8 e76c f0..f2; 7: a1a32ce8.f0 */

typedef NTSTATUS (*PFN_QC_STUB)(PVOID, PVOID, PVOID, PVOID);
typedef struct _QC_IF28 { INTERFACE Hdr; PFN_QC_STUB Fn[1]; } QC_IF28;
typedef struct _QC_IF38 { INTERFACE Hdr; PFN_QC_STUB Fn[3]; } QC_IF38;
C_ASSERT(sizeof(INTERFACE) == 0x20);
C_ASSERT(sizeof(QC_IF28) == 0x28);
C_ASSERT(sizeof(QC_IF38) == 0x38);

static ULONG    gQcCtx[QC_IF_N];                 /* Context інтерфейсу = &gQcCtx[i] (щоб бачити, чи його передають) */
static volatile LONG gQcCallN[QC_FN_N], gQcCallIrql[QC_FN_N];
static volatile LONG gQcQiN = 0, gQcQiOk = 0, gQcQiRej = 0, gQcQiOther = 0, gQcQiOtherLast = 0;
static volatile LONG gQcRefN = 0, gQcDerefN = 0;
static UNICODE_STRING gQcSym;                    /* символьне посилання {55beca03} (IoRegisterDeviceInterface) */
static BOOLEAN  gQcDiReg = FALSE;
static volatile LONG gQcDiOn = 0;
static ULONG    gQcDiN = 0, gQcDiFail = 0;
static NTSTATUS gQcDiRegSt = PEP_NOT_TRIED, gQcDiSetSt = PEP_NOT_TRIED;
static ULONG    gQcL2Logged = 0;

/* Спільна заглушка (будь-який IRQL): лічильник, IRQL, аргументи. Нічого не робить із залізом.
 * r2 (рев'ю): пам'ять за аргументами НЕ читаємо взагалі (MmIsAddressValid не захищає від MMIO/device memory). */
static NTSTATUS QcCall(_In_ ULONG Fn, _In_opt_ PVOID A0, _In_opt_ PVOID A1, _In_opt_ PVOID A2)
{
    KIRQL irql = KeGetCurrentIrql();
    LONG n = InterlockedIncrement(&gQcCallN[Fn]);
    NTSTATUS st = (irql == PASSIVE_LEVEL) ? STATUS_SUCCESS : STATUS_ACCESS_DENIED;
    ULONG64 a0 = (ULONG64)(ULONG_PTR)A0, a1 = (ULONG64)(ULONG_PTR)A1;

    PepMaxL(&gQcCallIrql[Fn], (LONG)irql);
    PcieRing(QC_EV_CALL, Fn | ((ULONG)n << 16), (ULONG)a0, (ULONG)(a0 >> 32));
    PcieRing(QC_EV_ARGS, (ULONG)a1, (ULONG)(a1 >> 32), (ULONG)(ULONG_PTR)A2);
    PcieRing(QC_EV_BUF1, 0, 0xFFUL, (ULONG)st);              /* r2: B = 0xFF -- буфер не читається */
    return st;
}

static NTSTATUS QcFn0(PVOID a, PVOID b, PVOID c, PVOID d) { UNREFERENCED_PARAMETER(d); return QcCall(0, a, b, c); }
static NTSTATUS QcFn1(PVOID a, PVOID b, PVOID c, PVOID d) { UNREFERENCED_PARAMETER(d); return QcCall(1, a, b, c); }
static NTSTATUS QcFn2(PVOID a, PVOID b, PVOID c, PVOID d) { UNREFERENCED_PARAMETER(d); return QcCall(2, a, b, c); }
static NTSTATUS QcFn3(PVOID a, PVOID b, PVOID c, PVOID d) { UNREFERENCED_PARAMETER(d); return QcCall(3, a, b, c); }
static NTSTATUS QcFn4(PVOID a, PVOID b, PVOID c, PVOID d) { UNREFERENCED_PARAMETER(d); return QcCall(4, a, b, c); }
static NTSTATUS QcFn5(PVOID a, PVOID b, PVOID c, PVOID d) { UNREFERENCED_PARAMETER(d); return QcCall(5, a, b, c); }
static NTSTATUS QcFn6(PVOID a, PVOID b, PVOID c, PVOID d) { UNREFERENCED_PARAMETER(d); return QcCall(6, a, b, c); }
static NTSTATUS QcFn7(PVOID a, PVOID b, PVOID c, PVOID d) { UNREFERENCED_PARAMETER(d); return QcCall(7, a, b, c); }

static VOID QcRef(PVOID Ctx) { UNREFERENCED_PARAMETER(Ctx); InterlockedIncrement(&gQcRefN); }
static VOID QcDeref(PVOID Ctx) { UNREFERENCED_PARAMETER(Ctx); InterlockedIncrement(&gQcDerefN); }

static BOOLEAN AdQueryInterface(_In_ PIO_STACK_LOCATION S, _Out_ NTSTATUS *St);   /* pipapep_adsp.h: pepif v2 {5ceceab2} */

/* IRP_MN_QUERY_INTERFACE (PASSIVE). TRUE => оброблено, *St -- статус IRP; FALSE => далі по стеку. */
static BOOLEAN QcQueryInterface(_In_ PIO_STACK_LOCATION S, _Out_ NTSTATUS *St)
{
    const GUID *g = S->Parameters.QueryInterface.InterfaceType;
    USHORT size = S->Parameters.QueryInterface.Size, ver = S->Parameters.QueryInterface.Version;
    PINTERFACE itf = S->Parameters.QueryInterface.Interface;
    ULONG idx, need;
    LONG lvl = InterlockedCompareExchange(&gQcLevel, 0, 0);
#if QC_L2_ALLOWED
    BOOLEAN l2 = (BOOLEAN)(gQcLevelRaw == 2);
#else
    BOOLEAN l2 = FALSE;                                      /* .22: {a1a32ce8} не віддаємо ніколи */
#endif

    *St = STATUS_NOT_SUPPORTED;
    if (g == NULL) return FALSE;
    if (IsEqualGUID(g, &GUID_QC_A0E1)) idx = QC_IF_A0E1;
    else if (IsEqualGUID(g, &GUID_QC_99F8_D)) idx = QC_IF_99F8_D;
    else if (IsEqualGUID(g, &GUID_QC_99F8_E)) idx = QC_IF_99F8_E;
    else if (IsEqualGUID(g, &GUID_QC_PPX_DDI)) idx = QC_IF_PPX;
    else if (AdQueryInterface(S, St)) return TRUE;           /* 3.0.0.28: лише AdspMode=3; інакше -- як раніше */
    else {
        *St = STATUS_NOT_SUPPORTED;
        InterlockedIncrement(&gQcQiOther);
        InterlockedExchange(&gQcQiOtherLast, (LONG)g->Data1);
        return FALSE;
    }
    InterlockedIncrement(&gQcQiN);
    need = (idx == QC_IF_99F8_D || idx == QC_IF_99F8_E) ? (ULONG)sizeof(QC_IF38) : (ULONG)sizeof(QC_IF28);
    if (lvl < 1 || (idx == QC_IF_PPX && !l2) || itf == NULL || size < need || ver < 1) {
        InterlockedIncrement(&gQcQiRej);
        PcieRing(QC_EV_QI, idx | ((ULONG)ver << 16), size, 0xFFFFFFFFUL);
        return FALSE;
    }
    RtlZeroMemory(itf, need);
    itf->Size = (USHORT)need;
    itf->Version = 1;
    itf->Context = &gQcCtx[idx];
    itf->InterfaceReference = QcRef;
    itf->InterfaceDereference = QcDeref;
    if (idx == QC_IF_A0E1) {
        ((QC_IF28 *)itf)->Fn[0] = QcFn0;
    } else if (idx == QC_IF_99F8_D) {
        ((QC_IF38 *)itf)->Fn[0] = QcFn1;
        ((QC_IF38 *)itf)->Fn[1] = QcFn2;
        ((QC_IF38 *)itf)->Fn[2] = QcFn3;
    } else if (idx == QC_IF_99F8_E) {
        ((QC_IF38 *)itf)->Fn[0] = QcFn4;
        ((QC_IF38 *)itf)->Fn[1] = QcFn5;
        ((QC_IF38 *)itf)->Fn[2] = QcFn6;
    } else {
        ((QC_IF28 *)itf)->Fn[0] = QcFn7;
    }
    QcRef(itf->Context);                                     /* постачальник посилається перед поверненням */
    InterlockedIncrement(&gQcQiOk);
    *St = STATUS_SUCCESS;
    PcieRing(QC_EV_QI, idx | 0x100UL | ((ULONG)ver << 16), size, (ULONG)STATUS_SUCCESS);
    return TRUE;
}

/* EvtDeviceWdmIrpPreprocess (IRP_MJ_PNP / IRP_MN_QUERY_INTERFACE), PASSIVE. Призначається завжди (DeviceAdd); рішення --
 * за поточним gQcLevel. Не наш GUID або рівень 0 => як .21 (KMDF передає далі по стеку). */
static NTSTATUS QcEvtPreprocessPnp(_In_ WDFDEVICE Device, _Inout_ PIRP Irp)
{
    PIO_STACK_LOCATION s = IoGetCurrentIrpStackLocation(Irp);
    NTSTATUS st;

    if (s->MinorFunction == IRP_MN_QUERY_INTERFACE && QcQueryInterface(s, &st)) {
        Irp->IoStatus.Status = st;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return st;
    }
    IoSkipCurrentIrpStackLocation(Irp);
    return WdfDeviceWdmDispatchPreprocessedIrp(Device, Irp);
}

static UCHAR gQcPnpMinors[] = { IRP_MN_QUERY_INTERFACE };

/* PepEvtDeviceAdd, ДО WdfDeviceCreate. */
static VOID QcDeviceInit(_Inout_ PWDFDEVICE_INIT DeviceInit)
{
    (VOID)WdfDeviceInitAssignWdmIrpPreprocessCallback(DeviceInit, QcEvtPreprocessPnp, IRP_MJ_PNP, gQcPnpMinors,
                                                      ARRAYSIZE(gQcPnpMinors));
}

/* Таймер (PASSIVE): стан {55beca03} за рівнем. Реєстрація -- лише при першому вмиканні; лише після D0Entry. */
static VOID QcDiTick(_In_ WDFDEVICE Dev)
{
    LONG want = InterlockedCompareExchange(&gQcLevel, 0, 0);
    PDEVICE_OBJECT pdo;
    NTSTATUS st;

    if (want == InterlockedCompareExchange(&gQcDiOn, 0, 0) || gD0EntryN == 0 || gQcDiFail >= 3) return;
    if (!gQcDiReg) {
        if (want == 0) return;
        pdo = WdfDeviceWdmGetPhysicalDevice(Dev);
        st = (pdo != NULL) ? IoRegisterDeviceInterface(pdo, &GUID_QC_PEP_DI, NULL, &gQcSym) : STATUS_NO_SUCH_DEVICE;
        gQcDiRegSt = st;
        if (!NT_SUCCESS(st)) {
            gQcDiFail++;
            PcieRing(QC_EV_DI, want, st, 0xFFFFFFFFUL);
            InterlockedExchange(&gFlushNow, 1);
            return;
        }
        gQcDiReg = TRUE;
    }
    st = IoSetDeviceInterfaceState(&gQcSym, (want != 0) ? TRUE : FALSE);
    gQcDiSetSt = st;
    if (NT_SUCCESS(st)) {
        InterlockedExchange(&gQcDiOn, want);
        gQcDiN++;
    } else {
        gQcDiFail++;
    }
    PcieRing(QC_EV_DI, want, gQcDiRegSt, st);
    InterlockedExchange(&gFlushNow, 1);
}

#if QC_L2_ALLOWED
/* Рівень 2 (НЕ компілюється в .22): device interfaces {b923df84} (PnP-сповіщення qcppx) і {a1a32ce8} (QI QCPPX DDI).
 * Лише вмикання; переклад PERST 35 -> 79 прибрано в r2 (потребував читання буфера; запис GPIO79 -- .23+). */
static UNICODE_STRING gQcSymL2[2];
static BOOLEAN gQcL2Reg = FALSE;
static VOID QcDiL2Tick(_In_ WDFDEVICE Dev)
{
    PDEVICE_OBJECT pdo = WdfDeviceWdmGetPhysicalDevice(Dev);
    if (gQcL2Reg || gQcLevelRaw != 2 || pdo == NULL || gD0EntryN == 0) return;
    if (NT_SUCCESS(IoRegisterDeviceInterface(pdo, &GUID_QC_PPX_NOTIFY, NULL, &gQcSymL2[0])) &&
        NT_SUCCESS(IoRegisterDeviceInterface(pdo, &GUID_QC_PPX_DDI, NULL, &gQcSymL2[1]))) {
        (VOID)IoSetDeviceInterfaceState(&gQcSymL2[1], TRUE);
        (VOID)IoSetDeviceInterfaceState(&gQcSymL2[0], TRUE);
        gQcL2Reg = TRUE;
    }
}
#endif

/* PepEvtD0Exit (D3Final): вимкнути інтерфейс, якщо ввімкнений. */
static VOID QcDiOff(VOID)
{
    if (gQcDiReg && InterlockedCompareExchange(&gQcDiOn, 0, 0) != 0) {
        gQcDiSetSt = IoSetDeviceInterfaceState(&gQcSym, FALSE);
        if (NT_SUCCESS(gQcDiSetSt)) InterlockedExchange(&gQcDiOn, 0);
        PcieRing(QC_EV_DI, 0, gQcDiRegSt, gQcDiSetSt);
    }
}

/* ---------------- 4a0: GCC/TLMM PCIe0 (лише читання) ---------------- */
#define QC_PA_GCC52      0x00152000ULL   /* +0x008 голос APCS (біти 0..5 = pcie_0 slv_axi/mstr/cfg/aux/pipe/slv_q2a) */
#define QC_PA_GCC6B      0x0016B000ULL   /* +0x004 PCIE_0_GDSCR, +0x010 slv_q2a, +0x014 slv_axi, +0x01C mstr_axi,
                                          * +0x024 cfg_ahb, +0x028 aux, +0x02C pipe (gcc-sm8250.c halt_reg) */
#define QC_PA_GCC6F      0x0016F000ULL   /* +0x004 pcie_phy_aux, +0x02C pcie0_phy_refgen */
#define QC_PA_GCC8C      0x0018C000ULL   /* +0x004 pcie_wifi_clkref_en */
static const UCHAR gPcieGpio[4] = { 20, 79, 80, 81 };   /* WLAN_EN, PERST, CLKREQ (pci_e0), WAKE */

typedef struct _PCIE_SNAP {              /* REG_BINARY Pcie_Live / Pcie_Snap0: 24 DWORD */
    ULONG Layout, Ms;                    /* 0..1 */
    ULONG GpioCtl[4], GpioIo[4];         /* 2..9: GPIO20, 79, 80, 81 */
    ULONG Gdscr;                         /* 10 */
    ULONG SlvQ2a, SlvAxi, MstrAxi, CfgAhb, Aux, Pipe;   /* 11..16 */
    ULONG PhyAux, Refgen, Clkref, Vote;  /* 17..20 */
    ULONG MapMask, Rsv[2];               /* 21..23 */
} PCIE_SNAP;
C_ASSERT(sizeof(PCIE_SNAP) == 24 * sizeof(ULONG));
C_ASSERT(FIELD_OFFSET(PCIE_SNAP, Gdscr) == 10 * sizeof(ULONG) && FIELD_OFFSET(PCIE_SNAP, Vote) == 20 * sizeof(ULONG));

static PUCHAR   gPcieMap[8];                     /* 0 G52, 1 G6B, 2 G6F, 3 G8C, 4..7 TLMM GPIO20/79/80/81 -- READONLY */
static ULONG    gPcieMapMask = 0, gPcieMapped = 0;
static PCIE_SNAP gPcieLive, gPcieSnap0, gPciePrev;
static ULONG    gPcieN = 0, gPcieChgN = 0, gPcieChgDrop = 0;
static BOOLEAN  gPcieHave0 = FALSE;

static VOID PcieMapOnce(VOID)
{
    static const ULONG64 pa[4] = { QC_PA_GCC52, QC_PA_GCC6B, QC_PA_GCC6F, QC_PA_GCC8C };
    BOOLEAN fb;
    ULONG i;

    if (gPcieMapped) return;
    gPcieMapped = 1;
    for (i = 0; i < 4; i++) gPcieMap[i] = PepMap(pa[i], FALSE, &fb);
    for (i = 0; i < 4; i++) gPcieMap[4 + i] = PepMap(QC_PA_TLMM_N + 0x1000ULL * gPcieGpio[i], FALSE, &fb);
    for (i = 0; i < 8; i++) if (gPcieMap[i] != NULL) gPcieMapMask |= 1UL << i;
}

static VOID PcieSample(_Out_ PCIE_SNAP *s)
{
    ULONG i;

    RtlFillMemory(s, sizeof(*s), 0xFF);
    s->Layout = PEP_BUILD;
    s->Ms = PepNowMs();
    s->MapMask = gPcieMapMask;
    s->Rsv[0] = s->Rsv[1] = 0;
    for (i = 0; i < 4; i++) {
        s->GpioCtl[i] = Se6Rd(gPcieMap[4 + i], 0x0);
        s->GpioIo[i] = Se6Rd(gPcieMap[4 + i], 0x4);
    }
    s->Gdscr = Se6Rd(gPcieMap[1], 0x004);
    s->SlvQ2a = Se6Rd(gPcieMap[1], 0x010);
    s->SlvAxi = Se6Rd(gPcieMap[1], 0x014);
    s->MstrAxi = Se6Rd(gPcieMap[1], 0x01C);
    s->CfgAhb = Se6Rd(gPcieMap[1], 0x024);
    s->Aux = Se6Rd(gPcieMap[1], 0x028);
    s->Pipe = Se6Rd(gPcieMap[1], 0x02C);
    s->PhyAux = Se6Rd(gPcieMap[2], 0x004);
    s->Refgen = Se6Rd(gPcieMap[2], 0x02C);
    s->Clkref = Se6Rd(gPcieMap[3], 0x004);
    s->Vote = Se6Rd(gPcieMap[0], 0x008);
}

/* Таймер (PASSIVE). Лише Pcie4a0S != 0, раз на N тіків. Зміни DWORD 2..20 => PCIE_CHG (до 8 подій за знімок). */
static VOID PcieTick(VOID)
{
    PCIE_SNAP s;
    KIRQL old;
    ULONG i, ev = 0;
    const ULONG *a, *b;

    if (gPcieS == 0 || (gTick % gPcieS) != 0) return;
    if (!gPcieMapped) {
        PcieMapOnce();
        PcieRing(QC_EV_PCIE_ON, gPcieS, gPcieMapMask, 0);
    }
    PcieSample(&s);
    gPcieN++;
    if (gPcieHave0) {
        a = (const ULONG *)&gPciePrev;
        b = (const ULONG *)&s;
        for (i = 2; i <= 20; i++) {
            if (a[i] == b[i]) continue;
            gPcieChgN++;
            if (ev < 8) {
                PcieRing(QC_EV_PCIE_CHG, i, a[i], b[i]);
                ev++;
            } else {
                gPcieChgDrop++;
            }
        }
    }
    gPciePrev = s;
    KeAcquireSpinLock(&gQcLock, &old);
    if (!gPcieHave0) gPcieSnap0 = s;
    gPcieLive = s;
    KeReleaseSpinLock(&gQcLock, old);
    if (!gPcieHave0) {
        gPcieHave0 = TRUE;
        InterlockedExchange(&gFlushNow, 1);
    }
}

/* ---------------- Uar7_Ring: знімки GENI SE6 (лише під клоком) ---------------- */
#define UAR7_RING_N      32
#define UAR7_RING_MAGIC  0x37524155UL    /* "UAR7" */
#define SE6_O_MCMD0      0x600           /* geni-se.h SE_GENI_M_CMD0 */
#define SE6_O_MIRQ       0x610           /* SE_GENI_M_IRQ_STATUS */
#define SE6_O_SCMD0      0x630           /* SE_GENI_S_CMD0 */
#define SE6_O_SIRQ       0x640           /* SE_GENI_S_IRQ_STATUS */
#define SE6_O_TXFS       0x800           /* SE_GENI_TX_FIFO_STATUS */
#define SE6_O_RXFS       0x804           /* SE_GENI_RX_FIFO_STATUS (НЕ 0x780 RX_FIFOn -- читання вийняло б байт) */
#define SE6_O_IOS        0x908           /* SE_GENI_IOS: біт1 IO2_DATA_IN (CTS), біт0 RX_DATA_IN */
#define SE6_O_RFR        0x2AC           /* SE_UART_MANUAL_RFR (qcom_geni_serial.c): біт31 EN, біт1 NOT_READY (RTS) */
typedef struct _UAR7_REC {               /* 48 байт */
    ULONG Seq, Ms;                       /* Seq 1..; Ms -- KeQueryInterruptTime/10000 */
    ULONG Why;                           /* SE6_WHY_* | Skip << 8; 0 => регістри SE прочитано */
    ULONG Status, Ios, Rfr, MCmd0, MIrq, SCmd0, SIrq, TxFifo, RxFifo;   /* 0xFFFFFFFF -- не читали */
} UAR7_REC;
typedef struct _UAR7_RING {              /* REG_BINARY Uar7_Ring = 16 + 32 x 48 = 1552 байти */
    ULONG Magic, Layout, Seq, Rsv;
    UAR7_REC R[UAR7_RING_N];
} UAR7_RING;
C_ASSERT(sizeof(UAR7_REC) == 48);
C_ASSERT(sizeof(UAR7_RING) == 16 + UAR7_RING_N * 48);
static UAR7_RING gUar7Ring;                      /* живе (пише лише таймер), копіюється під gQcLock */
static UAR7_RING gUar7Snap;                      /* лише під gFlushLock */
static UAR7_REC gUar7Last;
static ULONG    gUar7Flushed = 0, gUar7N = 0, gUar7SkipN = 0, gUar7RecN = 0;

static VOID Uar7Tick(VOID)
{
    SE6_SNAP s;
    UAR7_REC r;
    KIRQL old;

    if (gUar7SnapS == 0 || gSe6On == 0 || (gTick % gUar7SnapS) != 0) return;
    RtlFillMemory(&r, sizeof(r), 0xFF);
    KeAcquireSpinLock(&gSe6Lock, &old);                      /* клок SE6 не зміниться посеред читання */
    Se6Snap(&s);
    r.Why = (s.Why & 0xFFUL) | ((s.Skip & 0xFFUL) << 8);
    if (s.Why == 0 && s.Skip == 0 && gSe6.Se != NULL) {
        r.Status = Se6Rd(gSe6.Se, SE6_O_GSTATUS);
        r.Ios = Se6Rd(gSe6.Se, SE6_O_IOS);
        r.Rfr = Se6Rd(gSe6.Se, SE6_O_RFR);
        r.MCmd0 = Se6Rd(gSe6.Se, SE6_O_MCMD0);
        r.MIrq = Se6Rd(gSe6.Se, SE6_O_MIRQ);
        r.SCmd0 = Se6Rd(gSe6.Se, SE6_O_SCMD0);
        r.SIrq = Se6Rd(gSe6.Se, SE6_O_SIRQ);
        r.TxFifo = Se6Rd(gSe6.Se, SE6_O_TXFS);
        r.RxFifo = Se6Rd(gSe6.Se, SE6_O_RXFS);
    }
    KeReleaseSpinLock(&gSe6Lock, old);
    gUar7N++;
    if (r.Why != 0) gUar7SkipN++;
    r.Ms = PepNowMs();
    if (gUar7RecN != 0 && RtlCompareMemory(&r.Why, &gUar7Last.Why, sizeof(r) - 2 * sizeof(ULONG)) ==
                              sizeof(r) - 2 * sizeof(ULONG) && r.Ms - gUar7Last.Ms < 60000UL) {
        return;                                              /* без змін і < 60 с від останнього запису */
    }
    gUar7RecN++;
    r.Seq = gUar7RecN;
    gUar7Last = r;
    KeAcquireSpinLock(&gQcLock, &old);
    gUar7Ring.R[(r.Seq - 1UL) % UAR7_RING_N] = r;
    gUar7Ring.Seq = r.Seq;
    KeReleaseSpinLock(&gQcLock, old);
}

static BOOLEAN QcRingsDirty(VOID)
{
    return (BOOLEAN)(QcRingDirty(&gPcieRing) || gUar7RecN != gUar7Flushed);
}

static VOID RpReadLive(_In_ WDFKEY Key);                     /* 3.0.0.25: pipapep_rpmh.h */
static VOID RpShutdown(VOID);
static VOID AdShutdown(VOID);                            /* pipapep_adsp.h */

/* ---------------- параметри ---------------- */

/* Спільне читання (DriverEntry і таймер). Значення немає => типове. */
static VOID QcReadLive(_In_ WDFKEY Key)
{
    DECLARE_CONST_UNICODE_STRING(nWlan, L"WlanEnMode");
    DECLARE_CONST_UNICODE_STRING(nKill, L"WlanEn_AutoKill");
    DECLARE_CONST_UNICODE_STRING(nQc, L"Pep_QcIfaces");
    DECLARE_CONST_UNICODE_STRING(nProd, L"ProdProfile");
    DECLARE_CONST_UNICODE_STRING(nProdMin, L"ProdFlushMin");
    DECLARE_CONST_UNICODE_STRING(nUar7, L"Uar7SnapS");
    DECLARE_CONST_UNICODE_STRING(nPcie, L"Pcie4a0S");
    DECLARE_CONST_UNICODE_STRING(nWait, L"Se6WaitDurableMs");
    ULONG v, raw, eff, prevEff, prod, prodMin;

    v = 0;
    gWlanEnModeRaw = NT_SUCCESS(WdfRegistryQueryULong(Key, &nWlan, &v)) ? v : 0UL;
    v = 0;
    gWlanKillPar = NT_SUCCESS(WdfRegistryQueryULong(Key, &nKill, &v)) ? v : 0UL;

    v = 0;
    raw = NT_SUCCESS(WdfRegistryQueryULong(Key, &nQc, &v)) ? v : 0UL;
    eff = (raw == 1 || raw == 2) ? 1UL : 0UL;                /* .22: 2 => 1 (QC_L2_ALLOWED 0) */
    prevEff = (ULONG)InterlockedExchange(&gQcLevel, (LONG)eff);
    if (raw != gQcLevelRaw || eff != prevEff) {
        PcieRing(QC_EV_LEVEL, raw, eff, prevEff);
        gQcDiFail = 0;                                       /* нова спроба після зміни */
    }
    if (raw == 2 && gQcLevelRaw != 2) {
        gQcL2Logged++;
        PcieRing(QC_EV_L2OFF, 2, 0, 0);                      /* «level 2 disabled in .22» */
    }
    gQcLevelRaw = raw;

    v = 0;
    prod = (NT_SUCCESS(WdfRegistryQueryULong(Key, &nProd, &v)) && v == 1) ? 1UL : 0UL;
    v = 0;
    prodMin = (NT_SUCCESS(WdfRegistryQueryULong(Key, &nProdMin, &v)) && v >= 1 && v <= 60) ? v : 10UL;
    if (prod != (ULONG)gProd || prodMin != gProdFlushMin) {
        PcieRing(QC_EV_PROD, prod, prodMin, (ULONG)gProd);
        InterlockedExchange(&gFlushNow, 1);                  /* зафіксувати зміну профілю одразу */
    }
    gProdFlushMin = prodMin;
    InterlockedExchange(&gProd, (LONG)prod);

    v = 0;
    v = NT_SUCCESS(WdfRegistryQueryULong(Key, &nUar7, &v)) ? v : 0UL;
    v = (v > 60) ? 60UL : v;
    if (v != gUar7SnapS) PcieRing(QC_EV_UAR7, v, (ULONG)gSe6On, 0);
    gUar7SnapS = v;
    v = 0;
    v = NT_SUCCESS(WdfRegistryQueryULong(Key, &nPcie, &v)) ? v : 0UL;
    gPcieS = (v > 60) ? 60UL : v;
    v = 0;
    v = NT_SUCCESS(WdfRegistryQueryULong(Key, &nWait, &v)) ? v : 0UL;
#if SE6_WAIT_ALLOWED
    gSe6WaitMs = (v > 60000) ? 60000UL : v;                  /* pipapep_se6.h; DriverEntry читає Se6ReadParameters */
#else
    gSe6WaitMs = 0;                                          /* r2: очікування вимкнене при компіляції */
#endif
}

/* PepReadParameters (DriverEntry). */
static VOID QcReadParameters(_In_ WDFKEY Key)
{
    DECLARE_CONST_UNICODE_STRING(nPend, L"WlanEn_Pend");
    ULONG v = 0;

    if (NT_SUCCESS(WdfRegistryQueryULong(Key, &nPend, &v))) gWlanPendPrev = v;
    QcReadLive(Key);
}

/* DriverEntry після Se6Entry. Авто-kill WLAN_EN: попередній бут застосував WLAN_EN і не дожив 30 с. */
static VOID QcEntry(VOID)
{
    ULONG z = 0, one = 1;

    KeInitializeSpinLock(&gQcLock);
    if (gWlanPendPrev == 0) return;
    gWlanAutoKillNow = 1;
    gWlanKillSt = PepParamPutEx(L"WlanEnMode", REG_DWORD, &z, sizeof(z), TRUE);
    (VOID)PepParamPutEx(L"WlanEn_AutoKill", REG_DWORD, &one, sizeof(one), TRUE);
    (VOID)PepParamPutEx(L"WlanEn_Pend", REG_DWORD, &z, sizeof(z), TRUE);
    gWlanEnModeRaw = 0;
    gWlanKillPar = 1;
    PcieRing(QC_EV_WLEN, WLEN_KILL, gWlanPendPrev, (ULONG)gWlanKillSt);
    InterlockedExchange(&gFlushNow, 1);
}

/* IRP_MJ_SHUTDOWN (PepEvtShutdown, PASSIVE): чисте вимкнення до 30 с після WLAN_EN -- не причина для авто-kill. */
static VOID QcShutdown(VOID)
{
    ULONG z = 0;
    if (gWlanApplied != 0 && !gWlanPendClr) {
        gWlanPendClrSt = PepParamPut(L"WlanEn_Pend", REG_DWORD, &z, sizeof(z));
        if (NT_SUCCESS(gWlanPendClrSt)) gWlanPendClr = TRUE;
    }
    RpShutdown();                                            /* 3.0.0.25: Rpmh_Pend=0 при чистому вимкненні */
    AdShutdown();                                            /* 3.0.0.28: засувка, Adsp_Pend=0; заліза не чіпає */
}

/* Таймер (PASSIVE). */
static VOID WlanEnTick(VOID)
{
    ULONG z = 0, one = 1, ctl0, io0, ctl1, io1, code;
    KIRQL old;
    BOOLEAN fb;
    NTSTATUS st;

    if (gWlanApplied != 0 && !gWlanPendClr && PepNowMs() - gWlanMs >= 30000UL) {
        gWlanPendClrSt = PepParamPut(L"WlanEn_Pend", REG_DWORD, &z, sizeof(z));
        if (NT_SUCCESS(gWlanPendClrSt)) gWlanPendClr = TRUE;
    }
    if (gWlanEnModeRaw != 1) {
        if (gWlanApplied != 0) {
            gWlanWhy = 3;
            if (!gWlanLowLogged) {                           /* 1 -> 0: НЕ опускаємо, лише подія (раз на перехід) */
                gWlanLowLogged = TRUE;
                PcieRing(QC_EV_WLEN, WLEN_IGN_LOW, gWlanEnModeRaw, 0);
                InterlockedExchange(&gFlushNow, 1);
            }
        } else {
            gWlanWhy = 1;
        }
        return;
    }
    gWlanLowLogged = FALSE;
    if (gWlanApplied != 0) {
        gWlanWhy = 0;
        return;                                              /* раз на бут */
    }
    if (gWlanKillPar != 0 || gWlanAutoKillNow != 0) {        /* r2 (рев'ю): і авто-kill цього буту */
        gWlanWhy = 2;
        return;
    }
    if (gWlanPin == NULL) {
        gWlanPin = PepMap(QC_PA_TLMM_N + 0x1000ULL * QC_WLEN_GPIO, TRUE, &fb);
        if (gWlanPin == NULL) {
            gWlanWhy = 5;
            return;
        }
    }
    st = PepParamPut(L"WlanEn_Pend", REG_DWORD, &one, sizeof(one));   /* з ZwFlushKey; до smss -- помилка, повтор */
    gWlanPendSt = st;
    if (!NT_SUCCESS(st)) {
        gWlanPendFailN++;
        gWlanWhy = 6;
        return;
    }
    KeAcquireSpinLock(&gSe6Lock, &old);                      /* той самий лок, що й записи SE6 у TLMM/GCC */
    ctl0 = Se6Rd(gWlanPin, 0x0);
    io0 = Se6Rd(gWlanPin, 0x4);
    if ((ctl0 & 0x3FFUL) == QC_WLEN_CFG && (io0 & QC_TLMM_OUT) != 0) {
        code = WLEN_ALREADY;
    } else {
        Se6Wr(gWlanPin, 0x4, QC_TLMM_OUT);                   /* спершу OUT=1 ... */
        Se6Wr(gWlanPin, 0x0, QC_WLEN_CFG);                   /* ... потім OE: без low-імпульсу */
        code = WLEN_WROTE;
    }
    ctl1 = Se6Rd(gWlanPin, 0x0);
    io1 = Se6Rd(gWlanPin, 0x4);
    KeReleaseSpinLock(&gSe6Lock, old);
    if ((ctl1 & 0x3FFUL) != QC_WLEN_CFG || (io1 & QC_TLMM_OUT) == 0) code |= WLEN_BADRB;
    gWlanCtl0 = ctl0;
    gWlanIo0 = io0;
    gWlanCtl1 = ctl1;
    gWlanIo1 = io1;
    gWlanCode = code;
    gWlanMs = PepNowMs();
    gWlanApplied = 1;
    gWlanWhy = 0;
    PcieRing(QC_EV_WLEN, code, (ctl0 & 0xFFFFUL) | (io0 << 16), (ctl1 & 0xFFFFUL) | (io1 << 16));
    InterlockedExchange(&gFlushNow, 1);
}

/* PepEvtTimer, після Se6Tick (PASSIVE). */
static VOID QcTick(_In_ WDFDEVICE Dev)
{
    WDFKEY key;

    if ((gTick % QC_POLL_TICKS) == 0) {
        gParPollSt = WdfDriverOpenParametersRegistryKey(WdfGetDriver(), KEY_READ, WDF_NO_OBJECT_ATTRIBUTES, &key);
        if (NT_SUCCESS(gParPollSt)) {
            QcReadLive(key);
            RpReadLive(key);                                 /* 3.0.0.25 */
            WdfRegistryClose(key);
            gParPollN++;
        }
    }
    QcDiTick(Dev);
#if QC_L2_ALLOWED
    QcDiL2Tick(Dev);
#endif
    WlanEnTick();
    PcieTick();
    Uar7Tick();
}

/* PepFlushLocked (під gFlushLock, PASSIVE). */
static VOID QcFlush(_In_ WDFKEY Key)
{
    ULONG n[QC_FN_N], q[QC_FN_N], i;
    PCIE_SNAP live, s0;
    BOOLEAN have0;
    KIRQL old;

    PutU(Key, L"Qc_Level", (ULONG)gQcLevel);
    PutU(Key, L"Qc_LevelRaw", gQcLevelRaw);
    PutU(Key, L"Qc_L2Logged", gQcL2Logged);
    PutU(Key, L"Qc_DiReg", (ULONG)gQcDiReg);
    PutU(Key, L"Qc_DiRegSt", (ULONG)gQcDiRegSt);
    PutU(Key, L"Qc_DiSetSt", (ULONG)gQcDiSetSt);
    PutU(Key, L"Qc_DiOn", (ULONG)gQcDiOn);
    PutU(Key, L"Qc_DiN", gQcDiN);
    PutU(Key, L"Qc_DiFail", gQcDiFail);
    PutU(Key, L"Qc_QiN", (ULONG)gQcQiN);
    PutU(Key, L"Qc_QiOk", (ULONG)gQcQiOk);
    PutU(Key, L"Qc_QiRej", (ULONG)gQcQiRej);
    PutU(Key, L"Qc_QiOther", (ULONG)gQcQiOther);
    PutU(Key, L"Qc_QiOtherLast", (ULONG)gQcQiOtherLast);
    PutU(Key, L"Qc_RefN", (ULONG)gQcRefN);
    PutU(Key, L"Qc_DerefN", (ULONG)gQcDerefN);
    for (i = 0; i < QC_FN_N; i++) {
        n[i] = (ULONG)gQcCallN[i];
        q[i] = (ULONG)gQcCallIrql[i];
    }
    PutB(Key, L"Qc_CallN", n, sizeof(n));
    PutB(Key, L"Qc_CallIrql", q, sizeof(q));

    PutU(Key, L"WlanEn_Mode", gWlanEnModeRaw);
    PutU(Key, L"WlanEn_Applied", gWlanApplied);
    PutU(Key, L"WlanEn_Why", gWlanWhy);
    PutU(Key, L"WlanEn_Code", gWlanCode);
    PutU(Key, L"WlanEn_Ctl0", gWlanCtl0);
    PutU(Key, L"WlanEn_Io0", gWlanIo0);
    PutU(Key, L"WlanEn_Ctl1", gWlanCtl1);
    PutU(Key, L"WlanEn_Io1", gWlanIo1);
    PutU(Key, L"WlanEn_Ms", gWlanMs);
    PutU(Key, L"WlanEn_PendSt", (ULONG)gWlanPendSt);
    PutU(Key, L"WlanEn_PendFailN", gWlanPendFailN);
    PutU(Key, L"WlanEn_PendClrSt", (ULONG)gWlanPendClrSt);
    PutU(Key, L"WlanEn_PendPrev", gWlanPendPrev);
    PutU(Key, L"WlanEn_AutoKill", gWlanKillPar);
    PutU(Key, L"WlanEn_AutoKillNow", gWlanAutoKillNow);
    PutU(Key, L"WlanEn_KillSt", (ULONG)gWlanKillSt);

    PutU(Key, L"Prod_Profile", (ULONG)gProd);
    PutU(Key, L"Prod_FlushMin", gProdFlushMin);
    PutU(Key, L"Prod_FlushN", gProdFlushN);
    PutU(Key, L"Par_PollN", gParPollN);
    PutU(Key, L"Par_PollSt", (ULONG)gParPollSt);

    PutU(Key, L"Pcie_S", gPcieS);
    PutU(Key, L"Pcie_N", gPcieN);
    PutU(Key, L"Pcie_ChgN", gPcieChgN);
    PutU(Key, L"Pcie_ChgDrop", gPcieChgDrop);
    PutU(Key, L"Pcie_MapMask", gPcieMapMask);
    KeAcquireSpinLock(&gQcLock, &old);
    live = gPcieLive;
    s0 = gPcieSnap0;
    have0 = gPcieHave0;
    KeReleaseSpinLock(&gQcLock, old);
    if (have0) {
        PutB(Key, L"Pcie_Live", &live, sizeof(live));
        PutB(Key, L"Pcie_Snap0", &s0, sizeof(s0));
    }
    QcRingSnapshot(&gPcieRing, &gPcieRingSnap, PCIE_RING_MAGIC);
    PutU(Key, L"Pcie_RingSeq", gPcieRingSnap.Seq);
    PutB(Key, L"Pcie_Ring", &gPcieRingSnap, sizeof(gPcieRingSnap));

    PutU(Key, L"Uar7_S", gUar7SnapS);
    PutU(Key, L"Uar7_N", gUar7N);
    PutU(Key, L"Uar7_SkipN", gUar7SkipN);
    PutU(Key, L"Uar7_RecN", gUar7RecN);
    if (gUar7RecN != 0) {
        KeAcquireSpinLock(&gQcLock, &old);
        gUar7Snap = gUar7Ring;
        KeReleaseSpinLock(&gQcLock, old);
        gUar7Snap.Magic = UAR7_RING_MAGIC;
        gUar7Snap.Layout = PEP_BUILD;
        gUar7Snap.Rsv = 0;
        PutB(Key, L"Uar7_Ring", &gUar7Snap, sizeof(gUar7Snap));
        gUar7Flushed = gUar7Snap.Seq;
    }
}
