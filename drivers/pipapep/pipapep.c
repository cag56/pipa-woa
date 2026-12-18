// SPDX-License-Identifier: MIT
// Shared-looking lines: WDK/KMDF API boilerplate (WDF types and *_INIT macros, PEP_DPM_* / IOCTL_HID_* case labels from
// pepfx.h / hidport.h) and register names from public Linux headers are kept as-is; all logic is original.
/*
 * pipapep.c v3 — Power Engine Plugin (PEP) для pipa (Xiaomi Pad 6, SM8250), Windows 11 ARM64 (26100).
 *
 * v2 (лишається як біт 0x1): KMDF FDO на ACPI\PIPA0002 (\_SB.PEP0) + PoFxRegisterPluginEx (PEP_INFORMATION v3);
 *   DPM приймає лише білий список (\_SB.UCP0 / QCOM257D) і все «виконує» без заліза — це лікує Code 10 у UCP0
 *   (qcusbctcpm8250 вимагає PEP для PoFxRegisterComponentPerfStates). Деталі v2 — NOTES.md §1–§9.
 *
 * v3 додає етапи W66 (CPU через EPSS), кожен — окремим бітом PepMode (читається ЛИШЕ в DriverEntry):
 *   0x00  інертна заглушка: ні PoFx, ні MMIO (як v1);
 *   0x01  V2: PEP з DPM, білий список UCP0;
 *   0x02  R1: лише ЧИТАННЯ EPSS +0x0/+0x20/+0x320/+0xb0 трьох доменів (0x18591000/0x18592000/0x18593000);
 *   0x04  R2: лише ЧИТАННЯ EPSS LUT +0x100 / VLUT +0x200 і TSENS 0x0C263000/0x0C265000 +0xA0+4n;
 *   0x08  E1: PPM-колбек, приймаємо \_SB.SYSM.CLUS.CPU0..7, але БЕЗ P-станів і без idle-станів
 *             (QUERY_CAPABILITIES: Perf=FALSE, IdleStateCount=0; LPI_SUPPORTED: OverrideLpiStates=FALSE => _LPI з DSDT);
 *   0x10  E2: P-стани: запис ЛИШЕ індексу LUT у +0x320 (або +0x320+4i, якщо +0xb0 біт0 = per-core).
 *             Працює лише разом з R1+R2+E1 (інакше біт ігнорується), лише якщо LUT/TSENS пройшли перевірку.
 *   Біти незалежні: напр. 0x3 = v2+R1, 0x7 = v2+R1+R2, 0xF = +E1, 0x1F = все.
 *
 * Ніколи не пишемо +0xb0 (dcvs_ctrl), +0x308 (intr_clr), LMh, TSENS. Домен з enable(+0x0 біт0)=0 далі не читаємо.
 * Відображення MMIO: MmMapIoSpaceEx(NOCACHE) на PASSIVE, лише вирівняні 32-бітні звернення; для R — READONLY.
 *
 * FAIL-SAFE (гл. PepFailSafe): «безпечний індекс» домену = +0x320 (і +0x320+4i у per-core), прочитаний у DriverEntry
 *   ДО будь-якого нашого запису. Причини: TSENS не читається / LUT не пройшла перевірку / збій PoFx / неочікуване
 *   критичне сповіщення / D0Exit / unload / unregister CPU / вхід у системний стан. Тоді: прапор gFailSafe (маска
 *   причин) => чекаємо, поки допишуть ті, хто вже всередині запису, => пишемо безпечні індекси в домени, куди ми
 *   писали => більше НІЧОГО не пишемо до ребуту (PERF_SET повертає TRUE без запису).
 *
 * Тепловий обмежувач (E2): passive-таймер 1 с читає TSENS0 датчики 1,5,7,10,15 (з 3.0.0.18 рішення — 1..15, див. нижче);
 *   PepThrMode=0: > PepTempSoft => стеля SoftIdx = min(безпечний, MaxIdx-2), > PepTempHard => індекс 0.
 *   Температура не оновлювалась > 5 с => стеля SoftIdx (обидва режими).
 *   TSENS: 3 невалідні відліки поспіль => fail-safe (лише при E2; на R2 — лог).
 *
 * Діагностика — Pep_* у HKLM\SYSTEM\CurrentControlSet\Enum\ACPI\PIPA0002\<inst>\Device Parameters, раз на 2 с;
 *   ZwFlushKey раз на 30 с, при FailSafe і в D0Exit. Список — NOTES.md §10.
 *
 * 3.0.0.14 (NOTES §10.14): BOOT-START (StartType=0, Group=Base), щоб PoFxRegisterPluginEx (уже синхронно в DriverEntry)
 *   відбувся ДО ініціалізації процесорів. Kill-switch Parameters\Enable (REG_DWORD 0 => DriverEntry одразу SUCCESS, навіть
 *   без WdfDriverCreate). Повний perf-ланцюжок PPM за §5.2: 0x01 (DiscretePerformanceStateCount = рядки LUT до стелі),
 *   0x0B, 0x29, 0x2A (за dcvs_ctrl), 0x0C, 0x2B/0x0D, 0x21. Бар'єр частоти й кап — без змін (3.0.0.13).
 *
 * 3.0.0.15 (NOTES §10.15): = 3.0.0.14 + ЛИШЕ лог. Перші виклики до 4 різних необроблених PPM-ID >= 0x2C (default-гілка:
 *   0x2D/0x2E/0x30/0x31/0x32/0x33/...) — ID, CPU, IRQL, UTC, Data != NULL, до 64 байт *Data у межах сторінки Data
 *   (лише IRQL <= DISPATCH, канонічна адреса, MmIsAddressValid) — у фіксованому статичному буфері; Pep_Unk<N>_* пише таймер/D0Exit. Відповіді (FALSE) і поведінка — як у 3.0.0.14.
 *
 * 3.0.0.16 (NOTES §10.16, реверс fxppm.sys: ~/pipa/windows/research/ntos-ppm-20261130/REPORT.md §3.2/§6): fxppm
 *   InitPepPerfStates першим вимагає FeedbackCounterCount != 0 (інакше E0xB і біт PEP-perf знято => 0x0B не шлеться).
 *   0x01: FeedbackCounterCount = perf ? 1 : 0. 0x09: один лічильник INSTANTANEOUS/FREQUENCY, NominalRate = Nominal МГц
 *   домену (= 0x0B Nominal = Frequency стану Nominal у 0x29). 0x0A: МГц останнього застосованого індексу домену з кешу
 *   (до gE2On — Nominal), без MMIO/локів. Mhz[0..AdvTop] кожного домену має строго зростати (E0x18), інакше P-стани
 *   не оголошуємо (E2_ArmWhy=14, Pep_MhzBad). 0x2C/0x2F тепер FALSE + знімок (fxppm ігнорує їх статус).
 *
 * 3.0.0.17 (NOTES §10.17): 0x0A = РЕАЛЬНА частота домену з EPSS +0x20 (L після LMh, 7:0) одним вирівняним 32-біт
 *   читанням через READONLY-відображення R1 (опубліковане раз у PepHwInit, ніколи не знімається), без локів/алокацій/
 *   реєстру; L поза [15, maxL LUT] / ще не відображено / fail-safe переходу живлення => кеш Mhz[LastIdx] (gE2On),
 *   далі Mhz[Safe] (безпечний індекс, З1), далі Nominal. Значення обрізано до Nominal. 0x0A обходить спільний пролог
 *   PepPpmNotify: лічильники — per-CPU рядки кешу (З2), мітка/маска — раз на CPU. E2_ArmWhy=14 має пріоритет (З3).
 *
 * 3.0.0.18 (NOTES §10.18): ступінчастий тепловий обмежувач з гістерезисом (PepThrMode=1, типовий; 0 = стара поведінка
 *   «обрив до SoftIdx»): T > Soft => gold/prime -1/-2/-3 індекси за тік (смуги Soft/Mid/High), silver 0/-1/-1, не нижче
 *   PepThrFloor; Soft-Hyst < T <= Soft — утримання; T <= Soft-Hyst — +1 кожні PepThrUpS с після PepThrHoldS с;
 *   T > Hard — 0 усім до T <= Soft-Hyst, далі Floor. Логіка — чиста функція pepthr.h (та сама в test/thrsim.c).
 *   Рішення — за максимумом TSENS0 1..15 (PepTsSet=1), fail-safe FS_TSENS — як раніше, лише за п'ятьма старими.
 *   Журнал: Pep_ThrRing (64 події), Pep_ThrTBand, Pep_D*_ResS, CapMin/CapDn/CapUp, ThrRev. Підсумок буту Pep_Sum
 *   (щофлаш; D0Exit => Clean=1) і ротація на старті (PepEvtDeviceAdd): Pep_SumPrev1..3, Pep_*Prev, Pep_BootSeq,
 *   Pep_TmaxEver. FS_D0EXIT більше не вимикає MMIO у 0x0A назавжди: D0Entry знімає цей біт (лише для 0x0A, gNoMmio;
 *   засувка gFailSafe — до ребуту, як і раніше). Бар'єр, кап, LMh, 0x0A/0x09/0x0B, ETW — без змін.
 *
 * 3.0.0.19 (NOTES §10.19, pipapep_se6.h): сервіс UART QUP0 SE6 для \_SB.UAR7 (BT QCA6390, qcuart8180.sys), ВИМКНЕНИЙ
 *   типово (Parameters\Se6Enable=0: UAR7 не приймаємо, у GCC/TLMM/SE6 нічого не пишемо, лише проба-читання в DriverEntry
 *   => Se6_* у Device Parameters). Se6Enable=1: голоси GCC, RCG SE6 за PoFxPowerControl {3404daac-...}, піни qup6.
 *   Авто-kill: Se6_Tries (+1 на кожен бут із Se6Enable=1, > 1 => Se6Enable=0, Se6_AutoKill=1; скидає w3.ps1).
 *   Діагностика: IRP_MJ_SHUTDOWN control device пише Pep_ShutN і Pep_Sum.Clean=1 (у .18 Clean писав лише D0Exit, який
 *   при shutdown не приходить => Clean завжди 0). Тепловий обмежувач, лічильники, бар'єр, E2 — = 3.0.0.18.
 *
 * 3.0.0.20 (NOTES §10.20, pipapep_se6.h): SE6 — hwcg-критерій «гілка тактована» (s_ahb HW_CTL + голос), GPLL0: власний
 *   OR-голос 0x152018 біт0 + перевірка MODE PLL (0x100000, лише читання) замість вимоги APPS-голосу; SE6_SNAP 40 DWORD
 *   (0..31 без змін); Se6_PrepRate, LastRes, RateOkN, Gpll0Wr/Lost/Mode, VoteLive, CbcrLive, ProbeWhy, LiveWhy. Решта — = 3.0.0.19.
 *
 * 3.0.0.21 (NOTES §10.21, pipapep_se6.h): Se6NoGate (F>0 UAR7 лише лог, клок/голос/GPLL0 тримаються + keep-alive у
 *   Se6Tick), кільце подій UAR7 Se6_Ring (16 + 64 x 24 Б, флаш щосекунди при нових подіях; Se6RingZw=1 => ZwFlushKey),
 *   KbCallbackTriageDumpData (кільце в minidump), BtEnLowMs. Типово (INF: 0/0/100) поведінка = 3.0.0.20 + журнал.
 *
 * 3.0.0.22 (NOTES §10.22, pipapep_qc.h): хвиля 4a0 Wi-Fi. Усе нове ВИМКНЕНЕ (INF: 0) і перечитується НА ЛЬОТУ таймером
 *   раз на 5 с (Services\pipapep\Parameters): WlanEnMode (GPIO20 0x3C3 + OUT=1, раз на бут, авто-kill WlanEn_Pend),
 *   Pep_QcIfaces (device interface {55beca03} + QUERY_INTERFACE {a0e1dd36}/{99f8bbdb} із заглушками-лічильниками; 2 =
 *   заблоковано), Pcie4a0S (знімок лише GCC/TLMM PCIe0), Uar7SnapS (кільце GENI SE6 під клоком), ProdProfile (Device
 *   Parameters лише на подію або раз на ProdFlushMin хв). Кільце Pcie_Ring (16 + 64 x 24 Б). Поведінка з INF-типовими
 *   = 3.0.0.21 + обробник IRP_MN_QUERY_INTERFACE, що при рівні 0 лише передає IRP далі.
 *
 * 3.0.0.26 (NOTES §10.26, peptscap.h + pipapep_tscap.h): модуль «TSENS-кап» 75/80 °C за вимикачем TsCapMode (типово 0 =
 *   поведінка 3.0.0.22; 1 = лише лог; 2 = у цій збірці відмова, діє як 1: TSC_CAP_ALLOWED 0). Власних записів у залізо немає: ще одна стеля в PepDomCap,
 *   індекс пише наявний E2; readback +0x320, відкат, FS_TSCAP, авто-kill TsCap_Pend. Містить модуль 1 з .25 (RpmhMode); без A+2 з .24.
 *
 * 3.0.0.27 (NOTES §10.27, pepepss.h + pipapep_epss.h): модуль 3 «EPSS напряму» за вимикачем EpssMode (типово 0 = поведінка
 *   3.0.0.26; 1 = лише лог без нового MMIO; 2 = у цій збірці відмова, діє як 1: EPS_WR_ALLOWED 0). Режим 2 (окрема збірка) —
 *   фіксований рядок LUT у +0x320 лише в буті БЕЗ E2, стелі TSENS 75/80 °C, FS_EPSS, авто-kill Epss_Pend.
 *
 * 3.0.0.28 (NOTES §10.28, pepadsp.h + pipapep_adsp.h): модуль 4 «ADSP rails» за вимикачем AdspMode (типово 0 = поведінка
 *   3.0.0.27; 1 = dry: відображення лише на читання cmd-db / MSGRAM AOP / сторінки RSC, план записів у лог; 2 = самоперевірка
 *   бута C і 3 = сервіс pepif v2 {5ceceab2} для pipadsp — у цій збірці лише dry / без інтерфейсу: ADSP_WR_ALLOWED 0).
 *   Окрема збірка: QMP load_state adsp on/off через IPCC SEND_ID, голоси LCX/LMX (індекс hlvl) у TCS0 DRV2, Pin/Hold.
 *
 * 3.0.0.29 (NOTES §10.28, гілка pep-mod-29): джерело для збірки бута C. Типова збірка, як і .28, не пише (ADSP_WR_ALLOWED 0), і
 *   тепер у ній немає самого коду запису модуля 4: AdIoWr (WRITE_REGISTER_ULONG), відображення PAGE_READWRITE, відображення IPCC
 *   і тіло AdArm стоять під #if ADSP_WR_ALLOWED. Збірка бута C: ADSP_WR_ALLOWED=1 і випадковий ADSP_TEST_KEY, обидва лише ззовні
 *   (властивості msbuild AdspWrAllowed / AdspTestKey у pipapep.vcxproj; у git значень немає; дозвіл без ключа не компілюється).
 *   Без ADSP_SVC_KEY сервісу pepif у такій збірці немає. Перевірка gAdStop перед зняттям маркера -- під gAdMx.
 *
 * 3.0.0.30 (NOTES §10.30, гілка pep-mod-30; план pipadsp 0.3 Р1): транспорт pepif для бута E. У збірці з ADSP_WR_ALLOWED 1 і
 *   ADSP_SVC_KEY (властивості msbuild AdspWrAllowed / AdspSvcKey, ключ лише ззовні) PepEvtDeviceAdd при AdspMode 3, правильному
 *   AdspSvcKey і без kill реєструє device interface {5ceceab2} (WdfDeviceCreateDeviceInterface, KMDF вмикає його на старті), щоб
 *   pipadsp знайшов цей стек і отримав pepif v2 через IRP_MN_QUERY_INTERFACE (AdQueryInterface -- без змін). Діагностика:
 *   Adsp_DiSt (лише збірка E, лише режим 3). У типовій збірці і збірці бута C коду інтерфейсу немає; поза AdspMode 3 -- як .29.
 *
 * 3.0.0.32 (NOTES §10.32, pepslp0.h, гілка sleep-m0-sprint; plans/sleep-drips-20261215.md M0): модуль сну M0 «SlpHist», ЛИШЕ
 *   читання/лічильники, за вимикачем Parameters\SleepM0 (REG_DWORD; лише 1 вмикає; відсутній/0 => gSlp0.On = 0 і жоден
 *   новий рядок коду, крім читання SleepM0 у PepReadParameters, не виконується; INF значення не ставить). Кожен REGISTER_DEVICE
 *   (причина відмови, ID, компоненти, F-стани), 0x25/0x26 за індексом координованого стану + час, Veto (наш Status != SUCCESS,
 *   у M0 завжди 0), 0x18 epoch, 0x27/0x28, F/D-стани прийнятих пристроїв. Дамп Pep_Slp_* у Device Parameters лише поза
 *   epoch/системним станом. Жодного нового запису в залізо, RPMh, TCS, PMIC; відповіді ядру — як у 3.0.0.31.
 *
 * 3.0.0.33 (NOTES §10.33, pepbcm.h, pipapep_bcm.h, гілка ddr-bcm-sprint; plans/ddr-bcm-design-20261215.md): модуль DDR/BCM --
 *   голоси BCM SH4/SH0/MC0/ACV (адреси й aux лише з cmd-db) рівнями 1017/2092/2736 МГц, ЛИШЕ через TCS1 APPS RSC DRV2, кап
 *   TSENS 75/80 °C. Вимикач Parameters\BcmMode (INF не ставить): відсутній/0 => gBcm.On = 0, жоден новий рядок, крім читання
 *   BcmMode у PepReadParameters, не виконується (= 3.0.0.32); 1 -- лише читання й журнал (cmd-db, голоси, стан TCS);
 *   2 -- запис, лише разом з BcmWriteOk = 1. Запис ПОТРЕБУЄ рев'ю opus, бенчмарку Windows і Y власника. M0 не змінено.
 *
 * 3.0.0.34 (NOTES §10.34, pepsst.h, pipapep_sst.h, гілка sleep-m1-sprint; plans/sleep-m1-20261217.md): модулі сну
 *   M1 «SlpStats» -- лише ЧИТАННЯ rpmh sleep stats AOP @0x0C3F0000 (sm8250.dtsi:5081-5083, qcom_stats.c rpmh_data: +0x48, 3
 *   записи aosd/cxsd/ddr), знімки на базі / вході й виході low-power epoch; M2 «SlpQuiet» -- у epoch, коли жоден модуль
 *   керування не активний, тік 30 с і без PepFlush. Вимикачі Parameters\SlpStats, Parameters\SlpQuiet (лише 1; INF не ставить):
 *   обидва відсутні/0 => gSlg.On = 0, жоден новий рядок, крім читання двох значень у PepReadParameters, не виконується
 *   (= 3.0.0.33). Записів у залізо, RPMh, TCS, PMIC, SMC немає. M0 і BCM не змінено.
 *
 * PEP не можна відреєструвати => драйвер «прибито» (control device + ObReferenceObject + StaticStopRemove).
 * Збірка: KMDF 1.33, ARM64, MSBuild+WDK у CI. Структури/ID PPM звірено з pepfx.h WDK 10.0.26100 (NuGet 26100.6584).
 */
#include <ntifs.h>     /* ZwFlushBuffersFile (дослід E1 файлом); включає ntddk.h */
#include <wdf.h>

#pragma warning(push)
#pragma warning(disable:4068)   /* pepfx.h: "#pragma push" (невідома прагма) */
#pragma warning(disable:4201)   /* nameless struct/union */
#pragma warning(disable:4214)   /* bit field types other than int */
#include <pepfx.h>
#pragma warning(pop)
#include "pepthr.h"    /* 3.0.0.18: чиста логіка кроків обмежувача (без залежностей від ядра) */
#include "peptscap.h"  /* 3.0.0.26: чиста логіка модуля «TSENS-кап» */
#include "pepepss.h"   /* 3.0.0.27: чиста логіка модуля «EPSS напряму» */
/* 3.0.0.32: модуль сну M0 (pepslp0.h) — лише лічильники; атомарні операції ядра (колбеки PPM до HIGH_LEVEL) */
#define SLP0_INC(p)        InterlockedIncrement((volatile LONG *)(p))
#define SLP0_XCHG(p, v)    InterlockedExchange((volatile LONG *)(p), (LONG)(v))
#define SLP0_XCHG64(p, v)  InterlockedExchange64((volatile LONG64 *)(p), (LONG64)(v))
#define SLP0_ADD64(p, v)   InterlockedAdd64((volatile LONG64 *)(p), (LONG64)(v))
#include "pepslp0.h"   /* 3.0.0.32: SleepM0=0 (типово) => нічого */
static SLP0 gSlp0;     /* нулі => On = 0 до PepReadParameters */
/* 3.0.0.33: модуль DDR/BCM (pepbcm.h + pipapep_bcm.h); BcmMode відсутній/0 => gBcm.On = 0, жоден рядок модуля не виконується */
#define BCM_XCHG(p, v)     InterlockedExchange((volatile LONG *)(p), (LONG)(v))
#include "pepbcm.h"    /* 3.0.0.33: чиста логіка BCM (голоси SH4/SH0/MC0/ACV, TCS1, кап TSENS) */
static BCM_GLB gBcm;   /* нулі => On = 0 до PepReadParameters */
/* 3.0.0.34: модулі сну M1/M2 (pepsst.h + pipapep_sst.h); SlpStats і SlpQuiet відсутні/0 => gSlg.On = 0, жоден рядок не виконується */
#define SST_XCHG(p, v)     InterlockedExchange((volatile LONG *)(p), (LONG)(v))
#define SST_INC(p)         InterlockedIncrement((volatile LONG *)(p))
#include "pepsst.h"    /* 3.0.0.34: чиста логіка M1 (rpmh sleep stats, лише читання) і M2 (тихий тік) */
static SLG gSlg;       /* нулі => On = 0 до PepReadParameters */
static VOID Slp0NoteReg(_In_ PPEP_REGISTER_DEVICE R, _In_ ULONG Why, _In_ ULONG Slot);

#define PEP_VER           3UL
#define PEP_BUILD         0x00030023UL   /* = DriverVer 3.0.0.35 (.25 -- rpmh, .26 -- TSENS, .27 -- EPSS, .28 -- ADSP rails, .29 -- бут C,
                                          * .30 -- device interface pepif для бута E, .31 -- нове значення AdspSvcKey, логіка як .30,
                                          * .32 -- модуль сну M0 за SleepM0, типово вимкнено = .31,
                                          * .33 -- модуль DDR/BCM за BcmMode, типово вимкнено = .32,
                                          * .34 -- модулі сну M1/M2 за SlpStats/SlpQuiet, типово вимкнено = .33; .35 -- Sst_Pend до пари IN/OUT) */
#define PEP_POOL_TAG      'pepP'
#define PEP_MAX_DEV       16         /* UCP0 + 8 CPU + запас */
#define PEP_MAX_SETS      4
#define PEP_ID_CCH        60
#define PEP_STR_CCH       (PEP_ID_CCH + 2)
#define PEP_SEEN          6
#define PEP_WATCH         4
#define PEP_EXTRA_MAX     8
#define PEP_EXTRA_RAW_CCH 512
#define PEP_TICK_MS       1000       /* тепловий таймер */
#define PEP_FLUSH_TICKS   2          /* реєстр раз на 2 с */
#define PEP_ZWFLUSH_TICKS 30         /* ZwFlushKey раз на 30 с */
#define PEP_NOT_TRIED     ((NTSTATUS)0xFFFFFFFFL)
#define PEP_NCNT          0x40

#define PEP_DEF_SETS      1UL
#define PEP_DEF_STATES    2UL
#define PEP_DPM_LOW_POWER_EPOCH_LEGACY 0x18

/* ------------------------------------------------------------------ PepMode */

#define PM_V2       0x01UL
#define PM_R1       0x02UL
#define PM_R2       0x04UL
#define PM_E1       0x08UL
#define PM_E2       0x10UL
#define PM_KNOWN    0x1FUL
#define PM_E2_NEED  (PM_R1 | PM_R2 | PM_E1)

/* Причини FailSafe (Pep_FailSafe — маска) */
#define FS_TSENS    0x0001UL     /* TSENS: valid=0 після повторів / значення поза -40..150 °C / не відображено */
#define FS_LUT      0x0002UL     /* LUT не пройшла перевірку (enable, рядки, L) або безпечний індекс поза LUT */
#define FS_POFX     0x0004UL     /* невдалий виклик PoFx (PoFxRegisterPluginEx) */
#define FS_NOTIFY   0x0008UL     /* невідоме критичне PPM-сповіщення (ID >= 0x40), PERF_SET з чужим handle/NULL */
#define FS_D0EXIT   0x0010UL     /* наш вузол виходить з D0 (вимкнення, D3) */
#define FS_UNLOAD   0x0020UL     /* EvtDriverUnload (не має статися — драйвер прибито) */
#define FS_UNREG    0x0040UL     /* UNREGISTER_DEVICE для CPU */
#define FS_SYSSTATE 0x0080UL     /* PEP_NOTIFY_PPM_ENTER_SYSTEM_STATE (сон/гібернація/вимкнення) */
#define FS_MAP      0x0100UL     /* MmMapIoSpaceEx (RW для E2) не вдався */
#define FS_IDLE     0x0200UL     /* ядро шле нам IDLE_EXECUTE/IDLE_PRE_EXECUTE — idle не наш */
#define FS_TSCAP    0x0400UL     /* 3.0.0.26: readback +0x320 не збігся 3 тіки поспіль при активному TSENS-капі */
#define FS_EPSS     0x0800UL     /* 3.0.0.27: аварійна зупинка модуля «EPSS напряму» (гаряче / readback / TSENS) */
#define FS_SPIN     0x8000UL     /* (лише лог) не дочекались завершення записів в інших ядрах */

/* ------------------------------------------------------------------ залізо: EPSS і TSENS (живий DT) */

#define EPSS_DOMAINS   3
#define EPSS_MAP_SIZE  0x1000
#define EPSS_ENABLE    0x000
#define EPSS_STATE     0x020     /* біти 7:0 = L після LMh */
#define EPSS_DCVS      0x0B0     /* біт0 = per-core perf_state (НЕ пишемо) */
#define EPSS_LUT       0x100     /* +4*i: src 31:30, cores 18:16, L 7:0 */
#define EPSS_VLUT      0x200     /* +4*i: V 11:0 мВ */
#define EPSS_PERF      0x320     /* індекс LUT (+4*i для per-core) */
#define EPSS_ROWS_MAX  40
#define EPSS_XO_KHZ    19200UL
#define EPSS_SRC0_KHZ  300000UL  /* src=0: GPLL0/2 */
#define EPSS_SRC0_L    15UL      /* «ефективне» L для рядка src=0 (300 МГц / 19,2) */
#define EPSS_L_MIN     15UL
#define EPSS_L_MAX     170UL
#define PEP_NO_CAP     0xFFL

static const ULONG64 gEpssPhys[EPSS_DOMAINS]  = { 0x18591000ULL, 0x18592000ULL, 0x18593000ULL };
static const ULONG   gDomFirst[EPSS_DOMAINS]  = { 0, 4, 7 };     /* silver cpu0-3, gold cpu4-6, prime cpu7 */
static const ULONG   gDomCpus[EPSS_DOMAINS]   = { 4, 3, 1 };
static const ULONG   gDomRowsExp[EPSS_DOMAINS] = { 17, 18, 21 }; /* як у Linux (qcom-cpufreq-hw, sysfs) */
static const UCHAR   gMaxIdxDef[EPSS_DOMAINS] = { 16, 11, 10 };  /* 1804,8 / 1862,4 / 1977,6 МГц */

/* 3.0.0.7: очікувана LUT (ефективне L; рядок 0 silver — src=0, 300 МГц) з Linux qcom-cpufreq-hw/sysfs на цьому планшеті.
 * Можливості P-станів оголошуються ядру на СТАРТІ з цієї таблиці (реальна LUT читається лише через PepDelayS);
 * E2 стартує лише якщо прочитана LUT ТОЧНО збігається (Pep_Dn_LutMatch), інакше fail-safe FS_LUT без записів. */
#define PEP_EXPL0_LIST 15, 21, 27, 32, 36, 41, 46, 51, 56, 61, 65, 70, 74, 79, 84, 89, 94
#define PEP_EXPL1_LIST 37, 43, 49, 55, 61, 67, 72, 77, 82, 87, 92, 97, 102, 107, 112, 117, 122, 126
#define PEP_EXPL2_LIST 44, 50, 56, 62, 68, 73, 79, 85, 91, 97, 103, 108, 113, 118, 123, 128, 133, 138, 143, 148, 166
static const UCHAR gExpL0[17] = { PEP_EXPL0_LIST };
static const UCHAR gExpL1[18] = { PEP_EXPL1_LIST };
static const UCHAR gExpL2[21] = { PEP_EXPL2_LIST };
static const UCHAR *const gExpL[EPSS_DOMAINS] = { gExpL0, gExpL1, gExpL2 };

/* 3.0.0.16 (§10.16.4): fxppm перевіряє, що Performance станів 0x29 СТРОГО спадає (E0x18), тобто Mhz[0..AdvTop] має строго
 * зростати. Статично — для всієї очікуваної таблиці (будь-яка стеля AdvTop <= Rows-1 тоді теж строго зростає) тією ж
 * формулою, що PepExpInit: Mhz = L * 19200 / 1000 (цілочисельно), рядок 0 silver (src=0) = 300 МГц. Рантайм-guard —
 * PepMhzMonoOk (DriverEntry, по фактичних Mhz[] і gAdvTop; невдача => P-стани не оголошуємо). */
#define PEP_MHZ_L(l)   ((((ULONG)(l)) * EPSS_XO_KHZ) / 1000UL)
#define PEP_UP(a, b)   (PEP_MHZ_L(a) < PEP_MHZ_L(b))
#define PEP_APPLY(m, args) m args
#define PEP_MONO17(a0, a1, a2, a3, a4, a5, a6, a7, a8, a9, a10, a11, a12, a13, a14, a15, a16) \
    (PEP_UP(a0, a1) && PEP_UP(a1, a2) && PEP_UP(a2, a3) && PEP_UP(a3, a4) && PEP_UP(a4, a5) && PEP_UP(a5, a6) && \
     PEP_UP(a6, a7) && PEP_UP(a7, a8) && PEP_UP(a8, a9) && PEP_UP(a9, a10) && PEP_UP(a10, a11) && PEP_UP(a11, a12) && \
     PEP_UP(a12, a13) && PEP_UP(a13, a14) && PEP_UP(a14, a15) && PEP_UP(a15, a16))
#define PEP_MONO18(a0, a1, a2, a3, a4, a5, a6, a7, a8, a9, a10, a11, a12, a13, a14, a15, a16, a17) \
    (PEP_MONO17(a0, a1, a2, a3, a4, a5, a6, a7, a8, a9, a10, a11, a12, a13, a14, a15, a16) && PEP_UP(a16, a17))
#define PEP_MONO21(a0, a1, a2, a3, a4, a5, a6, a7, a8, a9, a10, a11, a12, a13, a14, a15, a16, a17, a18, a19, a20) \
    (PEP_MONO18(a0, a1, a2, a3, a4, a5, a6, a7, a8, a9, a10, a11, a12, a13, a14, a15, a16, a17) && \
     PEP_UP(a17, a18) && PEP_UP(a18, a19) && PEP_UP(a19, a20))
#define PEP_ARG1_17(a0, a1, a2, a3, a4, a5, a6, a7, a8, a9, a10, a11, a12, a13, a14, a15, a16) (a1)
C_ASSERT(sizeof(gExpL0) == 17 && sizeof(gExpL1) == 18 && sizeof(gExpL2) == 21);
C_ASSERT(PEP_APPLY(PEP_MONO17, (PEP_EXPL0_LIST)));
C_ASSERT(PEP_APPLY(PEP_MONO18, (PEP_EXPL1_LIST)));
C_ASSERT(PEP_APPLY(PEP_MONO21, (PEP_EXPL2_LIST)));
C_ASSERT(EPSS_SRC0_KHZ / 1000UL < PEP_MHZ_L(PEP_APPLY(PEP_ARG1_17, (PEP_EXPL0_LIST))));   /* 300 < Mhz рядка 1 silver */
C_ASSERT(EPSS_SRC0_KHZ / 1000UL != 0);
/* Розкладка структур, яку читає fxppm (дизасемблі: 0x09 — Count@+0, лічильники по 8 байт з +4; 0x0A — буфер 0x18 байт,
 * CounterIndex@+0, InstantaneousValue@+8; біти: Affinitized 0, Type 1-2, Counter 3-6, DiscountIdle 7, Reserved 8-31). */
C_ASSERT(sizeof(PEP_PROCESSOR_FEEDBACK_COUNTER) == 8);
C_ASSERT(FIELD_OFFSET(PEP_PROCESSOR_FEEDBACK_COUNTER, NominalRate) == 4);
C_ASSERT(FIELD_OFFSET(PEP_PPM_QUERY_FEEDBACK_COUNTERS, Counters) == 4);
C_ASSERT(FIELD_OFFSET(PEP_PPM_FEEDBACK_READ, CounterIndex) == 0);
C_ASSERT(FIELD_OFFSET(PEP_PPM_FEEDBACK_READ, InstantaneousValue) == 8);
C_ASSERT(sizeof(PEP_PPM_FEEDBACK_READ) == 0x18);
C_ASSERT(PROCESSOR_FEEDBACK_TYPE_INSTANTANEOUS == 0 && PROCESSOR_FEEDBACK_COUNTER_FREQUENCY == 0);

#define TSENS_COUNT     2
#define TSENS_SENSORS   16
#define TSENS_STATUS    0x0A0    /* +4*n: 11:0 = °C*10 зі знаком, біт21 = valid */
#define TSENS_VALID     (1UL << 21)
#define TSENS_TRIES     20
#define TSENS_T_MIN     (-400L)
#define TSENS_T_MAX     1500L
#define TSENS_BAD_RUN   3        /* E2: fail-safe лише після 3 поспіль невалідних відліків */
#define PEP_RESTORE_RETRY 30     /* після fail-safe таймер ще 30 разів (1/с) переписує безпечні індекси */
#define PEP_STALE_100NS (5LL * 10 * 1000 * 1000)   /* 5 с */

static const ULONG64 gTsPhys[TSENS_COUNT] = { 0x0C263000ULL, 0x0C265000ULL };
static const UCHAR   gTsSel[] = { 1, 5, 7, 10, 15 };   /* tsens0: cpu0, cluster0, cpu4-top, cpu7-top, gpu-top */

typedef struct _PEP_DOM {
    PUCHAR        Ro;                       /* відображення для читання (READONLY, якщо вдалося) */
    PUCHAR        Rw;                       /* відображення для запису — лише при E2 */
    ULONG         En, Dcvs, State, Perf;    /* R1: останні прочитані */
    BOOLEAN       Enabled, PerCore, LutOk;
    ULONG         Safe[4];                  /* безпечний індекс (до нашого запису), [0] = +0x320 */
    ULONG         Lut[EPSS_ROWS_MAX], Vlut[EPSS_ROWS_MAX];
    ULONG         Rows, LutErr;
    ULONG         Mhz[EPSS_ROWS_MAX];
    UCHAR         L[EPSS_ROWS_MAX];         /* ефективне L рядка */
    UCHAR         Src[EPSS_ROWS_MAX];
    /* прочитана LUT (R2); L/Src/Mhz/Rows вище — ОЧІКУВАНА таблиця (незмінна після DriverEntry, її читають PPM-колбеки) */
    UCHAR         RL[EPSS_ROWS_MAX], RSrc[EPSS_ROWS_MAX];
    ULONG         RowsRead;
    BOOLEAN       LutMatch;
    ULONG         MaxIdx;                   /* стеля з PepMaxIdx, <= Rows-1 */
    ULONG         SoftIdx;                  /* м'яка стеля = min(Safe[0], MaxIdx-2), не нижче 0 */
    volatile LONG Cap;                      /* теплова стеля (PEP_NO_CAP = нема) */
    volatile LONG LastIdx;                  /* останній записаний індекс, -1 = не писали */
    volatile LONG LmhReq, LmhL;             /* остання пара (+0x320, +0x20 L) */
} PEP_DOM;

static PEP_DOM gDom[EPSS_DOMAINS];
static PUCHAR  gTs[TSENS_COUNT];
static ULONG   gTsRaw[TSENS_COUNT][TSENS_SENSORS];
static ULONG   gMapMask = 0, gMapRoFallback = 0;      /* біти 0..2 = домени, 4..5 = TSENS, 8..10 = RW доменів */

/* ------------------------------------------------------------------ білий список (v2) */

typedef struct _PEP_ALLOW {
    PCWSTR  Text;
    USHORT  Cch;
    BOOLEAN Substring;
} PEP_ALLOW;

#define PEP_ALLOW_ENTRY(s, sub) { s, (USHORT)(sizeof(s) / sizeof(WCHAR) - 1), sub }

static const PEP_ALLOW gAllow[] = {
    PEP_ALLOW_ENTRY(L"\\_SB.UCP0", FALSE),
    PEP_ALLOW_ENTRY(L"QCOM257D",   TRUE),
};

static const PEP_ALLOW gWatch[] = {
    PEP_ALLOW_ENTRY(L"UCP",  TRUE),
    PEP_ALLOW_ENTRY(L"257D", TRUE),
};

static const WCHAR gCpuPrefix[] = L"\\_SB.SYSM.CLUS.CPU";   /* + одна цифра 0..7 (DSDT v22) */
#define PEP_CPU_PREFIX_CCH (ARRAYSIZE(gCpuPrefix) - 1)
#define PEP_CPUS 8

static WCHAR     gExtraRaw[PEP_EXTRA_RAW_CCH];
static PEP_ALLOW gExtra[PEP_EXTRA_MAX];
static ULONG     gExtraCount = 0;

/* ------------------------------------------------------------------ стан */

typedef struct _PEP_DEV {
    volatile LONG InUse;
    POHANDLE      KernelHandle;
    BOOLEAN       IsCpu;
    UCHAR         Kind;                     /* 3.0.0.19: 0 — як було (UCP0/CPU), PEP_KIND_UART_SE6 — \_SB.UAR7 */
    ULONG         Cpu;
    ULONG         ComponentCount;
    ULONG         PerfSetCount;
    ULONG         PerfStateCount[PEP_MAX_SETS];
    ULONG         PerfCur[PEP_MAX_SETS];
} PEP_DEV;

static PEP_DEV                gDev[PEP_MAX_DEV];
static PEP_KERNEL_INFORMATION gKernelInfo;
static KSPIN_LOCK             gLock;

static ULONG    gMode      = 1;                 /* сирий режим: PepModeE2 > PepModeNext > PepMode (перше наявне) */
static ULONG    gModeSrc   = 0;                 /* 0 = PepMode, 1 = PepModeNext, 2 = PepModeE2 (3.0.0.12) */
static ULONG    gModeNextRaw = 0xFFFFFFFFUL;    /* PepModeNext як прочитано; 0xFFFFFFFF = немає */
static ULONG    gModeE2Raw   = 0xFFFFFFFFUL;    /* 3.0.0.12: PepModeE2 як прочитано; 0xFFFFFFFF = немає */
static ULONG    gModePepRaw  = 0xFFFFFFFFUL;    /* PepMode як прочитано (лише лог, коли є PepModeNext) */
static ULONG    gModeEff   = 1;                 /* фактичний режим (Pep_Mode) */
static ULONG    gE2Ignored = 0;                 /* E2 без R1+R2+E1 */
static ULONG    gDiscrete  = 0;                 /* PepDiscrete: з 3.0.0.14 лише лог (дискретні стани оголошуються завжди) */
static ULONG    gTempSoft  = 850, gTempHard = 950;
static ULONG    gMaxIdxRaw = 0;                 /* 0xPPGGSS або 0xFFFFFFFF = типові */
static UCHAR    gMaxIdxPar[EPSS_DOMAINS];        /* PepMaxIdx (типові — gMaxIdxDef) */
static NTSTATUS gRegStatus = PEP_NOT_TRIED;
static NTSTATUS gPpmStatus = PEP_NOT_TRIED;
static NTSTATUS gPinStatus = PEP_NOT_TRIED;
static BOOLEAN  gPpmWanted = FALSE;             /* приймаємо CPU (реєстрація з PPM у процесі/вдалася) */
static volatile LONG gE2On = 0;                 /* P-стани оголошено й дозволено */

static volatile LONG gFailSafe = 0;             /* маска причин; != 0 => більше не пишемо */
static volatile LONG gFailMs = 0;
static volatile LONG gFailSrc = 0;                /* джерело ПЕРШОГО FailSafe: 0x100|ID PPM, 0x200|ID DPM, 0 — не колбек */
static volatile LONG gInFlight = 0;             /* скільки виконавців зараз усередині запису */
static volatile LONG gWroteMask = 0;            /* у які домени ми писали */
static volatile LONG gFlushNow = 0;
static WDFWAITLOCK gFlushLock = NULL;           /* 3.0.0.19: серіалізація PepFlush (таймер / D0Exit / shutdown) */

static volatile LONG gCpuWant[PEP_CPUS];        /* бажаний індекс LUT від кожного CPU */
static volatile LONG gCpuMask = 0, gCpuRej = 0, gCpuRegComp = 0, gCpuDup = 0;

static volatile LONG   gTlast = 0, gTmaxDC = (LONG)0x80000000, gThrState = 0;
static volatile LONG   gThrSoftCnt = 0, gThrHardCnt = 0, gTsBad = 0, gTsBadSensor = 0, gThermStale = 0;
static volatile LONG   gTsBadRun = 0;                   /* невалідних відліків TSENS поспіль */
static volatile LONG   gRestoreRetry = 0, gRestorePost = 0;
static volatile LONG64 gThermOkTime = 0;
static volatile LONG   gLmhDiffCnt = 0, gLmhMaxDiff = 0;

static volatile LONG gPpmCnt[PEP_NCNT];
static volatile LONG gPpmHigh = 0, gPpmLastId = 0, gPpmMaxIrql = 0, gPpmNoDev = 0;
static volatile LONG gPerfSetCnt = 0, gPerfSetIrql = 0, gPerfWrites = 0, gPerfLastDes = 0, gPerfLastMin = 0;
static volatile LONG gPerfLastMax = 0, gPerfLastIdx = 0, gPerfStateLast = 0, gCapsPerf = 0;

static volatile LONG gDirty = 1;
static volatile LONG gCnt[PEP_NCNT];
static volatile LONG gCntHigh = 0, gLastHighId = 0, gMaxIrql = 0, gNullData = 0;
static volatile LONG gPrepAcc = 0, gPrepRej = 0, gDevAcc = 0, gDevRej = 0, gNoSlot = 0, gBadHandle = 0;
static volatile LONG gRegComp = 0, gRegFlags = 0, gRegFStates = 0;
static volatile LONG gDState = 0, gDStateCpl = 0;
static volatile LONG gIdleLast = 0;
static volatile LONG gPerfReg = 0, gPerfRegDrv = 0, gPerfSets = 0, gPerfStates0 = 0, gPerfUnitType0 = 0;
static volatile LONG gPerfReq = 0, gPerfReqLast = 0, gPerfQry = 0;
static volatile LONG gPwrCtl = 0, gPwrCtlGuid = 0;

static WCHAR gLastAcc[PEP_STR_CCH + 1];
static WCHAR gLastRej[PEP_STR_CCH + 1];
static WCHAR gSeenPrep[PEP_SEEN][PEP_STR_CCH + 1];
static WCHAR gSeenReg[PEP_SEEN][PEP_STR_CCH + 1];
static WCHAR gWatchId[PEP_WATCH][PEP_STR_CCH + 1];
static ULONG gSeenPrepN = 0, gSeenRegN = 0, gWatchN = 0;
static ULONG gTick = 0;

/* 3.0.0.26: стеля модуля «TSENS-кап» (pipapep_tscap.h); PEP_NO_CAP — немає (завжди так при TsCapMode 0/1). */
static volatile LONG gTsCapIdx[EPSS_DOMAINS] = { PEP_NO_CAP, PEP_NO_CAP, PEP_NO_CAP };

/* ------------------------------------------------------------------ 3.0.0.18 (§10.18): обмежувач, журнал, підсумок */
C_ASSERT(PEPTHR_DOMS == EPSS_DOMAINS);
C_ASSERT(PEPTHR_NOCAP == (ULONG)PEP_NO_CAP);
C_ASSERT(EPSS_ROWS_MAX < PEPTHR_NOCAP);
static ULONG    gThrMode = 1, gThrModeRaw = 0xFFFFFFFFUL;  /* PepThrMode: 1 — ступінчастий (типовий), 0 — як до 3.0.0.18 */
static ULONG    gTempHyst = 40;                            /* PepTempHyst, °C*10, 20..100 */
static ULONG    gTempMid = 880, gTempHigh = 920;           /* PepTempMid / PepTempHigh: межі смуг 2 і 3, Soft..Hard */
static ULONG    gThrHoldS = 5, gThrUpS = 3;                /* PepThrHoldS 1..60, PepThrUpS 1..30 */
static ULONG    gTsSet = 1;                                /* PepTsSet: 1 — рішення за TSENS0 1..15, 0 — лише 1,5,7,10,15 */
static UCHAR    gThrFloorPar[EPSS_DOMAINS] = { 10, 7, 6 }; /* PepThrFloor (REG_BINARY 3 байти): 1248/1478/1516 МГц */
static ULONG    gThrFloorRaw = 0xFFFFFFFFUL;
static PEPTHR_ST gThr;                                     /* лише PepThermal (таймер, один потік) */
static ULONG    gThrStepTick = 0xFFFFFFFFUL;               /* тік останнього кроку (не більше одного кроку за тік) */
static ULONG    gThrAccTick = 0xFFFFFFFFUL;                /* тік останнього обліку TBand */
static BOOLEAN  gThrAbove = FALSE;                         /* T > Soft на попередньому кроці (ThrSoftCnt = входи) */
static ULONG    gThrCapS = 0, gThrHardS = 0;               /* секунд під будь-якою стелею / під Hard */
static ULONG    gThrTBand[PEPTHR_BANDS];                   /* секунд у смугах T (PepThrBand) */
static ULONG    gCapMin[EPSS_DOMAINS], gCapDn[EPSS_DOMAINS], gCapUp[EPSS_DOMAINS];
static ULONG    gResS[EPSS_DOMAINS][EPSS_ROWS_MAX];        /* секунд на реальному індексі (L з +0x20 => рядок LUT) */
static ULONG    gResMis[EPSS_DOMAINS];                     /* секунд, коли +0x20 біти 15:8 != індекс за L */
static volatile LONG gTsDom[EPSS_DOMAINS] = { (LONG)0x80000000, (LONG)0x80000000, (LONG)0x80000000 };
static volatile LONG gTsXBad = 0;                          /* невалідні відліки ДОДАТКОВИХ датчиків (пропущено) */
static volatile LONG gTlastOld = 0;                        /* максимум старих 5 датчиків (для порівняння з Tlast) */

/* TSENS0 датчик => домен для Pep_TsDom (0xFF — ні): 1-4 cpu0-3, 5 cluster0 => silver; 6 cluster1, 7-9 cpu4-6-top,
 * 11-13 cpu4-6-bottom => gold; 10 cpu7-top, 14 cpu7-bottom => prime; 15 gpu-top — лише рішення. */
static const UCHAR gTsDomOf[TSENS_SENSORS] = { 0xFF, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 1, 1, 1, 2, 0xFF };
#define PEP_TS_EXT_FIRST 1UL
#define PEP_TS_EXT_LAST  15UL

typedef struct _PEP_RING_REC {           /* 12 байт, little-endian */
    ULONG  UpS;                          /* с від старту ОС (KeQueryInterruptTime) */
    SHORT  T;                            /* °C*10 (рішення) */
    UCHAR  Cap[EPSS_DOMAINS];            /* стелі ПІСЛЯ події (0xFF — без стелі) */
    UCHAR  Reason;                       /* PEPTHR_R_* */
    USHORT Rsv;                          /* біти 7:0 — Pep_ThrState після події */
} PEP_RING_REC;
C_ASSERT(sizeof(PEP_RING_REC) == 12);
#define PEP_RING_N 64
static PEP_RING_REC gRing[PEP_RING_N];
static ULONG    gRingPos = 0;                              /* усього подій; наступний запис — [gRingPos % 64] */

#define PEP_SUM_VER 1UL
typedef struct _PEP_SUM {                /* REG_BINARY Pep_Sum / Pep_SumPrev1..3: 45 DWORD, little-endian */
    ULONG Ver, Size, Build, BootSeq, UpS, Clean;           /* 0..5 */
    LONG  TmaxDC, Tlast;                                   /* 6..7  °C*10 (0x80000000 — не було) */
    ULONG ThrSoftCnt, ThrHardCnt, ThrRev, ThrCapS, ThrHardS;   /* 8..12 */
    ULONG CapMin[EPSS_DOMAINS];                            /* 13..15 */
    ULONG LmhDiffCnt, LmhMaxDiff, FbThr, FailSafe, FailSrc, SysStateCnt;   /* 16..21 */
    ULONG TBand[PEPTHR_BANDS];                             /* 22..29 */
    ULONG ResTop[EPSS_DOMAINS];                            /* 30..32 секунд на MaxIdx (за L) */
    ULONG ThrMode, E2Was, TsXBad, TsBad;                   /* 33..36 */
    ULONG CapDn[EPSS_DOMAINS], CapUp[EPSS_DOMAINS];        /* 37..42 */
    ULONG FailMs, Rsv;                                     /* 43..44 */
} PEP_SUM;
C_ASSERT(sizeof(PEP_SUM) == 45 * sizeof(ULONG));
C_ASSERT(FIELD_OFFSET(PEP_SUM, TBand) == 22 * sizeof(ULONG) && FIELD_OFFSET(PEP_SUM, CapDn) == 37 * sizeof(ULONG));
static PEP_SUM  gRotSum[3];                                /* лише PepRotate (DeviceAdd): Pep_Sum, Prev1, Prev2 */
static UCHAR    gRotRing[sizeof(gRing)];
static BOOLEAN  gRotated = FALSE;                          /* ротація — раз на завантаження драйвера */
static ULONG    gRotSt = 0;                                /* 0 не було, 1 ротовано, 2 той самий BootSeq, 3 немає Pep_Sum,
                                                            * 4 ключ не відкрився, 5 підсумок старої збірки (плоскі) */
static ULONG    gBootSeq = 0;
static volatile LONG gTmaxEver = (LONG)0x80000000;
static volatile LONG gClean = 0;                           /* 1 — останньою подією живлення був D0Exit */
static volatile LONG gD0EntryN = 0, gD0ExitN = 0;

/* ------------------------------------------------------------------ запобіжник від BSOD-циклу (3.0.0.5)
 * Services\pipapep\Parameters: Stage_Attempt / Stage_Done (маски етапів = біти PepMode 0x2/0x4/0x8/0x10).
 * Перед першим небезпечним кроком етапу — біт у Stage_Attempt + ZwFlushKey (якщо етап ще не Done); після успіху —
 * біт у Stage_Done + ZwFlushKey. На старті етап з Attempt=1, Done=0 (і E2, якщо такий R1/R2/E1) ПРОПУСКАЄТЬСЯ.
 * Драйвер сам Attempt не скидає. E2 додатково — по індексах: E2_TryIdx / E2_OkIdx (REG_BINARY 3 байти).
 * Усі записи реєстру — лише з PASSIVE (DriverEntry / таймер), ніколи з PPM-колбека. */
#define PEP_STAGE_MASK   (PM_R1 | PM_R2 | PM_E1 | PM_E2)
#define PEP_CONFIRM_100NS (60LL * 10 * 1000 * 1000)   /* 60 с без FailSafe => Done */
#define PEP_CONFIRM_S     60UL                         /* E2_OkIdx: 60 с (тіків) на TryIdx */

static ULONG    gStageAttempt = 0, gStageDone = 0, gStagePend = 0;
static ULONG    gSkipMask = 0, gSkipReason = 0;       /* SkipReason: біти 0-7 Attempt без Done, 8-15 залежність, 16-23 не вдалось записати Attempt */
static volatile LONG gStageWrErr = 0;
static volatile LONG gStageWrLast = 0;
static UCHAR    gTryIdx[EPSS_DOMAINS], gOkIdx[EPSS_DOMAINS];
static BOOLEAN  gTryPresent = FALSE, gOkPresent = FALSE;
static ULONG    gE2Fallback = 0, gE2FbReason = 0;     /* FbReason: біти 0-2 спроба без підтвердження, 8-10 не записався TryIdx */
static ULONG    gTryPend = 0, gOkConfirmed = 0;
static ULONG    gTryRunS[EPSS_DOMAINS], gTryRealS[EPSS_DOMAINS], gTryLmhS[EPSS_DOMAINS];
static LONG64   gE1Time = 0, gE2Time = 0;
static LONG64   gDrvStart = 0;                        /* KeQueryInterruptTime у DriverEntry */
static ULONG    gDelayS = 60;                         /* PepDelayS: R1/R2/E2 не раніше ніж через стільки с (мін. 60) */
static BOOLEAN  gHwDone = FALSE;                      /* відкладена ініціалізація R1/R2/E2 виконана */
static volatile LONG gE2Adv = 0;                      /* PEP_ADV_*: чи оголошено P-стани ядру (E2 заплановано в цьому буті) */
/* 3.0.0.11 (К-2): стани gE2Adv. Лише ON = «оголошено»; решта для PPM-колбеків = «не оголошено». */
#define PEP_ADV_NO        0L   /* не оголошуємо */
#define PEP_ADV_ON        1L   /* оголошено */
#define PEP_ADV_WAIT      2L   /* 3.0.0.11/12 (з 3.0.0.13 не ставиться): чекали durable Arm=2 з таймера; CAPS => FALSE */
#define PEP_ADV_LATE      3L   /* QUERY_CAPABILITIES прийшов, поки WAIT (засувка в колбеку; з 3.0.0.13 недосяжно) */
#define PEP_ADV_OFF       4L   /* 3.0.0.13: бут з Arm=1, запис Arm=2 у DriverEntry не вдався => P-стани не оголошуємо */
static ULONG    gLmhBlock = 0;                        /* домени, чий TryIdx >= 60 с обмежений LMh без підтвердження */
static LONG64   gHwTime = 0;                          /* коли виконано PepDeferredInit */
static ULONG    gDeferStop = 0;                       /* С-2: FS_D0EXIT|FS_SYSSTATE|FS_UNLOAD на момент PepDeferredInit */

/* 3.0.0.8 (С-1): «озброєння» оголошення P-станів. E2_Arm/E2_ArmOk (REG_DWORD у Parameters):
 *   Arm=1 ставить ЛИШЕ таймер буту, який НЕ оголошував (E2 запитано, R1+R2+E1 Done, >= 60 с після PepDeferredInit
 *   без FailSafe); ArmOk=0 перед цим. 3.0.0.11 (К-2): бут з Arm=1 у DriverEntry НІЧОГО не пише (gE2Adv=WAIT);
 *   таймер після першого успішного ZwFlushKey пише Arm=2 + flush і лише після успіху відкриває P-стани (ON).
 *   QUERY_CAPABILITIES раніше за це => засувка LATE, P-стани в цьому буті не оголошено, Arm повертається в 1.
 *   PepDeferredInit ще раз пише Arm=2 + flush; через >= 60 с після цього без FailSafe => ArmOk=1.
 *   3.0.0.12: ArmOk=1 — лише після QUERY_CAPABILITIES CPU з perf=TRUE після ON, gE2On і E2 Done (не раніше за E2Init
 *   навіть при PepDelayS > 60); інакше ArmOk не пишемо, E2_ArmWhy 8/9/10.
 *   Старт з Arm=2 і ArmOk!=1 => НЕ оголошувати. Arm=2+ArmOk=1 => оголошувати без записів.
 *   3.0.0.13 (рішення: вікно К-1 — лише для ОГОЛОШЕННЯ): бут з Arm=1 у DriverEntry пише Arm=2 з AllowPend (відкладено
 *   при IO_FAILED) і ДО PoFxRegisterPluginEx ставить ON (QUERY_CAPABILITIES приходить через ~69 мс, синхронно).
 *   Частота (E2Init: TryIdx, Attempt E2, RW-map, gE2On) — лише після durable Arm=2 (gArmDurable: успішний ZwFlushKey
 *   після запису, PepArmGate). Не durable до PepDeferredInit => E2 цього буту вимкнено (ArmSkip=13).
 *   ArmOk=1 і Done E2 — лише якщо після gE2On ядро надіслало PERF_SET (gPerfSetCnt > знімка), інакше ArmWhy=11. */
static ULONG    gArm = 0, gArmOk = 0;
static ULONG    gArmSkip = 0;                         /* 1 не озброєно, 2 Arm=2 без ArmOk, 3 запис Arm=2 не вдався, 4 невідоме Arm,
                                                       * 5 QUERY_CAPABILITIES до durable Arm=2, 6 ворота не відкрились до PepDelayS,
                                                       * 7 FailSafe / без PPM до воріт (3.0.0.11);
                                                       * 3.0.0.12 — ArmOk=1 НЕ записано: 8 після ON жоден QUERY_CAPABILITIES
                                                       * CPU не повернув perf=TRUE, 9 FailSafe після ON до ArmOk,
                                                       * 10 E2 у цьому буті не стартував (E2Init не дійшов до gE2On);
                                                       * 3.0.0.13 — 11 після gE2On жодного PERF_SET від ядра (ArmOk/Done E2
                                                       * не пишемо), 13 Arm=2 не став durable до PepDeferredInit (E2 вимкнено);
                                                       * 3 — також запис Arm=2 у DriverEntry (не IO_FAILED); 5/6 недосяжні.
                                                       * 12 — лише в E2_ArmWhy (gArmWhy12), не тут: див. PepArmWhy12;
                                                       * 3.0.0.16 — 14 Mhz[0..AdvTop] не строго зростає (Pep_MhzBad), E2 вимкнено */
static ULONG    gArmAct = 0;                          /* біти: 1 таймер Arm=1, 2 Arm=2 у DriverEntry + ON (3.0.0.13; у 3.0.0.11/12 —
                                                       * ворота), 4 PepDeferredInit Arm=2, 8 ArmOk=1, 0x40 Arm=2 durable (3.0.0.13),
                                                       * 0x10/0x20 повернення Arm у 1 (лише 3.0.0.11/12) */
static BOOLEAN  gArmCand = FALSE;                     /* бут з Arm=1 (3.0.0.13: Arm=2 з DriverEntry, частота — після gArmDurable) */
static BOOLEAN  gArmWhyWr = FALSE;                    /* E2_ArmWhy уже записано в цьому буті */
static ULONG    gArmProbeN = 0;                       /* спроби ZwFlushKey воріт */
static NTSTATUS gArmProbeSt = (NTSTATUS)0xFFFFFFFFUL; /* останній статус flush воріт (0xFFFFFFFF — не було) */
static ULONG    gArmGateMs = 0xFFFFFFFFUL;            /* коли ON (3.0.0.13: DriverEntry, до PoFx), мс від DriverEntry */
static volatile LONG64 gCapsT0 = 0;                   /* перший QUERY_CAPABILITIES для CPU (KeQueryInterruptTime), 0 — не було */
static volatile LONG64 gCapsPerfT0 = 0;               /* 3.0.0.12: перший QUERY_CAPABILITIES CPU з perf=TRUE (лише після ON), 0 — не було */
static ULONG    gArmOkNo = 0;                         /* 3.0.0.12: ArmOk=1 у цьому буті відмовлено (код 8/9/10/11), засувка */
static LONG64   gArmT2 = 0;                           /* коли Arm=2 став durable (3.0.0.13) / повтор у PepDeferredInit */
static BOOLEAN  gArmDurable = FALSE;                  /* 3.0.0.13: Arm=2 цього буту гарантовано на диску (бар'єр частоти) */
static ULONG    gArmDurMs = 0xFFFFFFFFUL;             /* 3.0.0.13: коли gArmDurable, мс від DriverEntry */
static NTSTATUS gArmEntrySt = PEP_NOT_TRIED;          /* 3.0.0.13: PepParamPutEx(E2_Arm=2, AllowPend) у DriverEntry */
static BOOLEAN  gArmEntryPend = FALSE;                /* 3.0.0.13: той запис відкладено (flush = REGISTRY_IO_FAILED) */
static volatile LONG gPerfSetOn0 = -1;                /* 3.0.0.13: gPerfSetCnt одразу після gE2On=1; -1 — E2 не стартував */
static BOOLEAN  gArmWhy12 = FALSE;                    /* 3.0.0.13 (З2): E2_ArmWhy=12 — perf=TRUE було, Done E2 ще ні */
static BOOLEAN  gArmWhy14 = FALSE;                    /* 3.0.0.17 (З3): шкала Mhz не строго зростає при запитаному E2 — E2_ArmWhy=14
                                                       * з пріоритетом над будь-яким gArmSkip (PepArmWhyVal) */
/* 3.0.0.13 (вимога власника): PERF_SET до бар'єра (gE2On == 0) => TRUE, у залізо нічого; останній запит кожного CPU —
 * у gCpuWant (Interlocked). Перший тік таймера після gE2On застосовує їх звичайним PepApplyDomain (кап MaxIdx/TryIdx/OkIdx,
 * теплова стеля; LMh не обходиться). До З1/ArmOk ці запити НЕ рахуються (знімок gPerfSetOn0 — після gE2On=1). */
static volatile LONG gPreBarReq = 0;                  /* запитів PERF_SET до бар'єра (дійшли до PepRequestIdx при gE2On == 0) */
static volatile LONG gPreBarLast = -1;                /* останній такий: (CPU << 16) | індекс LUT; -1 — не було */
static volatile LONG gPreBarApplied = 0;              /* 1 — запити до бар'єра застосовано першим тіком після gE2On */
static volatile LONG gPreBarAppIdx = -1;              /* індекси доменів після обрізання на тому тіку: (d2<<16)|(d1<<8)|d0 */
static BOOLEAN  gE2Req = FALSE;                       /* біт E2 запитано (після PM_KNOWN/PM_E2_NEED) */
static BOOLEAN  gInEntry = FALSE;                     /* виконується DriverEntry */
static BOOLEAN  gEarlyFlush = FALSE;                  /* у DriverEntry писали Parameters => щотіку ZwFlushKey до PepDelayS */
static ULONG    gEarlyFlushN = 0;

#define PEP_ST_NONE_E1    0xFFFFFFFFUL
/* 3.0.0.9: стійка діагностика E1 у Parameters (E1_Last*). Пише ЛИШЕ PASSIVE (таймер, D0Exit), одним відкриттям
 * ключа і одним ZwFlushKey; лише якщо E1 реально активний у цьому буті — інакше лишаються дані попереднього буту з E1. */
static BOOLEAN  gE1Diag = FALSE;                      /* E1 дійшов до реєстрації PoFx у цьому буті */
static ULONG    gE1BootPrev = 0;                      /* E1_LastBoot зі старту */
static volatile LONG gE1BootDone = 0;                 /* лічильник бутів уже збільшено в цьому буті */
static volatile LONG gE1DiagNow = 0;                  /* подія (ENTER_SYSTEM_STATE) => записати на наступному тіку */
static LONG64   gE1DiagLast = 0;                      /* час останнього запису */
static ULONG    gE1DiagFs = 0, gE1DiagSys = 0;        /* що вже записано (зміна => запис) */
static ULONG    gE1DiagN = 0;
static NTSTATUS gE1DiagSt = STATUS_SUCCESS;
static NTSTATUS gFbStatus = (NTSTATUS)PEP_ST_NONE_E1;  /* реєстрація DPM-only після невдалої з PPM */
static volatile LONG gSysStateCnt = 0, gSysStateIrql = 0;
static NTSTATUS gEarlyFlushSt = STATUS_SUCCESS;
static volatile LONG gStageWrPend = 0;                /* 3.0.0.10: записи в DriverEntry, де flush = REGISTRY_IO_FAILED (відкладено) */
static NTSTATUS gStageWrPendSt = STATUS_SUCCESS;      /* останній такий статус flush */
static ULONG    gEfOkMs = 0xFFFFFFFFUL;               /* перший УСПІШНИЙ ранній flush, мс від DriverEntry */
static ULONG    gEfFailN = 0;                         /* невдалі ранні flush */

/* 3.0.0.14 (§10.14): kill-switch, boot-start, perf-ланцюжок, діагностика часу. */
static ULONG    gEnableRaw = 0xFFFFFFFFUL;            /* Parameters\Enable як прочитано (0xFFFFFFFF — немає/не DWORD) */
static NTSTATUS gEnableSt = PEP_NOT_TRIED;            /* статус читання Enable (лише лог; при Enable=0 нічого не пишемо) */
static UCHAR    gAdvTop[EPSS_DOMAINS];                /* найвищий ОГОЛОШЕНИЙ індекс LUT (= MaxIdx у DriverEntry, далі не міняється) */
static UCHAR    gCoord[EPSS_DOMAINS];                 /* CoordinationType для 0x2A: dcvs_ctrl біт0 ? HW_ALL : SW_ALL */
static BOOLEAN  gCoordKnown = FALSE;                  /* dcvs_ctrl прочитано в DriverEntry (лише при оголошенні і R1 Done) */
static ULONG    gDcvsEntry[EPSS_DOMAINS];             /* +0xB0 з DriverEntry (лише лог); 0xFFFFFFFF — не читали */
static ULONG    gEnEntry[EPSS_DOMAINS];               /* +0x0 з DriverEntry (лише лог); 0xFFFFFFFF — не читали */
static ULONG    gDcvsWhy = 0xFFFFFFFFUL;              /* 0 прочитано; 1 не оголошуємо; 2 R1 не Done/у спробі; 3 map; 4 enable=0 */
/* Мітки KeQuerySystemTimePrecise (UTC, 100 нс, FILETIME); 0 — не було. Пишуться будь-де (Interlocked), у реєстр — таймер. */
static volatile LONG64 gTsDrvEntry = 0, gTsDevAdd = 0, gTsPofxPre = 0, gTsPofxPost = 0;
static volatile LONG64 gTsCaps = 0, gTsCapsPerf = 0, gTsPerfCaps = 0, gTsDisc = 0, gTsDomInfo = 0, gTsConstr = 0;
static volatile LONG64 gTsPerfSet = 0, gTsPerfSetState = 0, gTsPerfCheck = 0, gTsE2On = 0;
static volatile LONG gCapsCpu[PEP_CPUS];              /* остання відповідь 0x01: 0x80000000 | perf<<8 | DiscreteCount */
static volatile LONG gCapsCpuN[PEP_CPUS];             /* скільки разів 0x01 для кожного CPU */
static volatile LONG gPerfCapsMask = 0, gDiscMask = 0, gDomInfoMask = 0, gConstrMask = 0;   /* біт cpu = отримали TRUE */
static volatile LONG gDiscCntIn = -1;                 /* останній вхідний Count у 0x29; -1 — не було */
static volatile LONG gDiscCntBad = 0;                 /* 0x29 з Count != оголошеному */
/* 3.0.0.16 (§10.16): feedback-лічильник для fxppm. Колбеки — лише Interlocked; у реєстр пише PepFlush (PASSIVE). */
static volatile LONG64 gTsFbQry = 0, gTsFbRead = 0;    /* перша мітка UTC: 0x09 (будь-яка відповідь), 0x0A (TRUE) */
static volatile LONG gFbQryMask = 0;                  /* біт cpu = 0x09 повернув TRUE */
static volatile LONG gFbQryRej = 0;                   /* 0x09 => FALSE (не perf / Count < 1 / NULL) */
static volatile LONG gFbQryCntIn = -1;                /* останній вхідний Count у 0x09; -1 — не було */
static volatile LONG gFbQryRate = 0;                  /* останній NominalRate (МГц): (dom << 24) | МГц */
static volatile LONG gFbReadLast = 0;                 /* значення 0x0A: (cpu << 24) | (src << 20) | МГц; 3.0.0.17 — лише
                                                       * 1-й і далі кожен PEP_FB_LAST_EVERY-й TRUE кожного CPU (З2) */
static volatile LONG gFbReadMask = 0;                 /* біт cpu = 0x0A повернув TRUE (3.0.0.17: InterlockedOr раз на CPU) */
/* 3.0.0.17 (§10.17): 0x0A — реальна частота з EPSS +0x20. Джерело значення (src у Pep_FbReadLast / Pep_FbCpuLast): */
#define PEP_FB_SRC_NOM    0UL                         /* Nominal (нічого кращого: до PepHwInit) */
#define PEP_FB_SRC_LAST   1UL                         /* Mhz[LastIdx] — кеш останнього запису (як 3.0.0.16), лише при gE2On */
#define PEP_FB_SRC_MMIO   2UL                         /* EPSS +0x20: L після LMh => МГц */
#define PEP_FB_SRC_SAFE   3UL                         /* Mhz[Safe[0]] — безпечний індекс (до gE2On і після fail-safe, З1) */
#define PEP_FB_NSRC       4
#define PEP_FB_SLOTS      (PEP_CPUS + 1)              /* [PEP_CPUS] — Handle не наш CPU / NULL */
#define PEP_FB_LAST_EVERY 64UL                        /* степінь 2 */
#define PEP_FS_NOMMIO     (FS_D0EXIT | FS_SYSSTATE | FS_UNLOAD)   /* перехід живлення/вивантаження => без MMIO у 0x0A */
/* 3.0.0.18 (зауваження reviewer до 3.0.0.17): окрема маска «зараз без MMIO у 0x0A». Ставить PepFailSafeSrc (ті самі
 * біти, що й gFailSafe); D0Entry знімає FS_D0EXIT (повернення в D0 => 0x0A знову читає +0x20). gFailSafe не змінюється:
 * запис +0x320 після будь-якого fail-safe заборонено до ребуту, як і раніше. */
static volatile LONG gNoMmio = 0;
/* Per-CPU статистика 0x0A: окремий рядок кешу на слот (SYSTEM_CACHE_ALIGNMENT_SIZE = 128 на ARM64) — без false sharing.
 * Слот = CPU з Handle (не поточний процесор): лічильники — InterlockedIncrementNoFence (атомарні навіть якщо 0x0A
 * для одного CPU прийде з двох процесорів), MaxIrql/Last/Seen — прості записи (лише діагностика). Читає PepFlush. */
typedef struct DECLSPEC_CACHEALIGN _PEP_FBPC {
    volatile LONG Ok;                                 /* 0x0A => TRUE */
    volatile LONG Rej;                                /* 0x0A => FALSE */
    volatile LONG Src[PEP_FB_NSRC];                   /* TRUE за джерелом PEP_FB_SRC_* */
    volatile LONG Bad;                                /* відображення є, але L поза [EPSS_L_MIN, gFbMaxL] => fallback */
    volatile LONG Clamp;                              /* значення > Nominal => обрізано до Nominal */
    volatile LONG Thr;                                /* MMIO < Mhz[LastIdx] при gE2On (LMh/перехід тримає нижче запиту) */
    volatile LONG Last;                               /* останнє значення: (src << 20) | МГц */
    volatile LONG MaxIrql;
    volatile LONG Seen;                               /* 1 — мітка gTsFbRead і біт gFbReadMask уже поставлено */
    LONG          Pad[SYSTEM_CACHE_ALIGNMENT_SIZE / sizeof(LONG) - 12];   /* рівно рядок: без неявного вирівнювання (C4324) */
} PEP_FBPC;
C_ASSERT(sizeof(PEP_FBPC) == SYSTEM_CACHE_ALIGNMENT_SIZE && SYSTEM_CACHE_ALIGNMENT_SIZE >= 64);
C_ASSERT((PEP_FB_LAST_EVERY & (PEP_FB_LAST_EVERY - 1)) == 0);
static PEP_FBPC gFbPc[PEP_FB_SLOTS];
/* READONLY-відображення EPSS для 0x0A: публікує PepHwInit (InterlockedExchangePointer) ПІСЛЯ проходу R1 (домен enable=1);
 * далі НІКОЛИ не знімається (PEP не відреєструється; PepUnmapAll опубліковане Ro не чіпає) => читач не гониться з unmap. */
static PUCHAR volatile gFbRo[EPSS_DOMAINS];
static UCHAR    gFbMaxL[EPSS_DOMAINS];                /* найбільше L очікуваної LUT (94/126/166), PepExpInit */
static volatile LONG gFbSafeMhz[EPSS_DOMAINS];        /* Mhz[Safe[0]] (публікує PepHwInit); 0 — невідомо */
static ULONG    gMhzBad = 0;                          /* 3.0.0.16 (§10.16.4): біти 0..2 — домени з Mhz[0..AdvTop] НЕ строго зростаючими
                                                       * (або AdvTop >= Rows, Mhz[0] = 0); 0 — ок. Лише DriverEntry. */
static ULONG    gMhzBadAt = 0xFFFFFFFFUL;             /* перша невдача: (dom << 16) | i (Mhz[i] >= Mhz[i+1]); 0xFFFFFFFF — нема */

/* 3.0.0.15 (§10.15): ЛИШЕ лог необроблених PPM-ID >= 0x2C (default-гілка PepPpmNotify). Статичний буфер — без алокацій,
 * локів і реєстру в колбеку (IRQL до HIGH_LEVEL); пише лише PepFlush (PASSIVE). Повернене значення не змінюється. */
#define PEP_UNK_SLOTS   6                     /* 3.0.0.16: 4 -> 6 (+0x2C/0x2F, які тепер теж тут) */
#define PEP_UNK_BYTES   64
#define PEP_UNK_MIN_ID  0x2CUL
#define PEP_UNK_F_DATA  0x1UL                 /* Data != NULL */
#define PEP_UNK_F_SYS   0x2UL                 /* усі перевірки пройдено => копіювали (Len > 0) */
#define PEP_UNK_F_PAGE  0x4UL                 /* копію обрізано межею сторінки Data (Len < 64) */
#define PEP_UNK_F_NOH   0x8UL                 /* Handle == NULL */
#define PEP_UNK_F_NCAN  0x10UL                /* Data >= MM_SYSTEM_RANGE_START, але не канонічна 48-біт адреса ядра => НЕ копіювали */
#define PEP_UNK_F_HIRQL 0x20UL                /* Irql > DISPATCH_LEVEL: MmIsAddressValid недоступний => НЕ копіювали */
#define PEP_UNK_F_INVAL 0x40UL                /* MmIsAddressValid == FALSE для першого чи останнього байта => НЕ копіювали */
typedef struct _PEP_UNK {
    volatile LONG Id;                         /* 0 — вільний; інакше Notification (захоплення через CAS) */
    volatile LONG Ready;                      /* 1 — поля нижче заповнено (після цього не змінюються) */
    volatile LONG Cnt;                        /* скільки разів прийшов цей ID */
    LONG    Cpu;                              /* 0..7; -1 — Handle не наш CPU; -2 — Handle == NULL */
    ULONG   Irql;
    ULONG   Len;                              /* скільки байт *Data скопійовано (0..64), решта Data[] = 0 */
    ULONG   Flags;                            /* PEP_UNK_F_* */
    ULONG64 Ptr;                              /* значення Data (щоб розпізнати вкладені вказівники в дампі) */
    LONG64  Ts;                               /* UTC, FILETIME 100 нс (KeQuerySystemTimePrecise) */
    UCHAR   Data[PEP_UNK_BYTES];
} PEP_UNK;
static PEP_UNK gUnk[PEP_UNK_SLOTS];
static volatile LONG gUnkDrop = 0;                    /* виклики з (PEP_UNK_SLOTS+1)-м і далі різним ID (не записано) */

/* 3.0.0.8: дослід E1 файлом (лише PepMode == 1 рівно і заданий PepStageTest). Див. NOTES §10.7. */
#define PEP_STG_SIZE      8192
#define PEP_STG_SECTOR    4096
#define PEP_STG_SEQ_MAX   600
#define PEP_STG_MAGIC0    0x47545350UL   /* 'P','S','T','G' у файлі */
#define PEP_STG_MAGIC1    0x31515350UL   /* 'P','S','Q','1' у файлі */
#define PEP_ST_NONE       ((LONG)-1)     /* «не виконувалось» */
#pragma pack(push, 1)
typedef struct _PEP_STG_REC {            /* little-endian, 56 байт; CRC32 (IEEE, як zlib) по байтах 0..51 */
    ULONG   Magic;
    ULONG   Ver;                         /* 1 */
    ULONG   BootNo;
    ULONG   Seq;                         /* сектор 0: прапори (біт0 попередній сектор 0 валідний, біт1 StageTest=1); сектор 1: 1..600 */
    ULONG64 ITime;                       /* KeQueryInterruptTime, 100 нс від старту */
    ULONG64 STime;                       /* KeQuerySystemTimePrecise, FILETIME UTC */
    ULONG   St[4];                       /* сектор 0: open, query, read, розмір файлу; сектор 1: s0 write, s0 flush, попередній write, попередній flush */
    ULONG   Build;                       /* PEP_BUILD */
    ULONG   Crc;
} PEP_STG_REC;
#pragma pack(pop)
C_ASSERT(sizeof(PEP_STG_REC) == 56);
static ULONG    gStageTest = 0;
static BOOLEAN  gStageTestSet = FALSE;
static ULONG    gStageTestIgn = 0;                    /* 1 PepMode != 1, 2 значення не 0/1 */
static KMUTEX   gFileMx;                              /* PASSIVE; не guarded (синхронне I/O потребує спец. APC) */
static HANDLE   gFile = NULL;
static PUCHAR   gFileBuf = NULL;                      /* NonPaged, PAGE_SIZE => вирівняний */
static BOOLEAN  gFileLoop = FALSE;                    /* сектор 1 щосекунди */
static LONG     gFileOpenSt = PEP_ST_NONE, gFileQuerySt = PEP_ST_NONE, gFileRdSt = PEP_ST_NONE;
static LONG     gFileWrSt = PEP_ST_NONE, gFileFlSt = PEP_ST_NONE, gFileS0WrSt = PEP_ST_NONE, gFileS0FlSt = PEP_ST_NONE;
static ULONG    gFileSeq = 0, gFileErr = 0, gFileBootNo = 0, gFileSize = 0, gFileClosed = 0;

DRIVER_INITIALIZE         DriverEntry;
EVT_WDF_DRIVER_DEVICE_ADD PepEvtDeviceAdd;
EVT_WDF_DRIVER_UNLOAD     PepEvtDriverUnload;
EVT_WDF_DEVICE_D0_ENTRY   PepEvtD0Entry;
EVT_WDF_DEVICE_D0_EXIT    PepEvtD0Exit;
EVT_WDF_TIMER             PepEvtTimer;
PEPCALLBACKNOTIFYDPM      PepDpmNotify;
PEPCALLBACKNOTIFYPPM      PepPpmNotify;

static BOOLEAN  PepReadEnable(_In_ PUNICODE_STRING RegistryPath);
static VOID     PepEntryDcvs(VOID);
static VOID     PepReadParameters(_In_ WDFDRIVER Driver);
static NTSTATUS PepPinDriver(_In_ WDFDRIVER Driver, _In_ PDRIVER_OBJECT DriverObject);
static NTSTATUS PepRegister(_In_ BOOLEAN WithPpm);
static VOID     PepHwInit(VOID);
static VOID     PepE2Init(VOID);
static ULONG    PepArmWhyVal(VOID);
static VOID     PepRotate(_In_ WDFDEVICE Device);                                         /* 3.0.0.18 */
static BOOLEAN  PepSumGet(_In_ WDFKEY Key, _In_ PCUNICODE_STRING Name, _Out_ PEP_SUM *S);  /* 3.0.0.18 */
/* 3.0.0.19 (pipapep_se6.h, включено перед PepDpmNotify) */
static VOID     PepUnmap(_Inout_ PUCHAR *Pp);
static VOID     PepUnmapRw(VOID);                                                         /* 3.0.0.27 */
static PUCHAR   PepMap(_In_ ULONG64 Phys, _In_ BOOLEAN Write, _Out_ PBOOLEAN Fallback);
static NTSTATUS PepParamPutEx(_In_ PCWSTR Name, _In_ ULONG Type, _In_reads_bytes_(Len) const VOID *Buf, _In_ ULONG Len,
                              _In_ BOOLEAN AllowPend);
static NTSTATUS PepParamPut(_In_ PCWSTR Name, _In_ ULONG Type, _In_reads_bytes_(Len) const VOID *Buf, _In_ ULONG Len);
static NTSTATUS PepParamFlush(VOID);
static VOID     PutU(_In_ WDFKEY Key, _In_ PCWSTR Name, _In_ ULONG Val);
static VOID     PutB(_In_ WDFKEY Key, _In_ PCWSTR Name, _In_reads_bytes_(Len) const VOID *Buf, _In_ ULONG Len);
static VOID     PepFlush(_In_ WDFDEVICE Device, _In_ BOOLEAN ZwFlush);
EVT_WDF_DEVICE_SHUTDOWN_NOTIFICATION PepEvtShutdown;

#ifdef ALLOC_PRAGMA
#pragma alloc_text(INIT, DriverEntry)
#pragma alloc_text(INIT, PepReadEnable)
#pragma alloc_text(INIT, PepEntryDcvs)
#pragma alloc_text(INIT, PepReadParameters)
#pragma alloc_text(INIT, PepPinDriver)
#pragma alloc_text(INIT, PepRegister)
#pragma alloc_text(PAGE, PepEvtDeviceAdd)
#pragma alloc_text(PAGE, PepRotate)
#pragma alloc_text(PAGE, PepSumGet)
#endif
/* Усе, що викликається з колбеків PoFx, — у невивантажуваній .text без локів/алокацій:
 * DPM приходить до DISPATCH_LEVEL (REGISTER_CRASHDUMP_DEVICE — до HIGH), PPM — до HIGH_LEVEL (pepfx.h:
 * PEPCALLBACKNOTIFYPPM _IRQL_requires_max_(HIGH_LEVEL)). */

/* ------------------------------------------------------------------ дрібні помічники (будь-який IRQL) */

static VOID PepTouch(VOID)
{
    InterlockedExchange(&gDirty, 1);
}

static VOID PepMaxL(_Inout_ volatile LONG *Dst, _In_ LONG Val)
{
    LONG cur = *Dst;
    while (Val > cur) {
        LONG prev = InterlockedCompareExchange(Dst, Val, cur);
        if (prev == cur) break;
        cur = prev;
    }
}

static ULONG PepNowMs(VOID)
{
    return (ULONG)(KeQueryInterruptTime() / 10000);
}

/* 3.0.0.14: перша мітка UTC (KeQuerySystemTimePrecise — будь-який IRQL), без локів. */
static VOID PepStampOnce(_Inout_ volatile LONG64 *Dst)
{
    LARGE_INTEGER t;

    if (InterlockedCompareExchange64(Dst, 0, 0) != 0) return;
    KeQuerySystemTimePrecise(&t);
    if (t.QuadPart == 0) t.QuadPart = 1;
    (VOID)InterlockedCompareExchange64(Dst, t.QuadPart, 0);
}

static WCHAR PepUp(_In_ WCHAR c)
{
    return (c >= L'a' && c <= L'z') ? (WCHAR)(c - (L'a' - L'A')) : c;
}

static BOOLEAN PepEqNoCase(_In_reads_(Cch) const WCHAR *A, _In_reads_(Cch) const WCHAR *B, _In_ ULONG Cch)
{
    ULONG i;
    for (i = 0; i < Cch; i++) {
        if (PepUp(A[i]) != PepUp(B[i])) return FALSE;
    }
    return TRUE;
}

static BOOLEAN PepMatch(_In_opt_ PCUNICODE_STRING Id, _In_reads_(Count) const PEP_ALLOW *List, _In_ ULONG Count)
{
    ULONG i, j, idCch;

    if (Id == NULL || Id->Buffer == NULL) return FALSE;
    idCch = Id->Length / sizeof(WCHAR);
    if (idCch == 0 || idCch > 1024) return FALSE;

    for (i = 0; i < Count; i++) {
        ULONG n = List[i].Cch;
        if (n == 0 || n > idCch || List[i].Text == NULL) continue;
        if (!List[i].Substring) {
            if (n == idCch && PepEqNoCase(Id->Buffer, List[i].Text, n)) return TRUE;
            continue;
        }
        for (j = 0; j + n <= idCch; j++) {
            if (PepEqNoCase(Id->Buffer + j, List[i].Text, n)) return TRUE;
        }
    }
    return FALSE;
}

static BOOLEAN PepIdAllowed(_In_opt_ PCUNICODE_STRING Id)
{
    if ((gModeEff & PM_V2) == 0) return FALSE;
    if (PepMatch(Id, gAllow, ARRAYSIZE(gAllow))) return TRUE;
    return PepMatch(Id, gExtra, gExtraCount);
}

/* \_SB.SYSM.CLUS.CPUn (n = 0..7) => n; інакше -1. */
static LONG PepCpuFromId(_In_opt_ PCUNICODE_STRING Id)
{
    ULONG cch;
    WCHAR c;

    if (Id == NULL || Id->Buffer == NULL) return -1;
    cch = Id->Length / sizeof(WCHAR);
    if (cch != PEP_CPU_PREFIX_CCH + 1) return -1;
    if (!PepEqNoCase(Id->Buffer, gCpuPrefix, PEP_CPU_PREFIX_CCH)) return -1;
    c = Id->Buffer[PEP_CPU_PREFIX_CCH];
    if (c < L'0' || c > L'7') return -1;
    return (LONG)(c - L'0');
}

static BOOLEAN PepCpuWanted(_In_opt_ PCUNICODE_STRING Id)
{
    return (gPpmWanted && PepCpuFromId(Id) >= 0);
}

static ULONG PepDomOfCpu(_In_ ULONG Cpu)
{
    return (Cpu >= 7) ? 2UL : (Cpu >= 4) ? 1UL : 0UL;
}

static VOID PepCopyId(_Out_writes_(PEP_STR_CCH + 1) WCHAR *Dst, _In_ WCHAR Tag, _In_opt_ PCUNICODE_STRING Id)
{
    ULONG n = 0, i;

    Dst[0] = Tag;
    Dst[1] = L':';
    if (Id != NULL && Id->Buffer != NULL) {
        n = Id->Length / sizeof(WCHAR);
        if (n > PEP_ID_CCH) n = PEP_ID_CCH;
        for (i = 0; i < n; i++) Dst[2 + i] = Id->Buffer[i];
    }
    Dst[2 + n] = 0;
}

static VOID PepNoteId(_In_ WCHAR Tag, _In_opt_ PCUNICODE_STRING Id, _In_ BOOLEAN Ours)
{
    KIRQL irql;

    if (KeGetCurrentIrql() > DISPATCH_LEVEL) return;

    KeAcquireSpinLock(&gLock, &irql);
    if (Tag == L'P' && gSeenPrepN < PEP_SEEN) PepCopyId(gSeenPrep[gSeenPrepN++], Tag, Id);
    if (Tag == L'R' && gSeenRegN < PEP_SEEN)  PepCopyId(gSeenReg[gSeenRegN++], Tag, Id);
    if (Tag != L'A' && gWatchN < PEP_WATCH && PepMatch(Id, gWatch, ARRAYSIZE(gWatch))) {
        PepCopyId(gWatchId[gWatchN++], Tag, Id);
    }
    PepCopyId(Ours ? gLastAcc : gLastRej, Tag, Id);
    KeReleaseSpinLock(&gLock, irql);
}

static PEP_DEV *PepDevFromHandle(_In_opt_ PEPHANDLE Handle)
{
    ULONG_PTR p = (ULONG_PTR)Handle;
    ULONG_PTR b = (ULONG_PTR)&gDev[0];
    PEP_DEV *d;

    if (p < b || p >= b + sizeof(gDev) || ((p - b) % sizeof(PEP_DEV)) != 0) {
        InterlockedIncrement(&gBadHandle);
        return NULL;
    }
    d = (PEP_DEV *)p;
    if (d->InUse == 0) {
        InterlockedIncrement(&gBadHandle);
        return NULL;
    }
    return d;
}

static ULONG PepSetCount(_In_ const PEP_DEV *d)
{
    return (d->PerfSetCount != 0) ? d->PerfSetCount : PEP_DEF_SETS;
}

static ULONG PepStateCount(_In_ const PEP_DEV *d, _In_ ULONG Set)
{
    if (d->PerfSetCount != 0 && Set < PEP_MAX_SETS && d->PerfStateCount[Set] != 0) return d->PerfStateCount[Set];
    return PEP_DEF_STATES;
}

/* ------------------------------------------------------------------ MMIO (будь-який IRQL; лише вирівняні 32 біти) */

static ULONG PepRd(_In_ PUCHAR Base, _In_ ULONG Off)
{
    return READ_REGISTER_ULONG((volatile ULONG *)(Base + (Off & ~3UL)));
}

/* ЄДИНЕ місце, де ми пишемо в залізо: лише +0x320 (+4*i у per-core), лише через RW-відображення домену. */
static VOID PepWrPerf(_In_ ULONG Dom, _In_ ULONG Core, _In_ ULONG Idx)
{
    PUCHAR b = gDom[Dom].Rw;
    if (b == NULL || Core >= 4) return;
    WRITE_REGISTER_ULONG((volatile ULONG *)(b + EPSS_PERF + 4 * Core), Idx);
}

static VOID PepHwSetIdx(_In_ ULONG Dom, _In_ ULONG Idx)
{
    ULONG i;
    if (gDom[Dom].PerCore) {
        for (i = 0; i < gDomCpus[Dom]; i++) PepWrPerf(Dom, i, Idx);   /* як Linux: той самий індекс у кожне ядро */
    } else {
        PepWrPerf(Dom, 0, Idx);
    }
}

static VOID PepHwRestore(_In_ ULONG Dom)
{
    ULONG i;
    if (gDom[Dom].PerCore) {
        for (i = 0; i < gDomCpus[Dom]; i++) PepWrPerf(Dom, i, gDom[Dom].Safe[i]);
    } else {
        PepWrPerf(Dom, 0, gDom[Dom].Safe[0]);
    }
    InterlockedExchange(&gDom[Dom].LastIdx, (LONG)gDom[Dom].Safe[0]);
}

/* ------------------------------------------------------------------ FAIL-SAFE (будь-який IRQL) */

/*
 * Порядок (Деккер на повних бар'єрах Interlocked*):
 *   запис:     InterlockedIncrement(gInFlight); if (gFailSafe == 0) { ... пишемо ... }; InterlockedDecrement(gInFlight)
 *   fail-safe: InterlockedOr(gFailSafe); чекаємо gInFlight == 0 (обмежено); пишемо безпечні індекси.
 * Після того, як прапор стоїть, новий запис почати неможливо; ті, хто вже всередині, дописують ДО нашого відновлення.
 * Викликати НЕ можна зсередини власного запису (gInFlight включав би нас) — у коді такого немає.
 */
static VOID PepFailSafeSrc(_In_ ULONG Reason, _In_ ULONG Src)
{
    LONG old;
    ULONG d, spins, limit;

    if ((Reason & PEP_FS_NOMMIO) != 0) InterlockedOr(&gNoMmio, (LONG)(Reason & PEP_FS_NOMMIO));   /* 3.0.0.18 */
    old = InterlockedOr(&gFailSafe, (LONG)Reason);
    PepTouch();
    if (old != 0) return;                                   /* уже відновлено */

    InterlockedExchange(&gFailSrc, (LONG)Src);              /* 3.0.0.9: лише перший FailSafe (old == 0) */
    InterlockedExchange(&gFailMs, (LONG)PepNowMs());
    InterlockedExchange(&gE2On, 0);
    /* Усі секції запису виконуються на >= DISPATCH_LEVEL, тож викликач на <= DISPATCH не може перервати секцію на
     * своєму CPU — чекаємо довго. Викликач на HIGH_LEVEL міг перервати секцію на ЦЬОМУ ж CPU — там спін не завершиться,
     * тому лише коротко; решту закривають пост-перевірка в PepApplyDomain і повтори таймера (PEP_RESTORE_RETRY). */
    limit = (KeGetCurrentIrql() <= DISPATCH_LEVEL) ? 1000000UL : 2000UL;
    for (spins = 0; spins < limit && InterlockedCompareExchange(&gInFlight, 0, 0) != 0; spins++) {
        YieldProcessor();
    }
    if (spins >= limit) InterlockedOr(&gFailSafe, (LONG)FS_SPIN);

    for (d = 0; d < EPSS_DOMAINS; d++) {
        if ((gWroteMask & (1L << d)) != 0) PepHwRestore(d);
    }
    InterlockedExchange(&gFlushNow, 1);
}

static VOID PepFailSafe(_In_ ULONG Reason)
{
    PepFailSafeSrc(Reason, 0);
}

/* ------------------------------------------------------------------ P-стани (будь-який IRQL) */

/* Стеля домену: PepMaxIdx, теплова стеля, «застаріла температура» => безпечний індекс. */
static ULONG PepDomCap(_In_ ULONG Dom)
{
    const PEP_DOM *D = &gDom[Dom];
    ULONG cap = D->MaxIdx;
    LONG tc = D->Cap;
    LONG sc = gTsCapIdx[Dom];                                /* 3.0.0.26: лише обмежує згори */
    LONG64 age = (LONG64)KeQueryInterruptTime() - gThermOkTime;

    if (tc >= 0 && (ULONG)tc < cap) cap = (ULONG)tc;
    if (sc >= 0 && (ULONG)sc < cap) cap = (ULONG)sc;
    if (age > PEP_STALE_100NS) {
        if (D->SoftIdx < cap) cap = D->SoftIdx;
        InterlockedIncrement(&gThermStale);
    }
    return cap;
}

/* Викликати лише між InterlockedIncrement/Decrement(gInFlight) і лише якщо gFailSafe == 0. */
static VOID PepApplyDomain(_In_ ULONG Dom, _In_ BOOLEAN Force)
{
    PEP_DOM *D = &gDom[Dom];
    ULONG want = 0, i, cap;
    BOOLEAN voted = FALSE;

    if (D->Rw == NULL) return;
    /* 3.0.0.14: ядро, що ще не голосувало (-1), не враховується (SW_ALL: ядро може слати запит лише одному CPU домену);
     * жодного голосу => безпечний індекс, як раніше. Спільний домен: максимум бажань тих, хто голосував. */
    for (i = 0; i < gDomCpus[Dom]; i++) {
        LONG wl = gCpuWant[gDomFirst[Dom] + i];
        if (wl < 0) continue;
        voted = TRUE;
        if ((ULONG)wl > want) want = (ULONG)wl;
    }
    if (!voted) want = D->Safe[0];
    cap = PepDomCap(Dom);
    if (want > cap) want = cap;
    if (want >= D->Rows) want = D->Safe[0];                  /* не має статися (MaxIdx <= Rows-1) */
    if (!Force && D->LastIdx == (LONG)want) return;

    InterlockedOr(&gWroteMask, 1L << Dom);                   /* ДО запису: fail-safe знатиме, що відновлювати */
    if (InterlockedCompareExchange(&gFailSafe, 0, 0) != 0) return;   /* К1(1): перевірка безпосередньо перед записом */
    PepHwSetIdx(Dom, want);
    InterlockedExchange(&D->LastIdx, (LONG)want);
    InterlockedIncrement(&gPerfWrites);
    if (InterlockedCompareExchange(&gFailSafe, 0, 0) != 0) {        /* К1(2): fail-safe настав під час запису */
        PepHwRestore(Dom);
        InterlockedIncrement(&gRestorePost);
    }
}

static VOID PepRequestIdx(_In_ ULONG Cpu, _In_ ULONG Idx)
{
    ULONG dom = PepDomOfCpu(Cpu);
    KIRQL old = PASSIVE_LEVEL;
    BOOLEAN raised = FALSE;

    if (KeGetCurrentIrql() < DISPATCH_LEVEL) {               /* секція запису — завжди >= DISPATCH (див. PepFailSafe) */
        KeRaiseIrql(DISPATCH_LEVEL, &old);
        raised = TRUE;
    }
    InterlockedIncrement(&gInFlight);
    if (gFailSafe == 0) {
        InterlockedExchange(&gCpuWant[Cpu], (LONG)Idx);       /* бажання пам'ятаємо і до старту E2 */
        InterlockedExchange(&gPerfLastIdx, (LONG)((Cpu << 16) | Idx));
        if (gE2On != 0) {
            PepApplyDomain(dom, FALSE);                      /* запис +0x320 — лише після відкладеного старту E2 */
        } else {                                             /* 3.0.0.13: до бар'єра — лише запам'ятали, «прийнято» */
            InterlockedIncrement(&gPreBarReq);
            InterlockedExchange(&gPreBarLast, (LONG)((Cpu << 16) | Idx));
        }
    }
    InterlockedDecrement(&gInFlight);
    if (raised) KeLowerIrql(old);
}

/* Найменший індекс <= MaxIdx з частотою >= Mhz (або MaxIdx). */
static ULONG PepIdxUp(_In_ ULONG Dom, _In_ ULONG Mhz)
{
    ULONG i;
    for (i = 0; i <= gDom[Dom].MaxIdx; i++) {
        if (gDom[Dom].Mhz[i] >= Mhz) return i;
    }
    return gDom[Dom].MaxIdx;
}

/* Найбільший індекс <= MaxIdx з частотою <= Mhz (або 0). */
static ULONG PepIdxDown(_In_ ULONG Dom, _In_ ULONG Mhz)
{
    ULONG i = gDom[Dom].MaxIdx + 1;
    while (i > 0) {
        i--;
        if (gDom[Dom].Mhz[i] <= Mhz) return i;
    }
    return 0;
}

/* Дискретні стани (0x29/0x2B): k = 0 — найвищий (як _PSS), k = AdvTop — індекс LUT 0.
 * 3.0.0.14: шкала станів = gAdvTop (заморожено в DriverEntry до PoFx), а НЕ поточний MaxIdx: якщо MaxIdx потім знизиться
 * (E2Init, невдалий запис TryIdx), індекси ядра не зсуваються; обрізання до MaxIdx/теплової стелі — у PepApplyDomain. */
static ULONG PepIdxFromState(_In_ ULONG Dom, _In_ ULONG K)
{
    ULONG top = gAdvTop[Dom];
    if (K > top) K = top;
    return top - K;
}

/* 3.0.0.14: значення шкали (МГц, ЄДИНА для всіх CPU) для 0x0B/0x0C; усі вони — серед станів 0x29 (індекси 0..AdvTop). */
static ULONG PepAdvMhz(_In_ ULONG Dom, _In_ ULONG Idx)
{
    ULONG top = gAdvTop[Dom];
    return gDom[Dom].Mhz[(Idx > top) ? top : Idx];
}

/* 3.0.0.16: Nominal МГц домену — ОДНЕ значення для 0x0B (Highest/Nominal), 0x0C, стану k=0 у 0x29 і NominalRate у 0x09. */
static ULONG PepNomMhz(_In_ ULONG Dom)
{
    return PepAdvMhz(Dom, gAdvTop[Dom]);
}

/* 3.0.0.16 (§10.16.4, DriverEntry після заморожування gAdvTop): Mhz[0..AdvTop] кожного домену строго зростає, Mhz[0] != 0,
 * AdvTop < Rows. Інакше fxppm відкине 0x29 (E0x18/E0x15) — краще не оголошувати P-стани взагалі (fail-closed). */
static BOOLEAN PepMhzMonoOk(VOID)
{
    ULONG d, i;

    gMhzBad = 0;
    gMhzBadAt = 0xFFFFFFFFUL;
    for (d = 0; d < EPSS_DOMAINS; d++) {
        const PEP_DOM *D = &gDom[d];
        ULONG top = gAdvTop[d];
        ULONG at = 0xFFFFFFFFUL;
        if (D->Rows == 0 || D->Rows > EPSS_ROWS_MAX || top >= D->Rows) {
            at = 0xFFFFUL;
        } else if (D->Mhz[0] == 0) {
            at = 0xFFFEUL;
        } else {
            for (i = 0; i < top; i++) {
                if (D->Mhz[i] >= D->Mhz[i + 1]) { at = i; break; }
            }
        }
        if (at != 0xFFFFFFFFUL) {
            gMhzBad |= 1UL << d;
            if (gMhzBadAt == 0xFFFFFFFFUL) gMhzBadAt = (d << 16) | at;
        }
    }
    return (gMhzBad == 0);
}

/* ------------------------------------------------------------------ 3.0.0.15: лог необроблених PPM-ID (будь-який IRQL) */

/* Перший виклик кожного з до PEP_UNK_SLOTS різних ID — знімок у gUnk; повтори — лише Cnt. Нічого не повертає і не
 * змінює *Data. Безпека читання *Data (§10.15.2): копіюємо лише в межах ТІЄЇ Ж сторінки, що й Data. Ядро передає Data
 * як структуру, доступну на IRQL виклику, тож її сторінка відображена (на DISPATCH+ — ще й резидентна і не може бути
 * вивантажена: інакше доступ самого ядра був би помилкою); резидентність — посторінкова, тож будь-який байт цієї
 * сторінки читається без фолту. Наступну сторінку НЕ читаємо (MmIsAddressValid — лише <= DISPATCH і не гарантує
 * відсутність фолту для вивантажуваної пам'яті). Адреси нижче MM_SYSTEM_RANGE_START не читаємо взагалі.
 * Додатково (рішення власника, ще в 3.0.0.15): Data має бути канонічною 48-біт адресою ядра (біти 63..47 = 1; на
 * 52-біт VA це консервативно — лише відмова копіювати), і MmIsAddressValid(перший) && MmIsAddressValid(останній байт
 * копії) — лише на Irql <= DISPATCH_LEVEL; на вищому IRQL не копіюємо, лише прапорець. */
static VOID PepUnkNote(_In_ ULONG Notification, _In_ LONG Cpu, _In_ BOOLEAN NoHandle, _In_opt_ PVOID Data, _In_ KIRQL Irql)
{
    ULONG s, i, n, fl;
    LARGE_INTEGER t;

    for (s = 0; s < PEP_UNK_SLOTS; s++) {
        PEP_UNK *u = &gUnk[s];
        LONG prev = InterlockedCompareExchange(&u->Id, (LONG)Notification, 0);
        if (prev == (LONG)Notification) {
            InterlockedIncrement(&u->Cnt);
            return;
        }
        if (prev != 0) continue;

        /* слот захоплено: перший виклик цього ID */
        fl = NoHandle ? PEP_UNK_F_NOH : 0;
        n = 0;
        if (Data != NULL) {
            fl |= PEP_UNK_F_DATA;
            if ((ULONG_PTR)Data >= (ULONG_PTR)MM_SYSTEM_RANGE_START) {
                const volatile UCHAR *p = (const volatile UCHAR *)Data;
                ULONG room = (ULONG)PAGE_SIZE - BYTE_OFFSET(Data);
                ULONG want = (room < PEP_UNK_BYTES) ? room : PEP_UNK_BYTES;   /* 1..64, у межах сторінки Data */
                if (((ULONG64)(ULONG_PTR)Data >> 47) != 0x1FFFFULL) {
                    fl |= PEP_UNK_F_NCAN;
                } else if (Irql > DISPATCH_LEVEL) {
                    fl |= PEP_UNK_F_HIRQL;
                } else if (!MmIsAddressValid(Data) || !MmIsAddressValid((PVOID)((PUCHAR)Data + (want - 1)))) {
                    fl |= PEP_UNK_F_INVAL;
                } else {
                    n = want;
                    fl |= PEP_UNK_F_SYS;
                    if (n < PEP_UNK_BYTES) fl |= PEP_UNK_F_PAGE;
                    for (i = 0; i < n; i++) u->Data[i] = p[i];
                }
            }
        }
        for (i = n; i < PEP_UNK_BYTES; i++) u->Data[i] = 0;
        KeQuerySystemTimePrecise(&t);
        u->Cpu = NoHandle ? -2 : Cpu;
        u->Irql = (ULONG)Irql;
        u->Len = n;
        u->Flags = fl;
        u->Ptr = (ULONG64)(ULONG_PTR)Data;
        u->Ts = t.QuadPart;
        InterlockedIncrement(&u->Cnt);
        InterlockedExchange(&u->Ready, 1);           /* публікація: повний бар'єр після полів */
        return;
    }
    InterlockedIncrement(&gUnkDrop);
}

/* ------------------------------------------------------------------ 3.0.0.17: 0x0A FEEDBACK_READ (будь-який IRQL) */

/* МГц домену з EPSS +0x20 (біти 7:0 = L після LMh; та сама формула, що й Pep_D*_LmhL / gTryRealS у PepStageTick і
 * qcom_lmh_get_throttle_freq у Linux: L * 19,2 МГц), або 0, якщо читати не можна чи значення поза межами (*Bad).
 * Безпечність на DISPATCH/HIGH (§10.17.2): відображення — nonpaged системні PTE (MmMapIoSpaceEx NOCACHE, READONLY), не
 * пейджиться і після публікації не знімається; READ_REGISTER_ULONG дозволено на будь-якому IRQL; +0x20 — регістр
 * стану без побічних ефектів читання (не read-to-clear: переривання LMh чистить окремий +0x308, який ми не чіпаємо);
 * той самий регістр уже читає таймер (PepLmh) щосекунди з R1 і Linux у .get/LMh-poll. Без локів, алокацій, реєстру. */
static ULONG PepFbMmioMhz(_In_ ULONG Dom, _Out_ PBOOLEAN Bad)
{
    PUCHAR b;
    ULONG l;

    *Bad = FALSE;
    if (((ULONG)gNoMmio & PEP_FS_NOMMIO) != 0) return 0;     /* вимкнення/сон/вивантаження: лише кеш/безпечне;
                                                              * 3.0.0.18: D0Entry знімає FS_D0EXIT з gNoMmio */
    b = (PUCHAR)ReadPointerAcquire((PVOID const volatile *)&gFbRo[Dom]);
    if (b == NULL) return 0;                                 /* до PepHwInit / R1 вимкнено / домен enable=0 */
    l = PepRd(b, EPSS_STATE) & 0xFFUL;
    if (l < EPSS_L_MIN || l > gFbMaxL[Dom]) {                /* у т.ч. L == 0 */
        *Bad = TRUE;
        return 0;
    }
    if (gDom[Dom].Src[0] == 0 && l <= gDom[Dom].L[0]) return gDom[Dom].Mhz[0];   /* рядок src=0 (GPLL0/2): 300 МГц */
    return PEP_MHZ_L(l);
}

/* 0x0A: InstantaneousValue у МГц (fxppm: percent = Value * 100 / NominalRate, статус ігнорує). Джерела по черзі:
 * MMIO (+0x20) -> Mhz[LastIdx] (лише gE2On, як 3.0.0.16) -> Mhz[Safe[0]] (З1: до gE2On і після fail-safe залізо стоїть
 * на безпечному індексі — ми або не писали, або відновили його) -> Nominal (до PepHwInit нічого не відомо). Результат
 * <= Nominal (Highest = Nominal у 0x0B). Лише per-CPU рядок gFbPc; спільне — лише раз на CPU (маска, мітка) і кожен
 * PEP_FB_LAST_EVERY-й виклик (gFbReadLast). */
static BOOLEAN PepFbRead(_In_opt_ PEPHANDLE Handle, _In_opt_ PVOID Data, _In_ KIRQL Irql)
{
    PPEP_PPM_FEEDBACK_READ r = (PPEP_PPM_FEEDBACK_READ)Data;
    PEP_DEV *dev = (Handle != NULL) ? PepDevFromHandle(Handle) : NULL;
    LONG cpu = (dev != NULL && dev->IsCpu && dev->Cpu < PEP_CPUS) ? (LONG)dev->Cpu : -1;
    PEP_FBPC *pc = &gFbPc[(cpu >= 0) ? (ULONG)cpu : PEP_CPUS];
    ULONG dom, nom, mhz, src, v;
    LONG n, li;
    BOOLEAN bad;

    if ((LONG)Irql > pc->MaxIrql) pc->MaxIrql = (LONG)Irql;
    if (r == NULL || cpu < 0 || gE2Adv != PEP_ADV_ON || r->CounterIndex != 0) {
        InterlockedIncrementNoFence(&pc->Rej);
        return FALSE;
    }
    dom = PepDomOfCpu((ULONG)cpu);
    nom = PepNomMhz(dom);
    mhz = nom;
    src = PEP_FB_SRC_NOM;
    li = gDom[dom].LastIdx;                                  /* volatile 32-біт читання (атомарне) */
    if (li >= 0 && ((ULONG)li >= gDom[dom].Rows || (ULONG)li >= EPSS_ROWS_MAX)) li = -1;
    v = PepFbMmioMhz(dom, &bad);
    if (v != 0) {
        mhz = v;
        src = PEP_FB_SRC_MMIO;
        if (gE2On != 0 && li >= 0 && v < gDom[dom].Mhz[li]) InterlockedIncrementNoFence(&pc->Thr);
    } else {
        if (bad) InterlockedIncrementNoFence(&pc->Bad);
        if (gE2On != 0 && li >= 0) {
            mhz = gDom[dom].Mhz[li];
            src = PEP_FB_SRC_LAST;
        } else {
            v = (ULONG)gFbSafeMhz[dom];
            if (v != 0) {
                mhz = v;
                src = PEP_FB_SRC_SAFE;
            }
        }
    }
    if (mhz > nom) {
        mhz = nom;
        InterlockedIncrementNoFence(&pc->Clamp);
    }
    r->InstantaneousValue = (ULONG64)mhz;

    n = InterlockedIncrementNoFence(&pc->Ok);
    InterlockedIncrementNoFence(&pc->Src[src]);
    pc->Last = (LONG)((src << 20) | (mhz & 0xFFFFFUL));
    if (pc->Seen == 0) {                                     /* раз на CPU: мітка першого TRUE і біт маски (З2) */
        pc->Seen = 1;
        if (gTsFbRead == 0) PepStampOnce(&gTsFbRead);
        InterlockedOr(&gFbReadMask, 1L << cpu);
    }
    if (((ULONG)n & (PEP_FB_LAST_EVERY - 1UL)) == 1UL) {
        InterlockedExchange(&gFbReadLast, (LONG)(((ULONG)cpu << 24) | (src << 20) | (mhz & 0xFFFFFUL)));
    }
    return TRUE;
}

/* ------------------------------------------------------------------ PPM-колбек (до HIGH_LEVEL: без локів, алокацій, реєстру) */

_Use_decl_annotations_
BOOLEAN PepPpmNotify(PEPHANDLE Handle, ULONG Notification, PVOID Data)
{
    KIRQL irql = KeGetCurrentIrql();
    PEP_DEV *dev = NULL;
    LONG cpu = -1;
    ULONG dom = 0, i;

    /* 3.0.0.17 (З2): 0x0A — найчастіше сповіщення (DISPATCH); спільні лічильники прологу (gPpmCnt, gPpmLastId, gDirty,
     * gPpmMaxIrql, gPpmNoDev) він НЕ чіпає — лише свій per-CPU рядок (Pep_PpmCnt[0x0A] складає PepFlush). */
    if (Notification == PEP_NOTIFY_PPM_FEEDBACK_READ) return PepFbRead(Handle, Data, irql);

    if (Notification < PEP_NCNT) {
        InterlockedIncrement(&gPpmCnt[Notification]);
    } else {
        InterlockedIncrement(&gPpmHigh);
    }
    InterlockedExchange(&gPpmLastId, (LONG)Notification);
    PepMaxL(&gPpmMaxIrql, (LONG)irql);
    PepTouch();

    if (Handle != NULL) {
        dev = PepDevFromHandle(Handle);
        if (dev != NULL && dev->IsCpu) {
            cpu = (LONG)dev->Cpu;
            dom = PepDomOfCpu(dev->Cpu);
        }
    }
    if (cpu < 0) InterlockedIncrement(&gPpmNoDev);

    switch (Notification) {

    case PEP_NOTIFY_PPM_QUERY_CAPABILITIES: {           /* 0x01 */
        PPEP_PPM_QUERY_CAPABILITIES c = (PPEP_PPM_QUERY_CAPABILITIES)Data;
        LONG adv = gE2Adv;
        BOOLEAN perf;
        UCHAR disc;
        if (c == NULL) return FALSE;
        if (cpu >= 0) {
            (VOID)InterlockedCompareExchange64(&gCapsT0, (LONG64)KeQueryInterruptTime(), 0);
            PepStampOnce(&gTsCaps);
            /* 3.0.0.11 (К-2): ворота ще не відкрито (Arm=2 не durable) => засувка LATE: у цьому буті P-станів не буде
             * для ЖОДНОГО CPU (без змішаного оголошення). 3.0.0.13: WAIT більше не ставиться, CAS — no-op. */
            adv = InterlockedCompareExchange(&gE2Adv, PEP_ADV_LATE, PEP_ADV_WAIT);
        }
        perf = (adv == PEP_ADV_ON && gFailSafe == 0 && cpu >= 0);   /* запис у залізо — лише після gE2On */
        /* 3.0.0.14 (вимога власника): дискретні стани ЗАВЖДИ при perf=TRUE (PepDiscrete більше не впливає);
         * кількість = рядки LUT домену до стелі (AdvTop = MaxIdx з DriverEntry) — стани вище капу ядро не бачить. */
        disc = perf ? (UCHAR)(gAdvTop[dom] + 1) : 0;
        /* 3.0.0.16 (REPORT §3.2): fxppm InitPepPerfStates без лічильника => E0xB, біт PEP-perf знято, 0x0B не шлеться */
        c->FeedbackCounterCount = perf ? 1UL : 0UL;
        c->IdleStateCount = 0;                           /* idle — не наш: _LPI з DSDT */
        c->PerformanceStatesSupported = perf;
        c->ParkingSupported = FALSE;
        c->DiscretePerformanceStateCount = disc;
        c->Reserved = 0;
        if (cpu >= 0) {
            InterlockedExchange(&gCapsCpu[cpu], (LONG)(0x80000000UL | ((perf ? 1UL : 0UL) << 8) | (ULONG)disc));
            InterlockedIncrement(&gCapsCpuN[cpu]);
        }
        if (perf) {
            InterlockedIncrement(&gCapsPerf);
            (VOID)InterlockedCompareExchange64(&gCapsPerfT0, (LONG64)KeQueryInterruptTime(), 0);   /* 3.0.0.12 */
            PepStampOnce(&gTsCapsPerf);
        }
        return TRUE;
    }

    case PEP_NOTIFY_PPM_LPI_SUPPORTED: {                /* 0x22 */
        PPEP_PPM_LPI_SUPPORTED l = (PPEP_PPM_LPI_SUPPORTED)Data;
        if (l == NULL) return FALSE;
        l->OverrideLpiStates = FALSE;                    /* ядро бере _LPI з ACPI */
        return TRUE;
    }

    case PEP_NOTIFY_PPM_IDLE_EXECUTE:                   /* 0x05 — не наші idle-стани */
    case PEP_NOTIFY_PPM_IDLE_PRE_EXECUTE:               /* 0x15 */
        PepFailSafeSrc(FS_IDLE, 0x100UL | Notification);
        return FALSE;

    case PEP_NOTIFY_PPM_LPI_PRE_EXECUTE: {              /* 0x25 — нічого не міняємо, «можна входити» */
        PPEP_PPM_LPI_PRE_EXECUTE p = (PPEP_PPM_LPI_PRE_EXECUTE)Data;
        if (p == NULL) return FALSE;
        p->Status = STATUS_SUCCESS;
        if (gSlp0.On) Slp0LpiPre(&gSlp0, p->CoordinatedStateCount, p->CoordinatedStates, (slp_q)KeQueryInterruptTime(), (slp_l)p->Status);
        return TRUE;
    }

    case PEP_NOTIFY_PPM_PERF_CHECK_COMPLETE:            /* 0x21 (DISPATCH) — лише до відома, no-op */
        PepStampOnce(&gTsPerfCheck);
        return TRUE;

    case PEP_NOTIFY_PPM_LPI_COMPLETE:                   /* 0x26; 3.0.0.32: окремо лише для M0 (відповідь — TRUE, як .31) */
        if (gSlp0.On && Data != NULL) {
            Slp0LpiCpl(&gSlp0, ((PPEP_PPM_LPI_COMPLETE)Data)->CoordinatedStateCount,
                       ((PPEP_PPM_LPI_COMPLETE)Data)->CoordinatedStates, (slp_q)KeQueryInterruptTime());
        }
        return TRUE;

    case PEP_NOTIFY_PPM_RESUME_FROM_SYSTEM_STATE:       /* 0x28 */
        if (gSlp0.On) Slp0Sys(&gSlp0, 0, (slp_q)KeQueryInterruptTime());
        if (gBcm.On) BcmGlbSys(&gBcm, 0);              /* 3.0.0.33: лише прапорець (TCS -- з тіку) */
        if (gSlg.On) SlgSys(&gSlg, 0);                 /* 3.0.0.34: лише прапорець */
        return TRUE;

    case PEP_NOTIFY_PPM_ENTER_SYSTEM_STATE:             /* 0x27 — перед сном/вимкненням повертаємо безпечні індекси */
        InterlockedIncrement(&gSysStateCnt);
        if (gSlp0.On) Slp0Sys(&gSlp0, 1, (slp_q)KeQueryInterruptTime());
        if (gBcm.On) BcmGlbSys(&gBcm, 1);              /* 3.0.0.33: до 0x28 модуль BCM TCS не чіпає */
        if (gSlg.On) SlgSys(&gSlg, 1);                 /* 3.0.0.34: до 0x28 M1 не читає, M2 не тихий */
        PepMaxL(&gSysStateIrql, (LONG)irql);
        PepFailSafeSrc(FS_SYSSTATE, 0x100UL | Notification);
        InterlockedExchange(&gE1DiagNow, 1);           /* запис — таймером (з колбеку в переході живлення реєстр не чіпаємо) */
        return TRUE;

    case PEP_NOTIFY_PPM_QUERY_PERF_CAPABILITIES: {      /* 0x0B (PASSIVE) — одиниці = МГц, шкала єдина для всіх CPU */
        PPEP_PPM_QUERY_PERF_CAPABILITIES q = (PPEP_PPM_QUERY_PERF_CAPABILITIES)Data;
        ULONG top;
        if (q == NULL || cpu < 0 || gE2Adv != PEP_ADV_ON) return FALSE;
        top = gAdvTop[dom];
        /* 3.0.0.14 (§5.2): Highest = верхній ОГОЛОШЕНИЙ рядок (стеля; boost-рядки вище стелі не оголошуються), Nominal =
         * він же (не-boost), LowestNonlinear = 2-й рядок знизу, Lowest = LUT[0]. Усі чотири — серед станів 0x29. */
        q->HighestPerformance = PepAdvMhz(dom, top);
        q->NominalPerformance = PepAdvMhz(dom, top);
        q->LowestNonlinearPerformance = PepAdvMhz(dom, (top >= 1) ? 1UL : 0UL);
        q->LowestPerformance = PepAdvMhz(dom, 0);
        q->DomainId = dom;
        q->DomainMembers = gDomCpus[dom];
        PepStampOnce(&gTsPerfCaps);
        InterlockedOr(&gPerfCapsMask, 1L << cpu);
        return TRUE;
    }

    case PEP_NOTIFY_PPM_QUERY_FEEDBACK_COUNTERS: {      /* 0x09 (з ProcLibDeviceStart, до 0x0B) */
        PPEP_PPM_QUERY_FEEDBACK_COUNTERS q = (PPEP_PPM_QUERY_FEEDBACK_COUNTERS)Data;
        PEP_PROCESSOR_FEEDBACK_COUNTER fc;
        ULONG nom;
        /* 3.0.0.16: той самий perf, що в 0x01 (fxppm шле 0x09 лише при FeedbackCounterCount != 0). Буфер ядра:
         * Count (= наш FeedbackCounterCount) + Count*8 байт; після TRUE fxppm копіює рівно Count лічильників. */
        PepStampOnce(&gTsFbQry);
        if (q != NULL) InterlockedExchange(&gFbQryCntIn, (LONG)q->Count);
        if (q == NULL || cpu < 0 || gE2Adv != PEP_ADV_ON || gFailSafe != 0 || q->Count < 1) {
            InterlockedIncrement(&gFbQryRej);
            return FALSE;
        }
        nom = PepNomMhz(dom);
        RtlZeroMemory(&fc, sizeof(fc));
        fc.Affinitized = 0;
        fc.Type = PROCESSOR_FEEDBACK_TYPE_INSTANTANEOUS;
        fc.Counter = PROCESSOR_FEEDBACK_COUNTER_FREQUENCY;
        fc.DiscountIdle = 0;
        fc.Reserved = 0;
        fc.NominalRate = nom;                            /* != 0 (E0xE): PepMhzMonoOk гарантує Mhz[0] != 0 і зростання */
        q->Counters[0] = fc;
        q->Count = 1;
        InterlockedExchange(&gFbQryRate, (LONG)((dom << 24) | (nom & 0xFFFFFFUL)));
        InterlockedOr(&gFbQryMask, 1L << cpu);
        return TRUE;
    }

    /* 0x0A (PEP_NOTIFY_PPM_FEEDBACK_READ) обробляє PepFbRead ДО спільного прологу (3.0.0.17, З2) — сюди не доходить */

    case PEP_NOTIFY_PPM_QUERY_DOMAIN_INFO: {            /* 0x2A — DomainId не чіпаємо (вхід/вихід не задокументовано) */
        PPEP_PPM_QUERY_DOMAIN_INFO q = (PPEP_PPM_QUERY_DOMAIN_INFO)Data;
        /* 3.0.0.14: CoordinationType — за +0xB0 (dcvs_ctrl) біт0, прочитаним у DriverEntry: 1 (per-core) => HW_ALL, 0 =>
         * SW_ALL. Не прочитано => FALSE (необов'язкова нотифікація; ядро бере SW_ALL). Наш агрегатор — максимум голосів
         * ядер домену, тож коректний для обох типів. */
        if (q == NULL || cpu < 0 || gE2Adv != PEP_ADV_ON || !gCoordKnown) return FALSE;
        q->CoordinationType = gCoord[dom];
        q->IdleProcessorsDiscounted = FALSE;
        q->SchedulerDirectedTransitionsSupported = FALSE;
        q->AffinitizePerfSet = FALSE;
        q->WorstCaseTransitionLatency = 1000;            /* 100 нс => 100 мкс [здогад, §5.2: 50–100 мкс] */
        q->WorstCaseTransitionOverhead = 0;
        PepStampOnce(&gTsDomInfo);
        InterlockedOr(&gDomInfoMask, 1L << cpu);
        return TRUE;
    }

    case PEP_NOTIFY_PPM_QUERY_DISCRETE_PERF_STATES: {   /* 0x29 (PASSIVE) — States: буфер ядра, fastest -> slowest */
        PPEP_PPM_QUERY_DISCRETE_PERF_STATES q = (PPEP_PPM_QUERY_DISCRETE_PERF_STATES)Data;
        ULONG n, top;
        if (q == NULL || q->States == NULL || cpu < 0 || gE2Adv != PEP_ADV_ON) return FALSE;
        top = gAdvTop[dom];
        n = top + 1;                                     /* = DiscretePerformanceStateCount з 0x01 */
        InterlockedExchange(&gDiscCntIn, (LONG)q->Count);
        if (q->Count != n) InterlockedIncrement(&gDiscCntBad);
        if (q->Count < n) n = q->Count;
        for (i = 0; i < n; i++) {
            ULONG idx = top - i;                         /* k = 0 — найвищий */
            q->States[i].Performance = gDom[dom].Mhz[idx];
            q->States[i].Frequency = gDom[dom].Mhz[idx];
            q->States[i].Reserved[0] = q->States[i].Reserved[1] = q->States[i].Reserved[2] = q->States[i].Reserved[3] = 0;
        }
        if (q->Count > n) q->Count = n;                  /* заповнено лише n елементів */
        PepStampOnce(&gTsDisc);
        InterlockedOr(&gDiscMask, 1L << cpu);
        return TRUE;
    }

    case PEP_NOTIFY_PPM_PERF_CONSTRAINTS: {             /* 0x0C (PASSIVE): гарантовано = Nominal, без обмежень */
        PPEP_PPM_PERF_CONSTRAINTS q = (PPEP_PPM_PERF_CONSTRAINTS)Data;
        if (q == NULL || cpu < 0 || gE2Adv != PEP_ADV_ON) return FALSE;
        q->GuaranteedPerformanceLimit = PepAdvMhz(dom, gAdvTop[dom]);
        q->LimitReasons = 0;
        PepStampOnce(&gTsConstr);
        InterlockedOr(&gConstrMask, 1L << cpu);
        return TRUE;
    }

    case PEP_NOTIFY_PPM_PERF_SET: {                     /* 0x0D — Min/Max/Desired у МГц */
        PPEP_PPM_PERF_SET p = (PPEP_PPM_PERF_SET)Data;
        ULONG lo, hi, idx;
        InterlockedIncrement(&gPerfSetCnt);
        PepMaxL(&gPerfSetIrql, (LONG)irql);
        PepStampOnce(&gTsPerfSet);
        /* до gE2On: лише «прийнято» + останній запит у gCpuWant (PepRequestIdx), без запису EPSS (3.0.0.13) */
        if (gE2Adv != PEP_ADV_ON || gFailSafe != 0) return TRUE;  /* fail-safe: «зроблено», без запису */
        if (p == NULL || cpu < 0) {
            PepFailSafeSrc(FS_NOTIFY, 0x100UL | Notification);
            return TRUE;
        }
        InterlockedExchange(&gPerfLastDes, (LONG)p->DesiredPerformance);
        InterlockedExchange(&gPerfLastMin, (LONG)p->MinimumPerformance);
        InterlockedExchange(&gPerfLastMax, (LONG)p->MaximumPerformance);
        lo = PepIdxUp(dom, p->MinimumPerformance);
        hi = PepIdxDown(dom, p->MaximumPerformance);
        if (hi < lo) hi = lo;
        idx = (p->DesiredPerformance == 0) ? lo : PepIdxUp(dom, p->DesiredPerformance);
        if (idx < lo) idx = lo;
        if (idx > hi) idx = hi;
        PepRequestIdx((ULONG)cpu, idx);
        return TRUE;
    }

    case PEP_NOTIFY_PPM_PERF_SET_STATE: {               /* 0x2B — індекси нашого списку з 0x29 */
        PPEP_PPM_PERF_SET_STATE p = (PPEP_PPM_PERF_SET_STATE)Data;
        ULONG a, b, lo, hi, idx;
        InterlockedIncrement(&gPerfSetCnt);             /* З1: рахується так само, як 0x0D */
        PepMaxL(&gPerfSetIrql, (LONG)irql);
        PepStampOnce(&gTsPerfSetState);
        /* 3.0.0.14: PepDiscrete більше не вимикає 0x2B (дискретні стани оголошуються завжди) */
        if (gE2Adv != PEP_ADV_ON || gFailSafe != 0) return TRUE;
        if (p == NULL || cpu < 0) {
            PepFailSafeSrc(FS_NOTIFY, 0x100UL | Notification);
            return TRUE;
        }
        InterlockedExchange(&gPerfStateLast, (LONG)(((ULONG)p->MinimumPerformanceState << 16) |
                                                    ((ULONG)p->MaximumPerformanceState << 8) |
                                                    (ULONG)p->DesiredPerformanceState));
        if (p->DesiredPerformanceState == PEP_SET_STATE_AUTONOMOUS_MODE) return TRUE;   /* автономного режиму немає */
        a = PepIdxFromState(dom, p->MinimumPerformanceState);
        b = PepIdxFromState(dom, p->MaximumPerformanceState);
        lo = (a < b) ? a : b;
        hi = (a < b) ? b : a;
        idx = PepIdxFromState(dom, p->DesiredPerformanceState);
        if (idx < lo) idx = lo;
        if (idx > hi) idx = hi;
        PepRequestIdx((ULONG)cpu, idx);
        return TRUE;
    }

    /* 3.0.0.16 (рішення власника): 0x2C (EPP) і 0x2F (autonomous) більше НЕ обробляємо — default: FALSE + знімок
     * PepUnkNote. fxppm (InitPepPerfStates 0x140035350/0x140035378) передає 1-байтовий буфер, попередньо обнулений
     * (strb wzr), і при помилці лише не копіює його (tbnz w0,#31) — далі ланцюжок іде до перевірки H>=N>=LNL>=L і 0x29. */

    default:
        /* Відомі запити, яких не підтримуємо (0x0E/0x1F/0x20 parking, 0x10..0x1E platform/coordinated idle, 0x23/0x24
         * LPI states, 0x2C EPP і 0x2F autonomous (з 3.0.0.16), 0x30, 0x32/0x33 WPS ...) — FALSE = «не обробляю».
         * ID поза відомою таблицею (>= 0x40) — критичне невідоме => fail-safe.
         * 3.0.0.15: ID >= 0x2C — лише знімок для логу (§10.15); відповідь і fail-safe як у 3.0.0.14. */
        if (Notification >= PEP_UNK_MIN_ID) PepUnkNote(Notification, cpu, (BOOLEAN)(Handle == NULL), Data, irql);
        if (Notification >= PEP_NCNT) PepFailSafeSrc(FS_NOTIFY, 0x100UL | (Notification & 0xFFUL));
        return FALSE;
    }
}

/* ------------------------------------------------------------------ DPM-колбек */

#include "pipapep_se6.h"   /* 3.0.0.19: сервіс UART SE6 (\_SB.UAR7) */
#include "pipapep_qc.h"    /* 3.0.0.22: інтерфейси Qualcomm PEP, WLAN_EN, логи PCIe0, Uar7_Ring, ProdProfile */
#include "pipapep_rpmh.h"  /* 3.0.0.25: модуль 1 -- cmd-db (лише читання), RpmhMode=0 => вимкнено */
#include "pipapep_tscap.h" /* 3.0.0.26: TSENS-кап, TsCapMode=0 => як .22 */
#include "pipapep_epss.h"  /* 3.0.0.27: EPSS напряму, EpssMode=0 => як .26 */
#include "pipapep_adsp.h"  /* 3.0.0.28: ADSP rails (QMP load_state, голоси LCX/LMX, pepif v2), AdspMode=0 => як .27 */
#include "pipapep_bcm.h"   /* 3.0.0.33: DDR/BCM, BcmMode=0 => як .32 */
#include "pipapep_sst.h"   /* 3.0.0.34: сон M1/M2, SlpStats=SlpQuiet=0 => як .33 */

_Use_decl_annotations_

BOOLEAN PepDpmNotify(ULONG Notification, PVOID Data)
{
    KIRQL irql = KeGetCurrentIrql();
    PEP_DEV *d;
    ULONG i;

    if (Notification < PEP_NCNT) {
        InterlockedIncrement(&gCnt[Notification]);
    } else {
        InterlockedIncrement(&gCntHigh);
        InterlockedExchange(&gLastHighId, (LONG)Notification);
    }
    PepMaxL(&gMaxIrql, (LONG)irql);
    PepTouch();

    if (Data == NULL) {
        InterlockedIncrement(&gNullData);
        return FALSE;
    }

    switch (Notification) {

    case PEP_DPM_PREPARE_DEVICE: {
        PPEP_PREPARE_DEVICE p = (PPEP_PREPARE_DEVICE)Data;
        BOOLEAN ours;
        if (PepIsUar7(p->DeviceId)) {                    /* 3.0.0.19: лише Se6Enable=1 (gSe6On) */
            PepMaxL(&gSe6MaxIrql, (LONG)irql);
            InterlockedIncrement(&gSe6PrepN);
            ours = (gSe6On != 0);
            PepNoteId(L'P', p->DeviceId, ours);
            if (ours) {
                InterlockedExchange(&gSe6PrepAcc, 1);
                Se6Prepare();
            } else {
                InterlockedIncrement(&gSe6PrepRej);
            }
            Se6Ring(SE6_EV_PREPARE, ours ? 1UL : 0UL, (ULONG)gSe6PrepRate, (ULONG)gSe6PrepN);   /* 3.0.0.21 */
            p->DeviceAccepted = ours;
            return TRUE;
        }
        ours = PepIdAllowed(p->DeviceId) || PepCpuWanted(p->DeviceId);
        PepNoteId(L'P', p->DeviceId, ours);
        InterlockedIncrement(ours ? &gPrepAcc : &gPrepRej);
        p->DeviceAccepted = ours;
        return TRUE;
    }

    case PEP_DPM_ABANDON_DEVICE: {
        PPEP_ABANDON_DEVICE p = (PPEP_ABANDON_DEVICE)Data;
        BOOLEAN ours = PepIsUar7(p->DeviceId) ? (gSe6PrepAcc != 0)
                                              : (PepIdAllowed(p->DeviceId) || PepCpuWanted(p->DeviceId));
        if (ours) PepNoteId(L'A', p->DeviceId, TRUE);
        if (PepIsUar7(p->DeviceId)) Se6Ring(SE6_EV_ABANDON, ours ? 1UL : 0UL, 0, 0);   /* 3.0.0.21 */
        p->DeviceAccepted = ours;
        return TRUE;
    }

    case PEP_DPM_REGISTER_DEVICE: {
        PPEP_REGISTER_DEVICE r = (PPEP_REGISTER_DEVICE)Data;
        LONG cpu = PepCpuWanted(r->DeviceId) ? PepCpuFromId(r->DeviceId) : -1;
        BOOLEAN uart = PepIsUar7(r->DeviceId);
        BOOLEAN ours = uart ? (gSe6PrepAcc != 0) : ((cpu >= 0) || PepIdAllowed(r->DeviceId));

        PepNoteId(L'R', r->DeviceId, ours);
        if (!ours) {
            if (gSlp0.On) Slp0NoteReg(r, uart ? SLP0_R_UART : (PepCpuFromId(r->DeviceId) >= 0) ? SLP0_R_CPU : SLP0_R_LIST, SLP0_NO_SLOT);
            InterlockedIncrement(&gDevRej);
            if (PepCpuFromId(r->DeviceId) >= 0) InterlockedIncrement(&gCpuRej);
            r->DeviceAccepted = PepDeviceNotAccepted;
            return TRUE;
        }
        d = NULL;
        for (i = 0; i < PEP_MAX_DEV; i++) {
            if (InterlockedCompareExchange(&gDev[i].InUse, 1, 0) == 0) {
                d = &gDev[i];
                break;
            }
        }
        if (d == NULL) {
            if (gSlp0.On) Slp0NoteReg(r, SLP0_R_SLOT, SLP0_NO_SLOT);
            InterlockedIncrement(&gNoSlot);
            r->DeviceAccepted = PepDeviceNotAccepted;
            return TRUE;
        }
        d->KernelHandle = r->KernelHandle;
        d->Kind = uart ? (UCHAR)PEP_KIND_UART_SE6 : (UCHAR)0;
        if (uart) cpu = -1;
        d->IsCpu = (cpu >= 0);
        d->Cpu = (cpu >= 0) ? (ULONG)cpu : 0;
        d->ComponentCount = 0;
        d->PerfSetCount = 0;
        for (i = 0; i < PEP_MAX_SETS; i++) {
            d->PerfStateCount[i] = 0;
            d->PerfCur[i] = 0;
        }
        if (r->Register != NULL) {
            d->ComponentCount = r->Register->ComponentCount;
            if (uart) {                                  /* 3.0.0.19: лічильники UCP0 не чіпаємо (очікуємо 2 компоненти) */
                InterlockedExchange(&gSe6RegComp, (LONG)r->Register->ComponentCount);
                if (r->Register->ComponentCount >= 1 && r->Register->Components[0] != NULL) {
                    InterlockedExchange(&gSe6RegFStates, (LONG)r->Register->Components[0]->IdleStateCount);
                }
            } else if (d->IsCpu) {
                InterlockedExchange(&gCpuRegComp, (LONG)r->Register->ComponentCount);
            } else {
                InterlockedExchange(&gRegComp, (LONG)r->Register->ComponentCount);
                InterlockedExchange(&gRegFlags, (LONG)r->Register->Flags);
                if (r->Register->ComponentCount >= 1 && r->Register->Components[0] != NULL) {
                    InterlockedExchange(&gRegFStates, (LONG)r->Register->Components[0]->IdleStateCount);
                }
            }
        }
        if (d->IsCpu) {
            if ((InterlockedOr(&gCpuMask, 1L << d->Cpu) & (1L << d->Cpu)) != 0) InterlockedIncrement(&gCpuDup);
        }
        r->DeviceHandle = (PEPHANDLE)d;
        r->DeviceAccepted = PepDeviceAccepted;
        InterlockedIncrement(&gDevAcc);
        if (gSlp0.On) Slp0NoteReg(r, SLP0_R_ACC, (ULONG)(d - &gDev[0]));
        if (uart) Se6Ring(SE6_EV_REGISTER, (ULONG)gSe6RegComp, (ULONG)gSe6RegFStates, 0);   /* 3.0.0.21 */
        return TRUE;
    }

    case PEP_DPM_UNREGISTER_DEVICE: {
        PPEP_UNREGISTER_DEVICE u = (PPEP_UNREGISTER_DEVICE)Data;
        d = PepDevFromHandle(u->DeviceHandle);
        if (d == NULL) return FALSE;
        if (d->IsCpu) PepFailSafeSrc(FS_UNREG, 0x200UL | Notification);
        d->KernelHandle = NULL;
        InterlockedExchange(&d->InUse, 0);
        return TRUE;
    }

    case PEP_DPM_DEVICE_POWER_STATE: {
        PPEP_DEVICE_POWER_STATE s = (PPEP_DEVICE_POWER_STATE)Data;
        d = PepDevFromHandle(s->DeviceHandle);
        if (d == NULL) return FALSE;
        if (gSlp0.On) Slp0DevD(&gSlp0, (ULONG)(d - &gDev[0]), (ULONG)s->PowerState);
        if (d->Kind == PEP_KIND_UART_SE6) {
            InterlockedExchange(&gSe6DState, (LONG)s->PowerState);   /* лише лог; піни лишаються qup6 */
            Se6Ring(SE6_EV_DSTATE, (ULONG)s->PowerState, s->Complete ? 1UL : 0UL, s->SystemTransition ? 1UL : 0UL);
        } else if (!d->IsCpu) {
            InterlockedExchange(&gDState, (LONG)s->PowerState);
            InterlockedExchange(&gDStateCpl, (LONG)s->Complete);
        }
        return TRUE;
    }

    case PEP_DPM_NOTIFY_COMPONENT_IDLE_STATE: {
        PPEP_NOTIFY_COMPONENT_IDLE_STATE n = (PPEP_NOTIFY_COMPONENT_IDLE_STATE)Data;
        d = PepDevFromHandle(n->DeviceHandle);
        if (d == NULL) return FALSE;
        if (gSlp0.On) Slp0DevIdle(&gSlp0, (ULONG)(d - &gDev[0]), n->IdleState);
        if (d->Kind == PEP_KIND_UART_SE6) {
            PepMaxL(&gSe6MaxIrql, (LONG)irql);
            Se6IdleState(n->Component, n->IdleState, n->DriverNotified);
        } else if (!d->IsCpu) {
            InterlockedExchange(&gIdleLast, (LONG)(((n->DriverNotified ? 1UL : 0UL) << 31) |
                                                   ((n->Component & 0x7FFFUL) << 16) | (n->IdleState & 0xFFFFUL)));
        }
        n->Completed = TRUE;
        return TRUE;
    }

    case PEP_DPM_DEVICE_STARTED:
        return (PepDevFromHandle(((PPEP_DEVICE_STARTED)Data)->DeviceHandle) != NULL);

    case PEP_DPM_REGISTER_DEBUGGER:
        return (PepDevFromHandle(((PPEP_REGISTER_DEBUGGER)Data)->DeviceHandle) != NULL);

    case PEP_DPM_WORK: {
        PPEP_WORK w = (PPEP_WORK)Data;
        w->NeedWork = FALSE;
        return TRUE;
    }

    case PEP_DPM_POWER_CONTROL_REQUEST: {
        PPEP_POWER_CONTROL_REQUEST c = (PPEP_POWER_CONTROL_REQUEST)Data;
        d = PepDevFromHandle(c->DeviceHandle);
        if (d == NULL) return FALSE;
        if (d->Kind == PEP_KIND_UART_SE6) {              /* 3.0.0.19: qcuart8180 {3404daac-...} */
            PepMaxL(&gSe6MaxIrql, (LONG)irql);
            Se6PowerControl(c);
            return TRUE;
        }
        InterlockedIncrement(&gPwrCtl);
        if (c->PowerControlCode != NULL) InterlockedExchange(&gPwrCtlGuid, (LONG)c->PowerControlCode->Data1);
        c->BytesReturned = 0;
        c->Status = STATUS_NOT_SUPPORTED;
        return TRUE;
    }

    case PEP_DPM_POWER_CONTROL_COMPLETE:
    case PEP_DPM_SYSTEM_LATENCY_UPDATE:
        return TRUE;

    case PEP_DPM_LOW_POWER_EPOCH_LEGACY:                /* 0x18; 3.0.0.32: окремо лише для M0 (відповідь — TRUE, як .31) */
        if (gSlp0.On) Slp0Epoch(&gSlp0, (ULONG)*(const volatile UCHAR *)Data, (slp_q)KeQueryInterruptTime());
        if (gBcm.On && Data != NULL) BcmGlbEpoch(&gBcm, (ULONG)*(const volatile UCHAR *)Data);   /* 3.0.0.33: екран вимкнено => floor */
        if (gSlg.On && Data != NULL) SlgEpoch(&gSlg, (ULONG)*(const volatile UCHAR *)Data);      /* 3.0.0.34: лише прапорці */
        return TRUE;

    case PEP_DPM_REGISTER_COMPONENT_PERF_STATES: {
        PPEP_REGISTER_COMPONENT_PERF_STATES r = (PPEP_REGISTER_COMPONENT_PERF_STATES)Data;
        PPEP_COMPONENT_PERF_INFO info = r->PerfStateInfo;
        d = PepDevFromHandle(r->DeviceHandle);
        if (d == NULL) return FALSE;
        InterlockedIncrement(&gPerfReg);
        if (info != NULL) {
            ULONG sets = info->SetCount;
            InterlockedIncrement(&gPerfRegDrv);
            InterlockedExchange(&gPerfSets, (LONG)sets);
            if (sets > PEP_MAX_SETS) sets = PEP_MAX_SETS;
            for (i = 0; i < sets; i++) {
                const PEP_COMPONENT_PERF_SET *ps = &info->PerfStateSets[i];
                d->PerfStateCount[i] = (ps->Type == PepPerfStateTypeDiscrete) ? ps->Discrete.Count : 0;
                d->PerfCur[i] = 0;
                if (i == 0) {
                    InterlockedExchange(&gPerfStates0, (LONG)d->PerfStateCount[0]);
                    InterlockedExchange(&gPerfUnitType0, (LONG)(((ULONG)ps->Unit << 8) | (ULONG)ps->Type));
                }
            }
            d->PerfSetCount = sets;
        }
        return TRUE;
    }

    case PEP_DPM_REQUEST_COMPONENT_PERF_STATE: {
        PPEP_REQUEST_COMPONENT_PERF_STATE q = (PPEP_REQUEST_COMPONENT_PERF_STATE)Data;
        d = PepDevFromHandle(q->DeviceHandle);
        if (d == NULL) return FALSE;
        InterlockedIncrement(&gPerfReq);
        if (q->PerfRequests != NULL) {
            ULONG n = (q->PerfRequestsCount > PEP_MAX_SETS) ? PEP_MAX_SETS : q->PerfRequestsCount;
            for (i = 0; i < n; i++) {
                ULONG set = q->PerfRequests[i].Set;
                if (set < PEP_MAX_SETS) d->PerfCur[set] = q->PerfRequests[i].StateIndex;
                InterlockedExchange(&gPerfReqLast, (LONG)(((set & 0xFFFFUL) << 16) |
                                                          (q->PerfRequests[i].StateIndex & 0xFFFFUL)));
            }
        }
        q->Succeeded = TRUE;
        q->Completed = TRUE;
        return TRUE;
    }

    case PEP_DPM_QUERY_CURRENT_COMPONENT_PERF_STATE: {
        PPEP_QUERY_CURRENT_COMPONENT_PERF_STATE q = (PPEP_QUERY_CURRENT_COMPONENT_PERF_STATE)Data;
        d = PepDevFromHandle(q->DeviceHandle);
        if (d == NULL) return FALSE;
        InterlockedIncrement(&gPerfQry);
        q->StateValue = (q->Set < PEP_MAX_SETS) ? (ULONGLONG)d->PerfCur[q->Set] : 0;
        return TRUE;
    }

    case PEP_DPM_QUERY_COMPONENT_PERF_CAPABILTIES: {
        PPEP_QUERY_COMPONENT_PERF_CAPABILITIES q = (PPEP_QUERY_COMPONENT_PERF_CAPABILITIES)Data;
        d = PepDevFromHandle(q->DeviceHandle);
        if (d == NULL) return FALSE;
        InterlockedIncrement(&gPerfQry);
        q->SetCount = PepSetCount(d);
        return TRUE;
    }

    case PEP_DPM_QUERY_COMPONENT_PERF_SET: {
        PPEP_QUERY_COMPONENT_PERF_SET q = (PPEP_QUERY_COMPONENT_PERF_SET)Data;
        d = PepDevFromHandle(q->DeviceHandle);
        if (d == NULL || q->Set >= PepSetCount(d)) return FALSE;
        InterlockedIncrement(&gPerfQry);
        q->Unit = PepPerfStateUnitOther;
        q->Type = PepPerfStateTypeDiscrete;
        q->Discrete.Count = PepStateCount(d, q->Set);
        return TRUE;
    }

    case PEP_DPM_QUERY_COMPONENT_PERF_SET_NAME: {
        static const WCHAR name[] = L"PIPA P-STATE";
        PPEP_QUERY_COMPONENT_PERF_SET_NAME q = (PPEP_QUERY_COMPONENT_PERF_SET_NAME)Data;
        d = PepDevFromHandle(q->DeviceHandle);
        if (d == NULL || q->Set >= PepSetCount(d)) return FALSE;
        InterlockedIncrement(&gPerfQry);
        if (q->Name == NULL) {
            q->NameSize = (USHORT)sizeof(name);
            return TRUE;
        }
        if (q->NameSize < sizeof(name)) return FALSE;
        for (i = 0; i < ARRAYSIZE(name); i++) q->Name[i] = name[i];
        return TRUE;
    }

    case PEP_DPM_QUERY_COMPONENT_PERF_STATES: {
        PPEP_QUERY_COMPONENT_PERF_STATES q = (PPEP_QUERY_COMPONENT_PERF_STATES)Data;
        ULONG n;
        d = PepDevFromHandle(q->DeviceHandle);
        if (d == NULL || q->Set >= PepSetCount(d) || q->States == NULL) return FALSE;
        InterlockedIncrement(&gPerfQry);
        n = PepStateCount(d, q->Set);
        for (i = 0; i < n; i++) {
            q->States[i].Value = i;
            q->States[i].Context = NULL;
        }
        return TRUE;
    }

    case PEP_DPM_REGISTER_CRASHDUMP_DEVICE:
    case PEP_DPM_DEVICE_IDLE_CONSTRAINTS:
    case PEP_DPM_COMPONENT_IDLE_CONSTRAINTS:
    case PEP_DPM_QUERY_DEBUGGER_TRANSITION_REQUIREMENTS:
    case PEP_DPM_QUERY_SOC_SUBSYSTEM_COUNT:
    case PEP_DPM_QUERY_SOC_SUBSYSTEM:
    case PEP_DPM_RESET_SOC_SUBSYSTEM_ACCOUNTING:
    case PEP_DPM_QUERY_SOC_SUBSYSTEM_BLOCKING_TIME:
    case PEP_DPM_QUERY_SOC_SUBSYSTEM_METADATA:
    default:
        return FALSE;
    }
}

/* ------------------------------------------------------------------ читання заліза (PASSIVE) */

/* R1: +0x0, +0x20, +0x320, +0xb0 (і +0x320+4i у per-core). Домен з enable=0 далі не читаємо. */
static VOID PepReadR1(_In_ ULONG Dom)
{
    PEP_DOM *D = &gDom[Dom];
    if (D->Ro == NULL || !D->Enabled) return;
    D->State = PepRd(D->Ro, EPSS_STATE);
    D->Perf = PepRd(D->Ro, EPSS_PERF);
}

/* TSENS: один датчик з повторами, поки valid=0 (у Linux — до 20 мс; valid = 0 лише ~6 тактів AHB). */
static BOOLEAN PepTsRead(_In_ ULONG Ts, _In_ ULONG Sensor, _Out_ PLONG DeciC)
{
    ULONG raw = 0, k;
    LONG t;

    *DeciC = 0;
    if (gTs[Ts] == NULL || Sensor >= TSENS_SENSORS) return FALSE;
    for (k = 0; k < TSENS_TRIES; k++) {
        raw = PepRd(gTs[Ts], TSENS_STATUS + 4 * Sensor);
        if ((raw & TSENS_VALID) != 0) break;
        KeStallExecutionProcessor(1);
    }
    gTsRaw[Ts][Sensor] = raw;
    if ((raw & TSENS_VALID) == 0) return FALSE;
    t = (LONG)(raw & 0xFFFUL);
    if ((t & 0x800) != 0) t -= 0x1000;
    *DeciC = t;
    return (t >= TSENS_T_MIN && t <= TSENS_T_MAX);
}

/* Читає всі датчики (лог). MaxOld — максимум старих 5 (gTsSel), MaxDec — максимум датчиків рішення: старі 5 + при Ext
 * усі TSENS0 1..15 (3.0.0.18). FALSE (=> FS_TSENS після 3 поспіль) — лише якщо не читається хоч один із СТАРИХ 5:
 * невалідний додатковий датчик пропускається (Pep_TsXBad++), семантика fail-safe не змінюється. */
static BOOLEAN PepTsSample(_Out_ PLONG MaxOld, _Out_ PLONG MaxDec, _In_ BOOLEAN Ext)
{
    ULONG ts, n, k;
    LONG t, mx = (LONG)0x80000000, md = (LONG)0x80000000;
    LONG dm[EPSS_DOMAINS] = { (LONG)0x80000000, (LONG)0x80000000, (LONG)0x80000000 };
    BOOLEAN ok = TRUE;

    for (ts = 0; ts < TSENS_COUNT; ts++) {
        if (gTs[ts] == NULL) continue;
        for (n = 0; n < TSENS_SENSORS; n++) {
            BOOLEAN sel = FALSE, ext;
            BOOLEAN good;
            if (ts == 0) {
                for (k = 0; k < ARRAYSIZE(gTsSel); k++) sel = sel || (gTsSel[k] == n);
            }
            ext = (ts == 0 && Ext && !sel && n >= PEP_TS_EXT_FIRST && n <= PEP_TS_EXT_LAST);
            if (!sel && !ext) {
                gTsRaw[ts][n] = PepRd(gTs[ts], TSENS_STATUS + 4 * n);   /* лише лог, без повторів */
                continue;
            }
            good = PepTsRead(ts, n, &t);
            if (!good) {
                if (sel) {
                    ok = FALSE;
                    InterlockedExchange(&gTsBadSensor, (LONG)n);
                } else {
                    InterlockedIncrement(&gTsXBad);
                }
                continue;
            }
            if (sel && t > mx) mx = t;
            if (t > md) md = t;
            if (ts == 0 && gTsDomOf[n] < EPSS_DOMAINS && t > dm[gTsDomOf[n]]) dm[gTsDomOf[n]] = t;
        }
    }
    if (gTs[0] == NULL) ok = FALSE;
    *MaxOld = mx;
    *MaxDec = md;
    if (ok) {
        for (k = 0; k < EPSS_DOMAINS; k++) InterlockedExchange(&gTsDom[k], dm[k]);
    }
    return ok;
}

/* 3.0.0.18: опублікувати стелю домену (PepDomCap/PepApplyDomain читають D->Cap) + облік CapMin/CapDn/CapUp. */
static VOID PepThrPublish(_In_ ULONG Dom, _In_ LONG Cap)
{
    LONG old = gDom[Dom].Cap;

    if (Cap < 0 || Cap > PEP_NO_CAP) Cap = PEP_NO_CAP;
    if (Cap != old) {
        if (Cap < old) gCapDn[Dom]++; else gCapUp[Dom]++;      /* PEP_NO_CAP (0xFF) — більший за будь-який індекс */
    }
    if (Cap != PEP_NO_CAP && (ULONG)Cap < gCapMin[Dom]) gCapMin[Dom] = (ULONG)Cap;
    InterlockedExchange(&gDom[Dom].Cap, Cap);
}

/* 3.0.0.18: подія в кільце Pep_ThrRing (лише таймер; PepFlush з D0Exit може прочитати запис наполовину — це лише лог). */
static VOID PepRingAdd(_In_ LONG T, _In_ ULONG Reason, _In_ LONG St)
{
    PEP_RING_REC *r = &gRing[gRingPos % PEP_RING_N];
    ULONG d;

    r->UpS = PepNowMs() / 1000UL;
    r->T = (SHORT)((T < TSENS_T_MIN) ? TSENS_T_MIN : (T > TSENS_T_MAX) ? TSENS_T_MAX : T);
    for (d = 0; d < EPSS_DOMAINS; d++) r->Cap[d] = (UCHAR)((ULONG)gDom[d].Cap & 0xFFUL);
    r->Reason = (UCHAR)Reason;
    r->Rsv = (USHORT)((ULONG)St & 0xFFUL);
    gRingPos++;
}

/* PepThrMode=0: поведінка до 3.0.0.18 (ідемпотентна; кілька викликів за тік — без змін). */
static VOID PepThrLegacy(_In_ LONG T)
{
    LONG st, prev = gThrState;
    ULONG d;

    st = (T > (LONG)gTempHard) ? 2 : (T > (LONG)gTempSoft) ? 1 : 0;
    if (st > prev) InterlockedIncrement(st == 2 ? &gThrHardCnt : &gThrSoftCnt);
    InterlockedExchange(&gThrState, st);
    for (d = 0; d < EPSS_DOMAINS; d++) {
        LONG cap = (st == 2) ? 0 : (st == 1) ? (LONG)gDom[d].SoftIdx : PEP_NO_CAP;
        PepThrPublish(d, cap);
    }
    if (st != prev) PepRingAdd(T, PEPTHR_R_LEG, st);
}

/* PepThrMode=1: один крок pepthr.h за тік. */
static VOID PepThrTick(_In_ LONG T)
{
    PEPTHR_CFG c;
    int last[PEPTHR_DOMS];
    UCHAR latch0 = gThr.Latch;
    ULONG d, reason;
    BOOLEAN any = FALSE;
    LONG st;

    c.Soft = (int)gTempSoft;
    c.Mid = (int)gTempMid;
    c.High = (int)gTempHigh;
    c.Hard = (int)gTempHard;
    c.Hyst = (int)gTempHyst;
    c.HoldS = gThrHoldS;
    c.UpS = gThrUpS;
    for (d = 0; d < EPSS_DOMAINS; d++) {
        ULONG mx = gDom[d].MaxIdx;                             /* <= Rows-1 < EPSS_ROWS_MAX */
        ULONG fl = gThrFloorPar[d];
        LONG li = gDom[d].LastIdx;
        if (mx >= EPSS_ROWS_MAX) mx = EPSS_ROWS_MAX - 1;
        if (fl > mx) fl = mx;
        c.MaxIdx[d] = (UCHAR)mx;
        c.Floor[d] = (UCHAR)fl;
        last[d] = (li < 0) ? -1 : (int)li;
    }
    reason = PepThrStep(&c, &gThr, (int)T, gTick, last);
    if (gThr.Latch != 0 && latch0 == 0) InterlockedIncrement(&gThrHardCnt);
    if (T > (LONG)gTempSoft && !gThrAbove) InterlockedIncrement(&gThrSoftCnt);
    gThrAbove = (T > (LONG)gTempSoft);
    for (d = 0; d < EPSS_DOMAINS; d++) {
        UCHAR nc = gThr.Cap[d];
        PepThrPublish(d, (nc == PEPTHR_NOCAP) ? PEP_NO_CAP : (LONG)nc);
        if (nc != PEPTHR_NOCAP) any = TRUE;
    }
    st = (gThr.Latch != 0) ? 2 : (T > (LONG)gTempSoft) ? 1 : any ? 3 : 0;
    InterlockedExchange(&gThrState, st);
    if (reason != PEPTHR_R_NONE) PepRingAdd(T, reason, st);
}

/* Тепловий крок (PASSIVE, таймер 1 с; також з PepDeferredInit і PepE2Init у тому самому тіку таймера). */
static VOID PepThermal(VOID)
{
    LONG t = 0, told = 0;
    ULONG d;
    BOOLEAN first;

    if ((gModeEff & PM_R2) == 0) return;
    if (!PepTsSample(&told, &t, (BOOLEAN)(gThrMode == 1 && gTsSet == 1))) {
        InterlockedIncrement(&gTsBad);
        /* R2: лише лог. E2: fail-safe після TSENS_BAD_RUN поспіль (стеля між ними — стара; > 5 с => SoftIdx). */
        if (InterlockedIncrement(&gTsBadRun) >= TSENS_BAD_RUN && gE2On != 0) PepFailSafe(FS_TSENS);
        return;
    }
    InterlockedExchange(&gTsBadRun, 0);
    InterlockedExchange(&gTlast, t);
    InterlockedExchange(&gTlastOld, told);
    PepMaxL(&gTmaxDC, t);
    gThermOkTime = (LONG64)KeQueryInterruptTime();
    if (gThrAccTick != gTick) {                                /* облік смуг — раз на тік */
        gThrAccTick = gTick;
        gThrTBand[PepThrBand((int)t)]++;
    }

    if (gE2On == 0) return;
    first = (gThrStepTick != gTick);
    gThrStepTick = gTick;
    if (gThrMode == 0) {
        PepThrLegacy(t);
    } else if (first) {
        PepThrTick(t);
    }
    if (first) {
        BOOLEAN capped = FALSE;
        for (d = 0; d < EPSS_DOMAINS; d++) capped = capped || (gDom[d].Cap != PEP_NO_CAP);
        if (capped) gThrCapS++;
        if (gThrState == 2) gThrHardS++;
    }
}

/* LMh: остання пара (+0x320, +0x20 L) і розходження з LUT[+0x320].L (потрібні R1 і LUT). */
static VOID PepLmh(VOID)
{
    ULONG d;

    if ((gModeEff & PM_R1) == 0) return;
    for (d = 0; d < EPSS_DOMAINS; d++) {
        PEP_DOM *D = &gDom[d];
        ULONG req, l;
        if (D->Ro == NULL || !D->Enabled) continue;
        PepReadR1(d);
        req = D->Perf;
        l = D->State & 0xFFUL;
        InterlockedExchange(&D->LmhReq, (LONG)req);
        InterlockedExchange(&D->LmhL, (LONG)l);
        /* 3.0.0.18: секунд на РЕАЛЬНОМУ рядку LUT — найбільший i з L[i] <= L після LMh (очікувана таблиця). Біти 15:8
         * +0x20 (на 3.0.0.16: D0 idx 13 при L=79 = рядок 14) лише порівнюємо — Pep_D*_ResIdxMis. */
        if (D->Rows > 0 && D->Rows <= EPSS_ROWS_MAX && l >= EPSS_L_MIN) {
            ULONG ri = D->Rows - 1;
            while (ri > 0 && D->L[ri] > l) ri--;
            gResS[d][ri]++;
            if (((D->State >> 8) & 0xFFUL) != ri) gResMis[d]++;
        }
        if (D->LutMatch && req < D->Rows && D->Src[req] != 0 && l < D->L[req]) {
            InterlockedIncrement(&gLmhDiffCnt);
            PepMaxL(&gLmhMaxDiff, (LONG)(D->L[req] - l));
        }
    }
}

/* ------------------------------------------------------------------ ініціалізація заліза (INIT, PASSIVE) */

/* ------------------------------------------------------------------ запобіжник: реєстр Parameters (PASSIVE) */

/* Записати значення в Services\pipapep\Parameters і одразу ZwFlushKey (до самої дії).
 * AllowPend (3.0.0.11, К-2): лише TRUE дозволяє «відкладений» запис (див. нижче). Такі виклики (обидва в DriverEntry):
 * Attempt E1 (PepStageBeginEx(PM_E1, TRUE)) і з 3.0.0.13 E2_Arm=2 у бут з Arm=1 (PepArmEntry; частоту стримує бар'єр
 * gArmDurable). Усі інші, зокрема TryIdx/OkIdx/Attempt-Done E2/ArmOk, — fail-closed на будь-яку помилку. */
static NTSTATUS PepParamPutEx(_In_ PCWSTR Name, _In_ ULONG Type, _In_reads_bytes_(Len) const VOID *Buf, _In_ ULONG Len,
                              _In_ BOOLEAN AllowPend)
{
    WDFKEY key;
    UNICODE_STRING n;
    NTSTATUS st;

    st = WdfDriverOpenParametersRegistryKey(WdfGetDriver(), KEY_READ | KEY_WRITE, WDF_NO_OBJECT_ATTRIBUTES, &key);
    if (NT_SUCCESS(st)) {
        RtlInitUnicodeString(&n, Name);
        st = WdfRegistryAssignValue(key, &n, Type, Len, (PVOID)Buf);
        if (NT_SUCCESS(st)) {
            st = ZwFlushKey(WdfRegistryWdmGetHandle(key));
            /* 3.0.0.10: до ініціалізації реєстру (smss) вулик ще не прив'язаний до файлу, ZwFlushKey дає
             * STATUS_REGISTRY_IO_FAILED, хоча значення у вулику в пам'яті вже є (на залізі 3.0.0.8 його потім
             * скинув ранній flush). Лише з AllowPend, лише в DriverEntry і лише цей код => «відкладено»: етап не
             * вимикаємо, таймер дофлашить. Інакше (будь-яка помилка без AllowPend, інший код, поза DriverEntry) =>
             * fail-closed. */
            if (st == STATUS_REGISTRY_IO_FAILED && gInEntry && AllowPend) {
                InterlockedIncrement(&gStageWrPend);
                gStageWrPendSt = st;
                st = STATUS_SUCCESS;
            }
        }
        WdfRegistryClose(key);
    }
    if (gInEntry) gEarlyFlush = TRUE;                        /* К-1: до smss flush міг не дійти — таймер повторить */
    if (!NT_SUCCESS(st)) {
        InterlockedIncrement(&gStageWrErr);
        InterlockedExchange(&gStageWrLast, (LONG)st);
    }
    PepTouch();
    return st;
}

/* Лише ZwFlushKey на Parameters (таймер, до PepDelayS, після записів у DriverEntry). */
static NTSTATUS PepParamFlush(VOID)
{
    WDFKEY key;
    NTSTATUS st;

    st = WdfDriverOpenParametersRegistryKey(WdfGetDriver(), KEY_READ | KEY_WRITE, WDF_NO_OBJECT_ATTRIBUTES, &key);
    if (NT_SUCCESS(st)) {
        st = ZwFlushKey(WdfRegistryWdmGetHandle(key));
        WdfRegistryClose(key);
    }
    return st;
}

/* Без відкладення: будь-яка помилка (і REGISTRY_IO_FAILED у DriverEntry) => помилка. */
static NTSTATUS PepParamPut(_In_ PCWSTR Name, _In_ ULONG Type, _In_reads_bytes_(Len) const VOID *Buf, _In_ ULONG Len)
{
    return PepParamPutEx(Name, Type, Buf, Len, FALSE);
}

static NTSTATUS PepParamPutU(_In_ PCWSTR Name, _In_ ULONG V)
{
    return PepParamPut(Name, REG_DWORD, &V, sizeof(V));
}

/* Перед першим небезпечним кроком етапу. FALSE => етап вимкнено (Attempt не вдалось записати — без захисту не робимо).
 * AllowPend — лише для Attempt E1 у DriverEntry (§10.9); R1/R2/E2 — завжди FALSE. */
static BOOLEAN PepStageBeginEx(_In_ ULONG Bit, _In_ BOOLEAN AllowPend)
{
    ULONG v;

    if ((gModeEff & Bit) == 0) return FALSE;
    if ((gStageDone & Bit) != 0) return TRUE;               /* уже Done: Attempt повторно не пишемо */
    v = gStageAttempt | Bit;
    if (!NT_SUCCESS(PepParamPutEx(L"Stage_Attempt", REG_DWORD, &v, sizeof(v), AllowPend))) {
        gModeEff &= ~Bit;
        gSkipMask |= Bit;
        gSkipReason |= Bit << 16;
        InterlockedExchange(&gFlushNow, 1);
        return FALSE;
    }
    gStageAttempt = v;
    return TRUE;
}

static BOOLEAN PepStageBegin(_In_ ULONG Bit)
{
    return PepStageBeginEx(Bit, FALSE);
}

static VOID PepStageEnd(_In_ ULONG Bit)
{
    ULONG v;

    if ((gStageDone & Bit) != 0) return;
    v = gStageDone | Bit;
    if (NT_SUCCESS(PepParamPut(L"Stage_Done", REG_DWORD, &v, sizeof(v)))) gStageDone = v;
}

/* Старт (DriverEntry, до будь-якого MMIO/PoFx): Attempt=1 і Done=0 => етап і залежні від нього пропускаються. */
static VOID PepStageCheck(VOID)
{
    ULONG want = gModeEff & PEP_STAGE_MASK;
    ULONG direct, dep = 0;

    gStagePend = gStageAttempt & ~gStageDone & PEP_STAGE_MASK;
    direct = want & gStagePend;
    if ((want & PM_E2) != 0 && (gStagePend & PM_E2_NEED) != 0 && (direct & PM_E2) == 0) dep |= PM_E2;
    gSkipMask |= direct | dep;
    gSkipReason |= direct | (dep << 8);
    gModeEff &= ~(direct | dep);
    if (gSkipMask != 0) InterlockedExchange(&gFlushNow, 1);
}

/* E2 залежить від R1, R2, E1: якщо котрийсь випав — E2 теж. */
static VOID PepStageDeps(VOID)
{
    if ((gModeEff & PM_E2) != 0 && (gModeEff & PM_E2_NEED) != PM_E2_NEED) {
        gModeEff &= ~PM_E2;
        gSkipMask |= PM_E2;
        gSkipReason |= PM_E2 << 8;
        InterlockedExchange(&gFlushNow, 1);
    }
}

/* 3.0.0.13 (З1): після gE2On=1 прийшов хоча б один PERF_SET (0x0D/0x2B) від ядра (лічильник колбека, не таймера). */
static BOOLEAN PepPerfSetSinceOn(VOID)
{
    LONG s0 = InterlockedCompareExchange(&gPerfSetOn0, 0, 0);
    return (s0 >= 0 && InterlockedCompareExchange(&gPerfSetCnt, 0, 0) != s0);
}

/* 3.0.0.12: ArmOk=1 у цьому буті не буде (PASSIVE, таймер). Код у gArmSkip (якщо ще 0) і в E2_ArmWhy: якщо
 * PepArmWhyTick уже писав — переписуємо, інакше він сам запише gArmSkip. */
static VOID PepArmOkRefuse(_In_ ULONG Code)
{
    gArmOkNo = Code;
    if (gArmSkip == 0) gArmSkip = Code;
    if (gArmWhyWr) (VOID)PepParamPutU(L"E2_ArmWhy", PepArmWhyVal());   /* 3.0.0.17 (З3): з пріоритетом 14 */
    InterlockedExchange(&gFlushNow, 1);
}

/* Таймер (PASSIVE): Done для E1/E2 і підтвердження E2_OkIdx. */
static VOID PepStageTick(VOID)
{
    LONG64 now = (LONG64)KeQueryInterruptTime();
    ULONG d;

    if ((gModeEff & PM_E1) != 0 && gPpmWanted && NT_SUCCESS(gPpmStatus) && gFailSafe == 0 &&
        (gStageDone & PM_E1) == 0 && now - gE1Time >= PEP_CONFIRM_100NS) {
        PepStageEnd(PM_E1);
    }

    /* С-1: Arm=1 — лише з таймера буту, що НЕ оголошував. ArmOk скидаємо ДО Arm=1. */
    if (gE2Req && gArm == 0 && gHwDone && gDeferStop == 0 && gFailSafe == 0 &&
        (gStageDone & PM_E2_NEED) == PM_E2_NEED &&
        (gStageAttempt & ~gStageDone & (PM_E2 | PM_E2_NEED)) == 0 &&
        now - gHwTime >= PEP_CONFIRM_100NS) {
        if ((gArmOk == 0 || NT_SUCCESS(PepParamPutU(L"E2_ArmOk", 0))) && NT_SUCCESS(PepParamPutU(L"E2_Arm", 1))) {
            gArmOk = 0;
            gArm = 1;
            gArmAct |= 1;
        } else {
            gArm = 0xFFFFFFFFUL;                                 /* більше не пробуємо в цьому буті */
        }
        InterlockedExchange(&gFlushNow, 1);
    }
    /* С-1: оголошення дожило >= 60 с без FailSafe => ArmOk=1. 3.0.0.12: лише якщо після ON хоча б один
     * QUERY_CAPABILITIES CPU повернув perf=TRUE (gCapsPerfT0), E2 у цьому буті стартував (gE2On, тобто вже після
     * PepDeferredInit/E2Init — і при PepDelayS > 60) і E2 Done; 60 с — від найпізнішого з Arm=2, першого perf=TRUE
     * і E2Init. Інакше ArmOk не пишемо (засувка gArmOkNo, причина в E2_ArmWhy 8/9/10). */
    /* 3.0.0.13 (З1): і лише якщо після gE2On ядро надіслало PERF_SET (PepPerfSetSinceOn; таймерний PepApplyDomain не
     * рахується). Нема за 60 с від base => відмова 11. */
    if (gE2Adv == PEP_ADV_ON && gArmOk != 1 && gArmT2 != 0 && gArmOkNo == 0) {
        LONG64 tc = InterlockedCompareExchange64(&gCapsPerfT0, 0, 0);
        LONG64 base = gArmT2;
        if (tc > base) base = tc;
        if (gE2Time > base) base = gE2Time;
        if (gFailSafe != 0) {
            PepArmOkRefuse(9);
        } else if (gHwDone && gE2On == 0) {
            PepArmOkRefuse(10);
        } else if (gHwDone && tc == 0 && now - gArmT2 >= PEP_CONFIRM_100NS) {
            PepArmOkRefuse(8);
        } else if (tc != 0 && gE2On != 0 && !PepPerfSetSinceOn() && now - base >= PEP_CONFIRM_100NS) {
            PepArmOkRefuse(11);
        } else if (tc != 0 && gE2On != 0 && (gStageDone & PM_E2) != 0 && PepPerfSetSinceOn()) {
            if (now - base >= PEP_CONFIRM_100NS) {
                if (NT_SUCCESS(PepParamPutU(L"E2_ArmOk", 1))) {
                    gArmOk = 1;
                    gArmAct |= 8;
                } else {
                    gArmT2 = 0;
                }
                InterlockedExchange(&gFlushNow, 1);
            }
        }
    }

    if (gE2On == 0 || gFailSafe != 0) return;
    if ((gStageDone & PM_E2) == 0 && now - gE2Time >= PEP_CONFIRM_100NS && gPerfWrites > 0 && PepPerfSetSinceOn()) {
        PepStageEnd(PM_E2);                                   /* 3.0.0.13 (З1): лише з PERF_SET від ядра після gE2On */
    }

    for (d = 0; d < EPSS_DOMAINS; d++) {
        PEP_DOM *D = &gDom[d];
        ULONG t = gTryIdx[d];
        if ((gTryPend & (1UL << d)) == 0 || t >= D->Rows) continue;
        if (D->Perf == t) gTryRunS[d]++;                      /* +0x320 цього тіку (PepLmh) */
        if ((D->State & 0xFFUL) >= D->L[t]) {
            gTryRealS[d]++;                                   /* реальна частота (+0x20 L) >= LUT[TryIdx] */
        } else if (D->Perf == t) {
            gTryLmhS[d]++;                                    /* просили TryIdx, але LMh тримає нижче */
            if (gTryLmhS[d] >= PEP_CONFIRM_S && gTryRealS[d] < PEP_CONFIRM_S) gLmhBlock |= 1UL << d;
        }
        if (gTryRealS[d] >= PEP_CONFIRM_S) {                 /* 3.0.0.7: OkIdx лише за реальною частотою */
            UCHAR ok[EPSS_DOMAINS];
            ULONG k;
            for (k = 0; k < EPSS_DOMAINS; k++) ok[k] = gOkIdx[k];
            ok[d] = (UCHAR)t;
            if (NT_SUCCESS(PepParamPut(L"E2_OkIdx", REG_BINARY, ok, sizeof(ok)))) {
                gOkIdx[d] = (UCHAR)t;
                gOkPresent = TRUE;
                gTryPend &= ~(1UL << d);
                gOkConfirmed |= 1UL << d;
                gLmhBlock &= ~(1UL << d);
            }
        }
    }
}

/* 3.0.0.12: мс від DriverEntry до першого QUERY_CAPABILITIES CPU з perf=TRUE; 0xFFFFFFFF — не було. */
static ULONG PepCapsPerfMs(VOID)
{
    LONG64 t = InterlockedCompareExchange64(&gCapsPerfT0, 0, 0);
    return (t == 0) ? 0xFFFFFFFFUL : (ULONG)((t - gDrvStart) / 10000);
}

/* 3.0.0.11: мс від DriverEntry до першого QUERY_CAPABILITIES для CPU; 0xFFFFFFFF — не було. */
static ULONG PepCapsMs(VOID)
{
    LONG64 t = gCapsT0;
    return (t == 0) ? 0xFFFFFFFFUL : (ULONG)((t - gDrvStart) / 10000);
}

/* 3.0.0.13: Arm=2 цього буту гарантовано на диску (бар'єр частоти відкрито). */
static VOID PepArmSetDurable(VOID)
{
    gArmDurable = TRUE;
    gArmT2 = (LONG64)KeQueryInterruptTime();
    gArmDurMs = (ULONG)((gArmT2 - gDrvStart) / 10000);
    gArmAct |= 0x40;
}

/* 3.0.0.13 (DriverEntry, бут з Arm=1, ДО PoFxRegisterPluginEx; рішення: вікно К-1 — лише для оголошення).
 * Arm=2 через PepParamPutEx(AllowPend=TRUE): відкладено лише при REGISTRY_IO_FAILED і gInEntry (як Attempt E1).
 * Успіх (або відкладено) => ON: P-стани оголошуються вже на QUERY_CAPABILITIES у PoFxRegisterPluginEx. Частоту це НЕ
 * відкриває: E2Init — лише після gArmDurable (одразу, якщо flush тут вдався; інакше PepArmGate). Будь-яка інша помилка =>
 * OFF, ArmSkip=3, E2 вимкнено. */
static VOID PepArmEntry(VOID)
{
    ULONG v = 2;
    LONG pend0 = InterlockedCompareExchange(&gStageWrPend, 0, 0);

    if (gFailSafe != 0) {
        gArmSkip = 7;
        gArmEntrySt = STATUS_UNSUCCESSFUL;
    } else {
        gArmEntrySt = PepParamPutEx(L"E2_Arm", REG_DWORD, &v, sizeof(v), TRUE);
        if (!NT_SUCCESS(gArmEntrySt) && gArmSkip == 0) gArmSkip = 3;
    }
    if (!NT_SUCCESS(gArmEntrySt)) {
        InterlockedExchange(&gE2Adv, PEP_ADV_OFF);
        gModeEff &= ~PM_E2;
        gSkipMask |= PM_E2;
        gSkipReason |= 0x80UL << 24;
        InterlockedExchange(&gFlushNow, 1);
        return;
    }
    gArm = 2;
    gArmAct |= 2;
    gArmEntryPend = (InterlockedCompareExchange(&gStageWrPend, 0, 0) != pend0);
    gArmGateMs = (ULONG)(((LONG64)KeQueryInterruptTime() - gDrvStart) / 10000);
    if (!gArmEntryPend) PepArmSetDurable();                  /* flush у DriverEntry справді вдався */
}

/* 3.0.0.13: закріплення Arm=2 для буту з Arm=1 (таймер, PASSIVE, щотіку до PepDelayS, доки не durable):
 *   1) ZwFlushKey(Parameters) має вдатися — вулик уже пишеться на носій, з ним пішов і відкладений Arm=2;
 *   2) Arm=2 + ZwFlushKey ще раз без AllowPend (перевірка шляху запису); успіх => gArmDurable.
 * Невдача — нічого не міняємо, повтор на наступному тіку. Не durable до PepDeferredInit => E2 цього буту вимкнено
 * (ArmSkip=13). Arm у 1 НЕ повертаємо: P-стани вже оголошено, тож на диску має бути Arm=2 (безпечний бік). */
static VOID PepArmGate(VOID)
{
    NTSTATUS st;

    if (!gArmCand || gArmDurable || gHwDone || gArm != 2) return;
    st = PepParamFlush();
    gArmProbeN++;
    gArmProbeSt = st;
    if (!NT_SUCCESS(st)) return;                             /* до smss: IO_FAILED */
    if (!NT_SUCCESS(PepParamPutU(L"E2_Arm", 2))) return;
    PepArmSetDurable();
    InterlockedExchange(&gFlushNow, 1);
}

/* 3.0.0.13: значення E2_ArmWhy: код gArmSkip; якщо його нема — 12 (З2, діагностика), інакше 0.
 * 3.0.0.17 (З3): 14 (шкала Mhz не строго зростає => P-стани не оголошуються в жодному буті) — найвищий пріоритет. */
static ULONG PepArmWhyVal(VOID)
{
    if (gArmWhy14) return 14UL;
    return (gArmSkip != 0) ? gArmSkip : (gArmWhy12 ? 12UL : 0UL);
}

/* 3.0.0.11: стійка причина в Parameters (E2 запитано): E2_ArmWhy = gArmSkip (0 = оголошено або не через Arm),
 * E2_ArmCapsMs, E2_ArmGateMs (3.0.0.13: + E2_ArmDurMs). Один раз за бут, після PepDeferredInit. */
static VOID PepArmWhyTick(VOID)
{
    if (!gE2Req || !gHwDone || gArmWhyWr) return;
    gArmWhyWr = TRUE;
    (VOID)PepParamPutU(L"E2_ArmWhy", PepArmWhyVal());
    (VOID)PepParamPutU(L"E2_ArmCapsMs", PepCapsMs());
    (VOID)PepParamPutU(L"E2_ArmGateMs", gArmGateMs);
    (VOID)PepParamPutU(L"E2_ArmDurMs", gArmDurMs);
}

/* 3.0.0.13 (З2, лише діагностика, логіку не міняє): perf=TRUE ядру віддано, але Done E2 немає — E2_ArmWhy=12, якщо
 * іншого коду немає (gArmSkip == 0). Таймер: після PepArmWhyTick і >= 2*60 с від найпізнішого з першого perf=TRUE і
 * E2Init; D0Exit (AtExit): одразу. Якщо E2 потім став Done — E2_ArmWhy повертаємо до gArmSkip. PASSIVE. */
static VOID PepArmWhy12(_In_ BOOLEAN AtExit)
{
    LONG64 tc = InterlockedCompareExchange64(&gCapsPerfT0, 0, 0);
    LONG64 base = tc;

    if (!gE2Req || tc == 0) return;
    if ((gStageDone & PM_E2) != 0) {
        if (gArmWhy12) {
            gArmWhy12 = FALSE;
            (VOID)PepParamPutU(L"E2_ArmWhy", PepArmWhyVal());
        }
        return;
    }
    if (gArmWhy12 || gArmSkip != 0) return;
    if (!AtExit) {
        if (!gArmWhyWr) return;
        if (gE2Time > base) base = gE2Time;
        if ((LONG64)KeQueryInterruptTime() - base < 2 * PEP_CONFIRM_100NS) return;
    }
    gArmWhy12 = TRUE;
    (VOID)PepParamPutU(L"E2_ArmWhy", PepArmWhyVal());
}

/* П.2: зняття відображень (PASSIVE). Спершу NULL, потім MmUnmapIoSpace. */
static VOID PepUnmap(_Inout_ PUCHAR *Pp)
{
    PUCHAR p = *Pp;
    *Pp = NULL;
    KeMemoryBarrier();
    if (p != NULL) MmUnmapIoSpace(p, EPSS_MAP_SIZE);
}

static VOID PepUnmapRw(VOID)
{
    ULONG d;
    for (d = 0; d < EPSS_DOMAINS; d++) {
        if (gDom[d].Rw != NULL) {
            PepUnmap(&gDom[d].Rw);
            gMapMask &= ~(1UL << (8 + d));
        }
    }
}

/* З2: Rw лишаємо, якщо PPM-колбек міг бути зареєстрований (PEP не відреєстровується) або fail-safe не дочекався
 * записів (FS_SPIN) — інакше запис у зняте відображення = BSOD. Ro/TSENS використовує лише таймер/ініціалізація. */
static VOID PepUnmapAll(VOID)
{
    ULONG d;
    if (!gPpmWanted && (gFailSafe & (LONG)FS_SPIN) == 0) PepUnmapRw();
    /* 3.0.0.17: опубліковане для 0x0A Ro (gFbRo) не знімаємо ніколи — PPM-колбек може читати його будь-коли */
    for (d = 0; d < EPSS_DOMAINS; d++) {
        if (gFbRo[d] == NULL) PepUnmap(&gDom[d].Ro);
    }
    for (d = 0; d < TSENS_COUNT; d++) PepUnmap(&gTs[d]);
}

static PUCHAR PepMap(_In_ ULONG64 Phys, _In_ BOOLEAN Write, _Out_ PBOOLEAN Fallback)
{
    PHYSICAL_ADDRESS pa;
    PVOID p;

    *Fallback = FALSE;
    pa.QuadPart = (LONGLONG)Phys;
    if (Write) return (PUCHAR)MmMapIoSpaceEx(pa, EPSS_MAP_SIZE, PAGE_READWRITE | PAGE_NOCACHE);
    p = MmMapIoSpaceEx(pa, EPSS_MAP_SIZE, PAGE_READONLY | PAGE_NOCACHE);
    if (p == NULL) {                                          /* якщо READONLY не приймають — RW, але пишемо лише через Rw */
        p = MmMapIoSpaceEx(pa, EPSS_MAP_SIZE, PAGE_READWRITE | PAGE_NOCACHE);
        *Fallback = (p != NULL);
    }
    return (PUCHAR)p;
}

/* Перевірка LUT: enable=1, кількість рядків (до першого повтору частоти, як у Linux) = 17/18/21,
 * ефективне L строго зростає і лежить у 15..170, src=0 лише в рядку 0. LutErr = код<<8 | рядок. */
static VOID PepCheckLut(_In_ ULONG Dom)
{
    PEP_DOM *D = &gDom[Dom];
    ULONG i, rows = 0, prevKhz = 0, prevL = 0;

    D->LutOk = FALSE;
    if (!D->Enabled) { D->LutErr = 0x100; return; }
    for (i = 0; i < EPSS_ROWS_MAX; i++) {
        ULONG raw = D->Lut[i];
        ULONG src = raw >> 30;
        ULONG l = raw & 0xFFUL;
        ULONG khz = (src != 0) ? l * EPSS_XO_KHZ : EPSS_SRC0_KHZ;
        if (i > 0 && khz == prevKhz) { rows = i; break; }
        prevKhz = khz;
        D->RSrc[i] = (UCHAR)src;
        D->RL[i] = (UCHAR)((src != 0) ? l : EPSS_SRC0_L);
    }
    D->RowsRead = rows;
    if (rows == 0) { D->LutErr = 0x600; return; }
    if (rows != gDomRowsExp[Dom]) { D->LutErr = 0x200 | rows; return; }
    for (i = 0; i < rows; i++) {
        ULONG l = D->RL[i];
        if (l < EPSS_L_MIN || l > EPSS_L_MAX) { D->LutErr = 0x300 | i; return; }
        if (i > 0 && l <= prevL) { D->LutErr = 0x400 | i; return; }
        if (i > 0 && D->RSrc[i] == 0) { D->LutErr = 0x500 | i; return; }
        prevL = l;
    }
    D->LutErr = 0;
    D->LutOk = TRUE;
    /* Збіг з очікуваною таблицею (з неї оголошено можливості ядру): кількість рядків, L і «src=0» у кожному рядку. */
    D->LutMatch = (rows == D->Rows);
    for (i = 0; i < rows && D->LutMatch; i++) {
        if (D->RL[i] != D->L[i] || ((D->RSrc[i] == 0) != (D->Src[i] == 0))) {
            D->LutMatch = FALSE;
            D->LutErr = 0x700 | i;                            /* LUT коректна, але інша, ніж очікувана */
        }
    }
}

/* DriverEntry (без MMIO): очікувана таблиця, стеля MaxIdx (PepMaxIdx, Rows-1, незавершена спроба TryIdx > OkIdx). */
static VOID PepExpInit(VOID)
{
    ULONG d, i;

    for (d = 0; d < EPSS_DOMAINS; d++) {
        PEP_DOM *D = &gDom[d];
        D->Rows = gDomRowsExp[d];
        for (i = 0; i < D->Rows; i++) {
            D->L[i] = gExpL[d][i];
            D->Src[i] = (UCHAR)((d == 0 && i == 0) ? 0 : 1);
            D->Mhz[i] = (D->Src[i] == 0) ? EPSS_SRC0_KHZ / 1000 : (D->L[i] * EPSS_XO_KHZ) / 1000;
        }
        gFbMaxL[d] = D->L[D->Rows - 1];                       /* 3.0.0.17: верхня межа L для 0x0A (94/126/166) */
        D->MaxIdx = gMaxIdxPar[d];
        if (D->MaxIdx > D->Rows - 1) D->MaxIdx = D->Rows - 1;
        if (gTryPresent && gOkPresent && gTryIdx[d] > gOkIdx[d] && D->MaxIdx > gOkIdx[d]) D->MaxIdx = gOkIdx[d];
        D->SoftIdx = 0;
        D->Cap = PEP_NO_CAP;
        D->LastIdx = -1;
        gCapMin[d] = (ULONG)PEP_NO_CAP;                        /* 3.0.0.18 */
    }
    for (i = 0; i < PEP_CPUS; i++) gCpuWant[i] = -1;
    PepThrInit(&gThr);                                         /* 3.0.0.18: усі стелі PEPTHR_NOCAP */
}

_Use_decl_annotations_
static VOID PepHwInit(VOID)
{
    ULONG d, i, ts;
    BOOLEAN fb, r2begun = FALSE;
    UCHAR ok[EPSS_DOMAINS];

    for (d = 0; d < EPSS_DOMAINS; d++) {
        gDom[d].LastIdx = -1;
        gDom[d].Cap = PEP_NO_CAP;
    }
    PepThrInit(&gThr);                                         /* 3.0.0.18: стан обмежувача відповідає Cap = NO_CAP */
    /* Запобіжник: Attempt — ДО першого MMIO-читання EPSS. Перший прохід (+0x0 і, якщо R1, решта R1) належить R1;
     * без R1 він (+0x0) — уже крок R2. */
    if ((gModeEff & PM_R1) != 0) (VOID)PepStageBegin(PM_R1);
    if ((gModeEff & PM_R1) == 0 && (gModeEff & PM_R2) != 0) r2begun = PepStageBegin(PM_R2);
    if ((gModeEff & (PM_R1 | PM_R2)) == 0) return;

    /* Прохід 1: enable (+0x0) і R1 (+0x20/+0x320/+0xb0). */
    for (d = 0; d < EPSS_DOMAINS; d++) {
        PEP_DOM *D = &gDom[d];
        D->Ro = PepMap(gEpssPhys[d], FALSE, &fb);
        if (D->Ro == NULL) continue;
        gMapMask |= 1UL << d;
        if (fb) gMapRoFallback |= 1UL << d;

        D->En = PepRd(D->Ro, EPSS_ENABLE);
        D->Enabled = ((D->En & 1UL) != 0);
        if (!D->Enabled) {                                    /* домен вимкнено — більше нічого не читаємо */
            PepUnmap(&D->Ro);
            gMapMask &= ~(1UL << d);
            gMapRoFallback &= ~(1UL << d);
            continue;
        }

        if (gModeEff & PM_R1) {
            D->Dcvs = PepRd(D->Ro, EPSS_DCVS);
            D->PerCore = ((D->Dcvs & 1UL) != 0);
            D->State = PepRd(D->Ro, EPSS_STATE);
            D->Perf = PepRd(D->Ro, EPSS_PERF);
            D->Safe[0] = D->Perf;                             /* БЕЗПЕЧНИЙ індекс: до будь-якого нашого запису */
            for (i = 1; i < 4; i++) D->Safe[i] = D->Perf;
            if (D->PerCore) {
                for (i = 1; i < gDomCpus[d]; i++) D->Safe[i] = PepRd(D->Ro, EPSS_PERF + 4 * i);
            }
        }
    }
    if ((gModeEff & PM_R1) != 0) {
        PepStageEnd(PM_R1);                                   /* повне читання 3 доменів пройшло */
        /* 3.0.0.17 (§10.17): для 0x0A — безпечна частота (З1), потім саме відображення (повний бар'єр); лише домени з
         * enable=1 (вимкнені вже зняті вище, до публікації). Після цього Ro домену не знімається. */
        for (d = 0; d < EPSS_DOMAINS; d++) {
            PEP_DOM *D = &gDom[d];
            if (D->Ro == NULL || !D->Enabled) continue;
            if (D->Safe[0] < D->Rows) InterlockedExchange(&gFbSafeMhz[d], (LONG)D->Mhz[D->Safe[0]]);
            (VOID)InterlockedExchangePointer((PVOID volatile *)&gFbRo[d], D->Ro);
        }
        if (!gOkPresent) {                                    /* E2_OkIdx початково = безпечні (UEFI) індекси */
            for (d = 0; d < EPSS_DOMAINS; d++) ok[d] = (UCHAR)((gDom[d].Safe[0] > 0xFF) ? 0xFF : gDom[d].Safe[0]);
            if (NT_SUCCESS(PepParamPut(L"E2_OkIdx", REG_BINARY, ok, sizeof(ok)))) {
                for (d = 0; d < EPSS_DOMAINS; d++) gOkIdx[d] = ok[d];
                gOkPresent = TRUE;
            }
        }
    }

    /* Прохід 2: R2 (LUT/VLUT, TSENS). */
    if ((gModeEff & PM_R2) == 0) return;
    if (!r2begun && !PepStageBegin(PM_R2)) return;           /* Attempt R2 — ДО першого читання LUT */
    for (d = 0; d < EPSS_DOMAINS; d++) {
        PEP_DOM *D = &gDom[d];
        if (D->Ro == NULL || !D->Enabled) {
            if (!D->Enabled) D->LutErr = 0x100;
            continue;
        }
        for (i = 0; i < EPSS_ROWS_MAX; i++) {
            D->Lut[i] = PepRd(D->Ro, EPSS_LUT + 4 * i);
            D->Vlut[i] = PepRd(D->Ro, EPSS_VLUT + 4 * i);
        }
        PepCheckLut(d);
    }
    for (ts = 0; ts < TSENS_COUNT; ts++) {
        gTs[ts] = PepMap(gTsPhys[ts], FALSE, &fb);
        if (gTs[ts] != NULL) {
            gMapMask |= 1UL << (4 + ts);
            if (fb) gMapRoFallback |= 1UL << (4 + ts);
        }
    }
}

/* E2: усі перевірки ДО оголошення P-станів. Будь-яка невдача => fail-safe (ще нічого не записано) і без E2. */
_Use_decl_annotations_
static VOID PepE2Init(VOID)
{
    ULONG d, i;
    LONG t = 0, t2 = 0;
    BOOLEAN fb;

    /* 3.0.0.7: викликається з PASSIVE-таймера після PepDelayS (не з DriverEntry). */
    if (gFailSafe != 0 || !gPpmWanted || gE2Adv != PEP_ADV_ON) return;
    if (gArmCand && !gArmDurable) return;                     /* 3.0.0.13: жорсткий бар'єр — Arm=2 ще не на диску */
    for (d = 0; d < EPSS_DOMAINS; d++) {
        PEP_DOM *D = &gDom[d];
        if (!D->LutOk || !D->LutMatch) { PepFailSafe(FS_LUT); return; }   /* і вимкнений домен (LutErr 0x100) */
        if (D->Ro == NULL) { PepFailSafe(FS_MAP); return; }
        for (i = 0; i < gDomCpus[d]; i++) {
            if (D->Safe[D->PerCore ? i : 0] >= D->Rows) { PepFailSafe(FS_LUT); return; }
        }
    }

    for (i = 0; i < TSENS_BAD_RUN; i++) {                     /* до 3 спроб з паузою 1 мс */
        if (PepTsSample(&t, &t2, FALSE)) break;
        InterlockedIncrement(&gTsBad);
        KeStallExecutionProcessor(1000);
    }
    if (i >= TSENS_BAD_RUN) {
        PepFailSafe(FS_TSENS);
        return;
    }

    /* Запобіжник по індексах (до PoFx): спроба без підтвердження (TryIdx > OkIdx) => стеля = OkIdx; нова спроба
     * (PepMaxIdx > OkIdx) => спершу записати TryIdx + flush. TryIdx драйвер сам не знімає. */
    {
        UCHAR tr[EPSS_DOMAINS];
        BOOLEAN wr = FALSE;
        ULONG newTry = 0;
        for (d = 0; d < EPSS_DOMAINS; d++) {
            PEP_DOM *D = &gDom[d];
            ULONG ok = gOkPresent ? gOkIdx[d] : D->Safe[0];
            if (ok > D->Rows - 1) ok = D->Rows - 1;
            gOkIdx[d] = (UCHAR)ok;
            tr[d] = gTryPresent ? gTryIdx[d] : (UCHAR)ok;
            if (gTryPresent && gTryIdx[d] > ok) {
                if (D->MaxIdx > ok) D->MaxIdx = ok;
                gE2Fallback |= 1UL << d;
                gE2FbReason |= 1UL << d;
            } else if (D->MaxIdx > ok) {
                tr[d] = (UCHAR)D->MaxIdx;
                newTry |= 1UL << d;
                wr = TRUE;
            }
        }
        if (wr) {
            if (NT_SUCCESS(PepParamPut(L"E2_TryIdx", REG_BINARY, tr, sizeof(tr)))) {
                for (d = 0; d < EPSS_DOMAINS; d++) gTryIdx[d] = tr[d];
                gTryPresent = TRUE;
                gTryPend = newTry;
            } else {                                          /* спробу не записано => не пробуємо */
                for (d = 0; d < EPSS_DOMAINS; d++) {
                    if ((newTry & (1UL << d)) == 0) continue;
                    gDom[d].MaxIdx = gOkIdx[d];
                    gE2Fallback |= 1UL << d;
                    gE2FbReason |= 1UL << (8 + d);
                }
            }
        }
        if (!gOkPresent) {
            if (NT_SUCCESS(PepParamPut(L"E2_OkIdx", REG_BINARY, gOkIdx, sizeof(gOkIdx)))) gOkPresent = TRUE;
        }
    }
    for (d = 0; d < EPSS_DOMAINS; d++) {
        PEP_DOM *D = &gDom[d];
        D->SoftIdx = (D->MaxIdx >= 2) ? D->MaxIdx - 2 : 0;    /* П.5 */
        if (D->Safe[0] < D->SoftIdx) D->SoftIdx = D->Safe[0];
    }
    if (!PepStageBegin(PM_E2)) {                              /* Attempt E2 — ДО першого можливого запису +0x320 */
        gTryPend = 0;
        return;
    }
    for (d = 0; d < EPSS_DOMAINS; d++) {
        PEP_DOM *D = &gDom[d];
        D->Rw = PepMap(gEpssPhys[d], TRUE, &fb);
        if (D->Rw == NULL) {
            PepUnmapRw();
            PepFailSafe(FS_MAP);
            return;
        }
        gMapMask |= 1UL << (8 + d);
    }
    gThermOkTime = (LONG64)KeQueryInterruptTime();
    InterlockedExchange(&gTsBadRun, 0);
    gE2Time = (LONG64)KeQueryInterruptTime();
    InterlockedExchange(&gE2On, 1);
    PepStampOnce(&gTsE2On);                                   /* 3.0.0.14: лише діагностика */
    /* 3.0.0.13 (З1): знімок ПІСЛЯ gE2On=1 (повні бар'єри) => будь-який PERF_SET, що збільшить лічильник, увійшов у колбек,
     * коли gE2On уже видно. */
    InterlockedExchange(&gPerfSetOn0, InterlockedCompareExchange(&gPerfSetCnt, 0, 0));
    PepThermal();                                              /* перша теплова стеля */
}

/* ------------------------------------------------------------------ діагностика в реєстр (PASSIVE) */

static VOID PutU(_In_ WDFKEY Key, _In_ PCWSTR Name, _In_ ULONG Val)
{
    UNICODE_STRING n;
    RtlInitUnicodeString(&n, Name);
    (VOID)WdfRegistryAssignULong(Key, &n, Val);
}

static VOID PutB(_In_ WDFKEY Key, _In_ PCWSTR Name, _In_reads_bytes_(Len) const VOID *Buf, _In_ ULONG Len)
{
    UNICODE_STRING n;
    RtlInitUnicodeString(&n, Name);
    (VOID)WdfRegistryAssignValue(Key, &n, REG_BINARY, Len, (PVOID)Buf);
}

/* 3.0.0.14: REG_QWORD (мітки UTC). */
static VOID PutQ(_In_ WDFKEY Key, _In_ PCWSTR Name, _In_ LONG64 Val)
{
    UNICODE_STRING n;
    ULONG64 v = (ULONG64)Val;
    RtlInitUnicodeString(&n, Name);
    (VOID)WdfRegistryAssignValue(Key, &n, REG_QWORD, sizeof(v), &v);
}

/* "Pep_D" + цифра + Suffix */
static VOID PutUD(_In_ WDFKEY Key, _In_ ULONG Dom, _In_ PCWSTR Suffix, _In_ ULONG Val)
{
    WCHAR b[40];
    ULONG i = 0, j = 0;
    static const WCHAR pre[] = L"Pep_D";
    for (j = 0; pre[j] != 0; j++) b[i++] = pre[j];
    b[i++] = (WCHAR)(L'0' + (Dom % 10));
    for (j = 0; Suffix[j] != 0 && i < ARRAYSIZE(b) - 1; j++) b[i++] = Suffix[j];
    b[i] = 0;
    PutU(Key, b, Val);
}

static VOID PutBD(_In_ WDFKEY Key, _In_ ULONG Dom, _In_ PCWSTR Suffix, _In_reads_bytes_(Len) const VOID *Buf, _In_ ULONG Len)
{
    WCHAR b[40];
    ULONG i = 0, j = 0;
    UNICODE_STRING n;
    static const WCHAR pre[] = L"Pep_D";
    for (j = 0; pre[j] != 0; j++) b[i++] = pre[j];
    b[i++] = (WCHAR)(L'0' + (Dom % 10));
    for (j = 0; Suffix[j] != 0 && i < ARRAYSIZE(b) - 1; j++) b[i++] = Suffix[j];
    b[i] = 0;
    RtlInitUnicodeString(&n, b);
    (VOID)WdfRegistryAssignValue(Key, &n, REG_BINARY, Len, (PVOID)Buf);
}

/* 3.0.0.15: "Pep_Unk" + цифра + Suffix */
static VOID PepUnkName(_Out_writes_(Cch) WCHAR *b, _In_ ULONG Cch, _In_ ULONG Slot, _In_ PCWSTR Suffix)
{
    ULONG i = 0, j;
    static const WCHAR pre[] = L"Pep_Unk";
    for (j = 0; pre[j] != 0 && i < Cch - 2; j++) b[i++] = pre[j];
    b[i++] = (WCHAR)(L'0' + (Slot % 10));
    for (j = 0; Suffix[j] != 0 && i < Cch - 1; j++) b[i++] = Suffix[j];
    b[i] = 0;
}

static VOID PepUnkFlush(_In_ WDFKEY Key)
{
    WCHAR b[40];
    ULONG s, used = 0;
    UCHAR data[PEP_UNK_BYTES];

    for (s = 0; s < PEP_UNK_SLOTS; s++) {
        const PEP_UNK *u = &gUnk[s];
        if (InterlockedCompareExchange((volatile LONG *)&u->Ready, 0, 0) == 0) continue;
        used++;
        RtlCopyMemory(data, u->Data, sizeof(data));
        PepUnkName(b, ARRAYSIZE(b), s, L"_Id");    PutU(Key, b, (ULONG)u->Id);
        PepUnkName(b, ARRAYSIZE(b), s, L"_Cpu");   PutU(Key, b, (ULONG)u->Cpu);
        PepUnkName(b, ARRAYSIZE(b), s, L"_Irql");  PutU(Key, b, u->Irql);
        PepUnkName(b, ARRAYSIZE(b), s, L"_Ts");    PutQ(Key, b, u->Ts);
        PepUnkName(b, ARRAYSIZE(b), s, L"_Data");  PutB(Key, b, data, sizeof(data));
        PepUnkName(b, ARRAYSIZE(b), s, L"_Cnt");   PutU(Key, b, (ULONG)InterlockedCompareExchange((volatile LONG *)&u->Cnt, 0, 0));
        PepUnkName(b, ARRAYSIZE(b), s, L"_Len");   PutU(Key, b, u->Len);
        PepUnkName(b, ARRAYSIZE(b), s, L"_Flags"); PutU(Key, b, u->Flags);
        PepUnkName(b, ARRAYSIZE(b), s, L"_Ptr");   PutQ(Key, b, (LONG64)u->Ptr);
    }
    PutU(Key, L"Pep_UnkN", used);
    PutU(Key, L"Pep_UnkDrop", (ULONG)gUnkDrop);
}

static VOID PutS(_In_ WDFKEY Key, _In_ PCWSTR Name, _In_reads_(PEP_STR_CCH + 1) const WCHAR *Src)
{
    WCHAR tmp[PEP_STR_CCH + 1];
    UNICODE_STRING n, v;
    KIRQL irql;
    ULONG i;

    KeAcquireSpinLock(&gLock, &irql);
    for (i = 0; i < PEP_STR_CCH; i++) tmp[i] = Src[i];
    KeReleaseSpinLock(&gLock, irql);
    tmp[PEP_STR_CCH] = 0;

    RtlInitUnicodeString(&n, Name);
    RtlInitUnicodeString(&v, tmp);
    (VOID)WdfRegistryAssignUnicodeString(Key, &n, &v);
}

static const struct { UCHAR Id; PCWSTR Name; } gCntNames[] = {
    { PEP_DPM_PREPARE_DEVICE,                         L"Pep_N01_Prepare" },
    { PEP_DPM_ABANDON_DEVICE,                         L"Pep_N02_Abandon" },
    { PEP_DPM_REGISTER_DEVICE,                        L"Pep_N03_Register" },
    { PEP_DPM_UNREGISTER_DEVICE,                      L"Pep_N04_Unregister" },
    { PEP_DPM_DEVICE_POWER_STATE,                     L"Pep_N05_DState" },
    { 0x07,                                           L"Pep_N07_CompActiveOld" },
    { PEP_DPM_WORK,                                   L"Pep_N0D_Work" },
    { PEP_DPM_POWER_CONTROL_REQUEST,                  L"Pep_N0E_PwrCtlReq" },
    { PEP_DPM_POWER_CONTROL_COMPLETE,                 L"Pep_N0F_PwrCtlCpl" },
    { PEP_DPM_SYSTEM_LATENCY_UPDATE,                  L"Pep_N10_Latency" },
    { PEP_DPM_DEVICE_STARTED,                         L"Pep_N12_Started" },
    { PEP_DPM_NOTIFY_COMPONENT_IDLE_STATE,            L"Pep_N13_IdleState" },
    { PEP_DPM_REGISTER_DEBUGGER,                      L"Pep_N15_Debugger" },
    { PEP_DPM_LOW_POWER_EPOCH_LEGACY,                 L"Pep_N18_LowPwrEpoch" },
    { PEP_DPM_REGISTER_CRASHDUMP_DEVICE,              L"Pep_N19_Crashdump" },
    { PEP_DPM_DEVICE_IDLE_CONSTRAINTS,                L"Pep_N1A_DevConstr" },
    { PEP_DPM_COMPONENT_IDLE_CONSTRAINTS,             L"Pep_N1B_CompConstr" },
    { PEP_DPM_QUERY_COMPONENT_PERF_CAPABILTIES,       L"Pep_N1C_PerfCaps" },
    { PEP_DPM_QUERY_COMPONENT_PERF_SET,               L"Pep_N1D_PerfSet" },
    { PEP_DPM_QUERY_COMPONENT_PERF_SET_NAME,          L"Pep_N1E_PerfSetName" },
    { PEP_DPM_QUERY_COMPONENT_PERF_STATES,            L"Pep_N1F_PerfStates" },
    { PEP_DPM_REGISTER_COMPONENT_PERF_STATES,         L"Pep_N20_PerfRegister" },
    { PEP_DPM_REQUEST_COMPONENT_PERF_STATE,           L"Pep_N21_PerfRequest" },
    { PEP_DPM_QUERY_CURRENT_COMPONENT_PERF_STATE,     L"Pep_N22_PerfCurrent" },
    { PEP_DPM_QUERY_DEBUGGER_TRANSITION_REQUIREMENTS, L"Pep_N23_DbgTrans" },
    { PEP_DPM_QUERY_SOC_SUBSYSTEM_COUNT,              L"Pep_N24_SocCount" },
};

static const PCWSTR gSeenPrepNames[PEP_SEEN] = {
    L"Pep_SeenPrep0", L"Pep_SeenPrep1", L"Pep_SeenPrep2", L"Pep_SeenPrep3", L"Pep_SeenPrep4", L"Pep_SeenPrep5" };
static const PCWSTR gSeenRegNames[PEP_SEEN] = {
    L"Pep_SeenReg0", L"Pep_SeenReg1", L"Pep_SeenReg2", L"Pep_SeenReg3", L"Pep_SeenReg4", L"Pep_SeenReg5" };
static const PCWSTR gWatchNames[PEP_WATCH] = { L"Pep_Watch0", L"Pep_Watch1", L"Pep_Watch2", L"Pep_Watch3" };

/* 3.0.0.17: сума поля (за зміщенням у PEP_FBPC) по всіх слотах 0x0A (PASSIVE; прості volatile-читання). */
static ULONG PepFbSum(_In_ SIZE_T Off)
{
    ULONG i, sum = 0;
    for (i = 0; i < PEP_FB_SLOTS; i++) sum += (ULONG)*(volatile LONG *)((PUCHAR)&gFbPc[i] + Off);
    return sum;
}

static ULONG PepFbMaxIrql(VOID)
{
    ULONG i, m = 0;
    for (i = 0; i < PEP_FB_SLOTS; i++) {
        if ((ULONG)gFbPc[i].MaxIrql > m) m = (ULONG)gFbPc[i].MaxIrql;
    }
    return m;
}

/* 3.0.0.17 (§10.17.4): 0x0A у реєстр. Імена 3.0.0.16 (Pep_FbReadOk/Rej/MaxIrql) — ті самі, тепер суми per-CPU. */
static VOID PepFbFlush(_In_ WDFKEY Key)
{
    ULONG i, k, src[PEP_FB_NSRC], last[PEP_FB_SLOTS], ok[PEP_FB_SLOTS], ro = 0, sm[EPSS_DOMAINS];

    for (k = 0; k < PEP_FB_NSRC; k++) src[k] = 0;
    for (i = 0; i < PEP_FB_SLOTS; i++) {
        for (k = 0; k < PEP_FB_NSRC; k++) src[k] += (ULONG)gFbPc[i].Src[k];
        last[i] = (ULONG)gFbPc[i].Last;
        ok[i] = (ULONG)gFbPc[i].Ok;
    }
    for (i = 0; i < EPSS_DOMAINS; i++) {
        if (gFbRo[i] != NULL) ro |= 1UL << i;
        sm[i] = (ULONG)gFbSafeMhz[i];
    }
    PutU(Key, L"Pep_FbReadOk", PepFbSum(FIELD_OFFSET(PEP_FBPC, Ok)));
    PutU(Key, L"Pep_FbReadRej", PepFbSum(FIELD_OFFSET(PEP_FBPC, Rej)));
    PutU(Key, L"Pep_FbReadMaxIrql", PepFbMaxIrql());
    PutB(Key, L"Pep_FbSrc", src, sizeof(src));                  /* 4 DWORD: TRUE за джерелом: Nominal, LastIdx, MMIO, Safe */
    PutU(Key, L"Pep_FbMmioBad", PepFbSum(FIELD_OFFSET(PEP_FBPC, Bad)));
    PutU(Key, L"Pep_FbClamp", PepFbSum(FIELD_OFFSET(PEP_FBPC, Clamp)));
    PutU(Key, L"Pep_FbThr", PepFbSum(FIELD_OFFSET(PEP_FBPC, Thr)));
    PutB(Key, L"Pep_FbCpuLast", last, sizeof(last));            /* 9 DWORD (cpu0..7, [8] — не наш CPU): (src << 20) | МГц */
    PutB(Key, L"Pep_FbCpuOk", ok, sizeof(ok));                  /* 9 DWORD: TRUE по CPU */
    PutU(Key, L"Pep_FbRoMask", ro);                             /* біт домену: відображення для 0x0A опубліковано */
    PutB(Key, L"Pep_FbSafeMhz", sm, sizeof(sm));                /* 3 DWORD: Mhz[Safe[0]] (0 — невідомо) */
}

/* 3.0.0.18 (§10.18.5): підсумок поточного буту. */
static VOID PepSumFill(_Out_ PEP_SUM *S)
{
    ULONG d;

    RtlZeroMemory(S, sizeof(*S));
    S->Ver = PEP_SUM_VER;
    S->Size = sizeof(*S);
    S->Build = PEP_BUILD;
    S->BootSeq = gBootSeq;
    S->UpS = PepNowMs() / 1000UL;
    S->Clean = (ULONG)gClean;
    S->TmaxDC = gTmaxDC;
    S->Tlast = gTlast;
    S->ThrSoftCnt = (ULONG)gThrSoftCnt;
    S->ThrHardCnt = (ULONG)gThrHardCnt;
    S->ThrRev = gThr.Rev;
    S->ThrCapS = gThrCapS;
    S->ThrHardS = gThrHardS;
    S->LmhDiffCnt = (ULONG)gLmhDiffCnt;
    S->LmhMaxDiff = (ULONG)gLmhMaxDiff;
    S->FbThr = PepFbSum(FIELD_OFFSET(PEP_FBPC, Thr));
    S->FailSafe = (ULONG)gFailSafe;
    S->FailSrc = (ULONG)gFailSrc;
    S->SysStateCnt = (ULONG)gSysStateCnt;
    for (d = 0; d < PEPTHR_BANDS; d++) S->TBand[d] = gThrTBand[d];
    for (d = 0; d < EPSS_DOMAINS; d++) {
        ULONG mx = gDom[d].MaxIdx;
        S->CapMin[d] = gCapMin[d];
        S->ResTop[d] = (mx < EPSS_ROWS_MAX) ? gResS[d][mx] : 0;
        S->CapDn[d] = gCapDn[d];
        S->CapUp[d] = gCapUp[d];
    }
    S->ThrMode = gThrMode;
    S->E2Was = (gTsE2On != 0) ? 1UL : 0UL;
    S->TsXBad = (ULONG)gTsXBad;
    S->TsBad = (ULONG)gTsBad;
    S->FailMs = (ULONG)gFailMs;
}

static VOID PepSumFlush(_In_ WDFKEY Key)
{
    PEP_SUM sum;

    PepSumFill(&sum);
    PepMaxL(&gTmaxEver, gTmaxDC);
    PutB(Key, L"Pep_Sum", &sum, sizeof(sum));
    PutU(Key, L"Pep_BootSeq", gBootSeq);
    PutU(Key, L"Pep_TmaxEver", (ULONG)gTmaxEver);
    PutU(Key, L"Pep_Clean", (ULONG)gClean);
    PutU(Key, L"Pep_RotSt", gRotSt);
    PutU(Key, L"Pep_D0EntryN", (ULONG)gD0EntryN);
    PutU(Key, L"Pep_D0ExitN", (ULONG)gD0ExitN);
    PutU(Key, L"Pep_NoMmio", (ULONG)gNoMmio);
}

static VOID PepFlushLocked(_In_ WDFDEVICE Device, _In_ BOOLEAN ZwFlush);

/* ------------------------------------------------------------------ 3.0.0.32 (§10.32): модуль сну M0 (лише gSlp0.On) */

/* REGISTER_DEVICE: лише читання вхідних полів ядра (як уже читає 3.0.0.31 для прийнятих), запис — у gSlp0. */
static VOID Slp0NoteReg(_In_ PPEP_REGISTER_DEVICE R, _In_ ULONG Why, _In_ ULONG Slot)
{
    const slp_wc *id = NULL;
    ULONG len = 0, comp = 0, fst = 0;

    if (!gSlp0.On) return;
    if (R->DeviceId != NULL && R->DeviceId->Buffer != NULL) {
        id = (const slp_wc *)R->DeviceId->Buffer;
        len = R->DeviceId->Length / sizeof(WCHAR);
    }
    if (R->Register != NULL) {
        comp = R->Register->ComponentCount;
        if (comp >= 1 && R->Register->Components[0] != NULL) fst = R->Register->Components[0]->IdleStateCount;
    }
    Slp0Reg(&gSlp0, Why, id, len, comp, fst, Slot);
}

static VOID Slp0PutStr(_In_ WDFKEY Key, _In_ PCWSTR Name, _In_reads_(Cch) WCHAR *Buf, _In_ ULONG Cch)
{
    UNICODE_STRING n, v;
    RtlInitUnicodeString(&n, Name);
    v.Buffer = Buf;
    v.Length = (USHORT)(Cch * sizeof(WCHAR));
    v.MaximumLength = v.Length;
    (VOID)WdfRegistryAssignUnicodeString(Key, &n, &v);
}

static ULONG Slp0Dec(_Out_writes_(11) WCHAR *B, _In_ ULONG V)
{
    WCHAR t[10];
    ULONG n = 0, i;
    do { t[n++] = (WCHAR)(L'0' + (V % 10)); V /= 10; } while (V != 0 && n < ARRAYSIZE(t));
    for (i = 0; i < n; i++) B[i] = t[n - 1 - i];
    return n;
}

/* Під gFlushLock (PepFlush). Рядки Reg пишемо один раз кожен (gSlp0RegDone), лічильники — щофлаш поза epoch/системним станом. */
static ULONG gSlp0RegDone = 0;

static VOID Slp0Flush(_In_ WDFKEY Key)
{
    ULONG a[SLP0_DEV_N], i, k, n, lim;
    LONG64 q[SLP0_LPI_N];
    WCHAR nm[16], v[SLP0_ID_CCH + 40];
    static const WCHAR pre[] = L"Pep_Slp_Reg";
    SLP0_REG *e;

    if (!gSlp0.On || !Slp0FlushOk(&gSlp0)) return;
    PutU(Key, L"Pep_Slp_On", 1UL);
    PutU(Key, L"Pep_Slp_Raw", (ULONG)gSlp0.Raw);
    PutU(Key, L"Pep_Slp_RegN", (ULONG)gSlp0.RegN);
    PutU(Key, L"Pep_Slp_PrepAcc", (ULONG)gPrepAcc);
    PutU(Key, L"Pep_Slp_PrepRejN", (ULONG)gPrepRej);
    PutU(Key, L"Pep_Slp_Veto", (ULONG)gSlp0.Veto);
    PutU(Key, L"Pep_Slp_LpiPreN0", (ULONG)gSlp0.LpiPreN0);
    PutU(Key, L"Pep_Slp_LpiCplN0", (ULONG)gSlp0.LpiCplN0);
    PutU(Key, L"Pep_Slp_LpiBad", (ULONG)gSlp0.LpiBad);
    PutU(Key, L"Pep_Slp_LpiCntLast", (ULONG)gSlp0.LpiCntLast);
    for (i = 0; i < SLP0_LPI_N; i++) a[i] = (ULONG)gSlp0.LpiPre[i];
    PutB(Key, L"Pep_Slp_LpiPre", a, sizeof(ULONG) * SLP0_LPI_N);
    for (i = 0; i < SLP0_LPI_N; i++) a[i] = (ULONG)gSlp0.LpiCpl[i];
    PutB(Key, L"Pep_Slp_LpiCpl", a, sizeof(ULONG) * SLP0_LPI_N);
    for (i = 0; i < SLP0_LPI_N; i++) q[i] = gSlp0.LpiAcc[i];
    PutB(Key, L"Pep_Slp_LpiAcc", q, sizeof(q));                /* 100 нс на індекс */
    PutU(Key, L"Pep_Slp_EpochOn", (ULONG)gSlp0.EpochOn);
    PutU(Key, L"Pep_Slp_EpochOff", (ULONG)gSlp0.EpochOff);
    PutU(Key, L"Pep_Slp_EpochRaw", (ULONG)gSlp0.EpochRaw);
    PutQ(Key, L"Pep_Slp_EpochAcc", gSlp0.EpochAcc);
    PutU(Key, L"Pep_Slp_SysEnter", (ULONG)gSlp0.SysEnter);
    PutU(Key, L"Pep_Slp_SysResume", (ULONG)gSlp0.SysResume);
    PutQ(Key, L"Pep_Slp_SysAcc", gSlp0.SysAcc);
    for (i = 0; i < SLP0_DEV_N; i++) a[i] = (ULONG)gSlp0.DevF0[i];
    PutB(Key, L"Pep_Slp_DevF0", a, sizeof(a));
    for (i = 0; i < SLP0_DEV_N; i++) a[i] = (ULONG)gSlp0.DevFx[i];
    PutB(Key, L"Pep_Slp_DevFx", a, sizeof(a));
    for (i = 0; i < SLP0_DEV_N; i++) a[i] = (ULONG)gSlp0.DevFLast[i];
    PutB(Key, L"Pep_Slp_DevFLast", a, sizeof(a));
    for (i = 0; i < SLP0_DEV_N; i++) a[i] = (ULONG)gSlp0.DevD[i];
    PutB(Key, L"Pep_Slp_DevD", a, sizeof(a));

    /* Pep_Slp_RegNN = "<код>:<ID>|c<компоненти>f<F-стани0>s<слот>" (код A/1..4 — pepslp0.h; слот 65535 — немає) */
    lim = ((ULONG)gSlp0.RegN < SLP0_MAX_REG) ? (ULONG)gSlp0.RegN : SLP0_MAX_REG;
    while (gSlp0RegDone < lim) {
        e = &gSlp0.Reg[gSlp0RegDone];
        if (InterlockedCompareExchange(&e->Ready, 1, 1) != 1) break;   /* ще пишеться */
        for (k = 0; pre[k] != 0; k++) nm[k] = pre[k];
        nm[k++] = (WCHAR)(L'0' + (gSlp0RegDone / 10) % 10);
        nm[k++] = (WCHAR)(L'0' + gSlp0RegDone % 10);
        nm[k] = 0;
        n = 0;
        v[n++] = (WCHAR)Slp0WhyChar(e->Why);
        v[n++] = L':';
        for (k = 0; k < SLP0_ID_CCH && e->Id[k] != 0; k++) v[n++] = (WCHAR)e->Id[k];
        v[n++] = L'|'; v[n++] = L'c'; n += Slp0Dec(&v[n], (ULONG)e->Comp);
        v[n++] = L'f'; n += Slp0Dec(&v[n], (ULONG)e->FStates0);
        v[n++] = L's'; n += Slp0Dec(&v[n], (ULONG)e->Slot);
        Slp0PutStr(Key, nm, v, n);
        gSlp0RegDone++;
    }
}

/* PepReadParameters (DriverEntry). Лише читання; відсутній / не DWORD => Raw 0xFFFFFFFF => On = 0. */
static VOID Slp0ReadParameters(_In_ WDFKEY Key)
{
    DECLARE_CONST_UNICODE_STRING(nS, L"SleepM0");
    ULONG v = 0;
    Slp0Init(&gSlp0, NT_SUCCESS(WdfRegistryQueryULong(Key, &nS, &v)) ? v : 0xFFFFFFFFUL);
}

/* 3.0.0.19 (рев'ю п.6): таймер, D0Exit і IRP_MJ_SHUTDOWN пишуть Device Parameters по черзі (PASSIVE, WDFWAITLOCK). */
static VOID PepFlush(_In_ WDFDEVICE Device, _In_ BOOLEAN ZwFlush)
{
    WDFWAITLOCK lk = gFlushLock;
    if (lk != NULL) WdfWaitLockAcquire(lk, NULL);
    PepFlushLocked(Device, ZwFlush);
    if (lk != NULL) WdfWaitLockRelease(lk);
}

static VOID PepFlushLocked(_In_ WDFDEVICE Device, _In_ BOOLEAN ZwFlush)
{
    WDFKEY key;
    ULONG i, known = 0, total = 0, active = 0, ppmTotal = 0;
    ULONG want[PEP_CPUS], cnt[PEP_NCNT];

    if (!NT_SUCCESS(WdfDeviceOpenRegistryKey(Device, PLUGPLAY_REGKEY_DEVICE, KEY_SET_VALUE,
                                             WDF_NO_OBJECT_ATTRIBUTES, &key))) return;

    PutU(key, L"Pep_Ver", PEP_VER);
    PutU(key, L"Pep_Build", PEP_BUILD);
    PutU(key, L"Pep_Ms", PepNowMs());
    PutU(key, L"Pep_Mode", gModeEff);                           /* ФАКТИЧНИЙ режим */
    PutU(key, L"Pep_ModeRaw", gMode);
    PutU(key, L"Pep_ModeSrc", gModeSrc);
    PutU(key, L"Pep_ModeNextRaw", gModeNextRaw);
    PutU(key, L"Pep_ModeE2Raw", gModeE2Raw);
    PutU(key, L"Pep_ModePepRaw", gModePepRaw);
    PutU(key, L"Pep_E2Ignored", gE2Ignored);
    PutU(key, L"Pep_E2On", (ULONG)gE2On);
    PutU(key, L"Pep_Discrete", gDiscrete);
    PutU(key, L"Pep_MaxIdx", ((ULONG)gMaxIdxPar[2] << 16) | ((ULONG)gMaxIdxPar[1] << 8) | gMaxIdxPar[0]);
    PutU(key, L"Pep_MaxIdxRaw", gMaxIdxRaw);
    PutU(key, L"Pep_TempSoft", gTempSoft);
    PutU(key, L"Pep_TempHard", gTempHard);
    /* 3.0.0.18 (§10.18.4): фактичні параметри обмежувача, підсумок буту, ротація */
    PutU(key, L"Pep_ThrMode", gThrMode);
    PutU(key, L"Pep_ThrModeRaw", gThrModeRaw);
    PutU(key, L"Pep_TempHyst", gTempHyst);
    PutU(key, L"Pep_TempMid", gTempMid);
    PutU(key, L"Pep_TempHigh", gTempHigh);
    PutU(key, L"Pep_ThrHoldS", gThrHoldS);
    PutU(key, L"Pep_ThrUpS", gThrUpS);
    PutU(key, L"Pep_ThrFloor", ((ULONG)gThrFloorPar[2] << 16) | ((ULONG)gThrFloorPar[1] << 8) | gThrFloorPar[0]);
    PutU(key, L"Pep_ThrFloorRaw", gThrFloorRaw);
    PutU(key, L"Pep_TsSet", gTsSet);
    PepSumFlush(key);
    PutU(key, L"Pep_Pin", (ULONG)gPinStatus);
    PutU(key, L"Pep_Reg", (ULONG)gRegStatus);
    PutU(key, L"Pep_PpmReg", (ULONG)gPpmStatus);
    PutU(key, L"Pep_Plugin", (gKernelInfo.Plugin != NULL) ? 1UL : 0UL);
    PutU(key, L"Pep_ReqWorker", (gKernelInfo.RequestWorker != NULL) ? 1UL : 0UL);
    PutU(key, L"Pep_AllowExtra", gExtraCount);
    PutU(key, L"Pep_MaxIrql", (ULONG)gMaxIrql);

    PutU(key, L"Pep_FailSafe", (ULONG)gFailSafe);
    PutU(key, L"Pep_FailMs", (ULONG)gFailMs);
    PutU(key, L"Pep_FailSrc", (ULONG)gFailSrc);
    PutU(key, L"Pep_SysStateCnt", (ULONG)gSysStateCnt);
    PutU(key, L"Pep_E1DiagN", gE1DiagN);
    PutU(key, L"Pep_E1DiagSt", (ULONG)gE1DiagSt);
    PutU(key, L"Pep_WroteMask", (ULONG)gWroteMask);
    PutU(key, L"Pep_RestoreRetry", (ULONG)gRestoreRetry);
    PutU(key, L"Pep_RestorePost", (ULONG)gRestorePost);
    PutU(key, L"Pep_StageAttempt", gStageAttempt);
    PutU(key, L"Pep_StageDone", gStageDone);
    PutU(key, L"Pep_StagePend", gStagePend);
    PutU(key, L"Pep_SkipMask", gSkipMask);
    PutU(key, L"Pep_SkipReason", gSkipReason);
    PutU(key, L"Pep_StageWrErr", (ULONG)gStageWrErr);
    PutU(key, L"Pep_StageWrLast", (ULONG)gStageWrLast);
    PutU(key, L"Pep_E2TryIdx", gTryPresent ? (((ULONG)gTryIdx[2] << 16) | ((ULONG)gTryIdx[1] << 8) | gTryIdx[0]) : 0xFFFFFFFFUL);
    PutU(key, L"Pep_E2OkIdx", gOkPresent ? (((ULONG)gOkIdx[2] << 16) | ((ULONG)gOkIdx[1] << 8) | gOkIdx[0]) : 0xFFFFFFFFUL);
    PutU(key, L"Pep_E2Fallback", gE2Fallback);
    PutU(key, L"Pep_E2FbReason", gE2FbReason);
    PutU(key, L"Pep_E2TryPend", gTryPend);
    PutU(key, L"Pep_E2OkConfirmed", gOkConfirmed);
    PutU(key, L"Pep_E2LmhBlock", gLmhBlock);
    PutU(key, L"Pep_E2Adv", (ULONG)gE2Adv);
    PutU(key, L"Pep_DelayS", gDelayS);
    PutU(key, L"Pep_HwDone", gHwDone ? 1UL : 0UL);
    PutU(key, L"Pep_DeferStop", gDeferStop);
    PutU(key, L"Pep_E2Arm", gArm);
    PutU(key, L"Pep_E2ArmOk", gArmOk);
    PutU(key, L"Pep_E2ArmSkip", gArmSkip);
    PutU(key, L"Pep_E2ArmAct", gArmAct);
    PutU(key, L"Pep_E2ArmCand", gArmCand ? 1UL : 0UL);
    PutU(key, L"Pep_E2ArmProbeN", gArmProbeN);
    PutU(key, L"Pep_E2ArmProbeSt", (ULONG)gArmProbeSt);
    PutU(key, L"Pep_E2ArmGateMs", gArmGateMs);
    PutU(key, L"Pep_E2ArmCapsMs", PepCapsMs());
    PutU(key, L"Pep_E2ArmOkNo", gArmOkNo);
    PutU(key, L"Pep_E2CapsPerfMs", PepCapsPerfMs());
    PutU(key, L"Pep_E2ArmDurable", gArmDurable ? 1UL : 0UL);
    PutU(key, L"Pep_E2ArmDurMs", gArmDurMs);
    PutU(key, L"Pep_E2ArmEntrySt", (ULONG)gArmEntrySt);
    PutU(key, L"Pep_E2ArmEntryPend", gArmEntryPend ? 1UL : 0UL);
    PutU(key, L"Pep_E2PerfSetOn0", (ULONG)gPerfSetOn0);
    PutU(key, L"Pep_E2ArmWhy12", gArmWhy12 ? 1UL : 0UL);
    PutU(key, L"Pep_E2ArmWhy14", gArmWhy14 ? 1UL : 0UL);   /* 3.0.0.17 (З3) */
    PutU(key, L"Pep_E2PreBarReq", (ULONG)gPreBarReq);
    PutU(key, L"Pep_E2PreBarLast", (ULONG)gPreBarLast);
    PutU(key, L"Pep_E2PreBarApplied", (ULONG)gPreBarApplied);
    PutU(key, L"Pep_E2PreBarAppIdx", (ULONG)gPreBarAppIdx);
    PutU(key, L"Pep_EarlyFlushN", gEarlyFlushN);
    PutU(key, L"Pep_EarlyFlushSt", (ULONG)gEarlyFlushSt);
    PutU(key, L"Pep_EarlyFlushOkMs", gEfOkMs);
    PutU(key, L"Pep_EarlyFlushFail", gEfFailN);
    PutU(key, L"Pep_StageWrPend", (ULONG)gStageWrPend);
    PutU(key, L"Pep_StageWrPendSt", (ULONG)gStageWrPendSt);
    PutU(key, L"Pep_StageTest", gStageTestSet ? gStageTest : 0xFFFFFFFFUL);
    PutU(key, L"Pep_StageTestIgn", gStageTestIgn);
    if (gStageTestSet && gStageTestIgn == 0) {
        PutU(key, L"Pep_FileOpenSt", (ULONG)gFileOpenSt);
        PutU(key, L"Pep_FileQuerySt", (ULONG)gFileQuerySt);
        PutU(key, L"Pep_FileRdSt", (ULONG)gFileRdSt);
        PutU(key, L"Pep_FileWrSt", (ULONG)gFileWrSt);
        PutU(key, L"Pep_FileFlSt", (ULONG)gFileFlSt);
        PutU(key, L"Pep_FileS0WrSt", (ULONG)gFileS0WrSt);
        PutU(key, L"Pep_FileS0FlSt", (ULONG)gFileS0FlSt);
        PutU(key, L"Pep_FileSeq", gFileSeq);
        PutU(key, L"Pep_FileErr", gFileErr);
        PutU(key, L"Pep_FileBootNo", gFileBootNo);
        PutU(key, L"Pep_FileSize", gFileSize);
        PutU(key, L"Pep_FileClosed", gFileClosed);
    }
    PutU(key, L"Pep_MapMask", gMapMask);
    PutU(key, L"Pep_MapRoFallback", gMapRoFallback);

    /* 3.0.0.14 (§10.14): kill-switch, оголошена шкала, dcvs_ctrl з DriverEntry, мітки UTC, відповіді 0x01 по CPU */
    PutU(key, L"Pep_Enable", gEnableRaw);
    PutU(key, L"Pep_EnableSt", (ULONG)gEnableSt);
    PutU(key, L"Pep_AdvTop", ((ULONG)gAdvTop[2] << 16) | ((ULONG)gAdvTop[1] << 8) | gAdvTop[0]);
    PutU(key, L"Pep_CoordKnown", gCoordKnown ? 1UL : 0UL);
    PutU(key, L"Pep_Coord", ((ULONG)gCoord[2] << 16) | ((ULONG)gCoord[1] << 8) | gCoord[0]);
    PutU(key, L"Pep_DcvsWhy", gDcvsWhy);
    PutB(key, L"Pep_DcvsEntry", gDcvsEntry, sizeof(gDcvsEntry));
    PutB(key, L"Pep_EnEntry", gEnEntry, sizeof(gEnEntry));
    PutQ(key, L"Pep_TsDrvEntry", gTsDrvEntry);
    PutQ(key, L"Pep_TsDevAdd", gTsDevAdd);
    PutQ(key, L"Pep_TsPofxPre", gTsPofxPre);
    PutQ(key, L"Pep_TsPofxPost", gTsPofxPost);
    PutQ(key, L"Pep_TsCaps", gTsCaps);
    PutQ(key, L"Pep_TsCapsPerf", gTsCapsPerf);
    PutQ(key, L"Pep_TsPerfCaps", gTsPerfCaps);
    PutQ(key, L"Pep_TsDiscStates", gTsDisc);
    PutQ(key, L"Pep_TsDomInfo", gTsDomInfo);
    PutQ(key, L"Pep_TsConstr", gTsConstr);
    PutQ(key, L"Pep_TsPerfSet", gTsPerfSet);
    PutQ(key, L"Pep_TsPerfSetState", gTsPerfSetState);
    PutQ(key, L"Pep_TsPerfCheck", gTsPerfCheck);
    PutQ(key, L"Pep_TsE2On", gTsE2On);
    {
        ULONG cc[PEP_CPUS], cn[PEP_CPUS];
        for (i = 0; i < PEP_CPUS; i++) {
            cc[i] = (ULONG)gCapsCpu[i];
            cn[i] = (ULONG)gCapsCpuN[i];
        }
        PutB(key, L"Pep_CapsCpu", cc, sizeof(cc));              /* 8 DWORD: 0x80000000 | perf<<8 | DiscreteCount */
        PutB(key, L"Pep_CapsCpuN", cn, sizeof(cn));             /* 8 DWORD: кількість 0x01 */
    }
    PutU(key, L"Pep_PerfCapsMask", (ULONG)gPerfCapsMask);
    PutU(key, L"Pep_DiscMask", (ULONG)gDiscMask);
    PutU(key, L"Pep_DomInfoMask", (ULONG)gDomInfoMask);
    PutU(key, L"Pep_ConstrMask", (ULONG)gConstrMask);
    PutU(key, L"Pep_DiscCntIn", (ULONG)gDiscCntIn);
    PutU(key, L"Pep_DiscCntBad", (ULONG)gDiscCntBad);
    /* 3.0.0.16 (§10.16.5): feedback-лічильник (0x09/0x0A) і перевірка шкали */
    PutQ(key, L"Pep_TsFbQry", gTsFbQry);
    PutQ(key, L"Pep_TsFbRead", gTsFbRead);
    PutU(key, L"Pep_FbQryMask", (ULONG)gFbQryMask);
    PutU(key, L"Pep_FbQryRej", (ULONG)gFbQryRej);
    PutU(key, L"Pep_FbQryCntIn", (ULONG)gFbQryCntIn);
    PutU(key, L"Pep_FbQryRate", (ULONG)gFbQryRate);
    PepFbFlush(key);                                            /* 3.0.0.17 (§10.17.4): per-CPU 0x0A */
    PutU(key, L"Pep_FbReadLast", (ULONG)gFbReadLast);
    PutU(key, L"Pep_FbReadMask", (ULONG)gFbReadMask);
    PutU(key, L"Pep_MhzBad", gMhzBad);
    PutU(key, L"Pep_MhzBadAt", gMhzBadAt);
    PepUnkFlush(key);                                           /* 3.0.0.15 (§10.15) */

    /* R1 / R2 / LMh по доменах */
    for (i = 0; i < EPSS_DOMAINS; i++) {
        const PEP_DOM *D = &gDom[i];
        PutUD(key, i, L"_En", D->En);
        if (gModeEff & PM_R1) {
            if (D->Rows > 0 && D->Rows <= EPSS_ROWS_MAX) PutBD(key, i, L"_ResS", gResS[i], D->Rows * sizeof(ULONG));
            PutUD(key, i, L"_ResIdxMis", gResMis[i]);
            PutUD(key, i, L"_Dcvs", D->Dcvs);
            PutUD(key, i, L"_State", D->State);
            PutUD(key, i, L"_Perf", D->Perf);
            PutUD(key, i, L"_Safe", D->Safe[0]);
            PutBD(key, i, L"_SafeCores", D->Safe, sizeof(D->Safe));
            PutUD(key, i, L"_LmhReq", (ULONG)D->LmhReq);
            PutUD(key, i, L"_LmhL", (ULONG)D->LmhL);
        }
        if (gModeEff & PM_R2) {
            PutBD(key, i, L"_Lut", D->Lut, sizeof(D->Lut));
            PutBD(key, i, L"_Vlut", D->Vlut, sizeof(D->Vlut));
            PutUD(key, i, L"_Rows", D->Rows);
            PutUD(key, i, L"_LutOk", D->LutOk ? 1UL : 0UL);
            PutUD(key, i, L"_LutMatch", D->LutMatch ? 1UL : 0UL);
            PutUD(key, i, L"_RowsRead", D->RowsRead);
            PutUD(key, i, L"_LutErr", D->LutErr);
        }
        if (gModeEff & PM_E2) {
            PutUD(key, i, L"_MaxIdxEff", D->MaxIdx);
            PutUD(key, i, L"_SoftIdx", D->SoftIdx);
            PutUD(key, i, L"_TryRunS", gTryRunS[i]);
            PutUD(key, i, L"_TryRealS", gTryRealS[i]);
            PutUD(key, i, L"_TryLmhS", gTryLmhS[i]);
            PutUD(key, i, L"_Cap", (ULONG)D->Cap);
            PutUD(key, i, L"_LastIdx", (ULONG)D->LastIdx);
            PutUD(key, i, L"_CapMin", gCapMin[i]);                /* 3.0.0.18; 255 — стелі не було */
            PutUD(key, i, L"_CapDn", gCapDn[i]);
            PutUD(key, i, L"_CapUp", gCapUp[i]);
            PutUD(key, i, L"_FloorEff", (gThrFloorPar[i] < D->MaxIdx) ? gThrFloorPar[i] : D->MaxIdx);
        }
    }
    if (gModeEff & PM_R1) {
        PutU(key, L"Pep_LmhDiffCnt", (ULONG)gLmhDiffCnt);
        PutU(key, L"Pep_LmhMaxDiff", (ULONG)gLmhMaxDiff);
    }
    if (gModeEff & PM_R2) {
        PutB(key, L"Pep_Ts0Raw", gTsRaw[0], sizeof(gTsRaw[0]));
        PutB(key, L"Pep_Ts1Raw", gTsRaw[1], sizeof(gTsRaw[1]));
        PutU(key, L"Pep_Tlast", (ULONG)gTlast);
        PutU(key, L"Pep_TmaxDC", (ULONG)gTmaxDC);
        PutU(key, L"Pep_TsBad", (ULONG)gTsBad);
        PutU(key, L"Pep_TsBadSensor", (ULONG)gTsBadSensor);
        PutU(key, L"Pep_ThrState", (ULONG)gThrState);
        PutU(key, L"Pep_ThrSoftCnt", (ULONG)gThrSoftCnt);
        PutU(key, L"Pep_ThrHardCnt", (ULONG)gThrHardCnt);
        PutU(key, L"Pep_ThermStale", (ULONG)gThermStale);
        PutU(key, L"Pep_TsBadRun", (ULONG)gTsBadRun);
        /* 3.0.0.18 */
        PutU(key, L"Pep_TlastOld", (ULONG)gTlastOld);
        PutU(key, L"Pep_TsXBad", (ULONG)gTsXBad);
        {
            ULONG td[EPSS_DOMAINS];
            for (i = 0; i < EPSS_DOMAINS; i++) td[i] = (ULONG)gTsDom[i];
            PutB(key, L"Pep_TsDom", td, sizeof(td));             /* 3 DWORD: silver, gold, prime */
        }
        PutU(key, L"Pep_ThrRev", gThr.Rev);
        PutU(key, L"Pep_ThrLatch", (ULONG)gThr.Latch);
        PutU(key, L"Pep_ThrCapS", gThrCapS);
        PutU(key, L"Pep_ThrHardS", gThrHardS);
        PutB(key, L"Pep_ThrTBand", gThrTBand, sizeof(gThrTBand));
        PutB(key, L"Pep_ThrRing", gRing, sizeof(gRing));
        PutU(key, L"Pep_ThrRingPos", gRingPos);
    }

    /* CPU / PPM */
    if (gModeEff & PM_E1) {
        PutU(key, L"Pep_CpuMask", (ULONG)gCpuMask);
        PutU(key, L"Pep_CpuRej", (ULONG)gCpuRej);
        PutU(key, L"Pep_CpuDup", (ULONG)gCpuDup);
        PutU(key, L"Pep_CpuRegComp", (ULONG)gCpuRegComp);
        for (i = 0; i < PEP_NCNT; i++) cnt[i] = (ULONG)gPpmCnt[i];
        cnt[PEP_NOTIFY_PPM_FEEDBACK_READ] += PepFbSum(FIELD_OFFSET(PEP_FBPC, Ok)) +
                                             PepFbSum(FIELD_OFFSET(PEP_FBPC, Rej));   /* 3.0.0.17: 0x0A — з per-CPU */
        for (i = 0; i < PEP_NCNT; i++) ppmTotal += cnt[i];
        PutB(key, L"Pep_PpmCnt", cnt, sizeof(cnt));             /* REG_BINARY: 64 DWORD, індекс = ID сповіщення */
        PutU(key, L"Pep_PpmTotal", ppmTotal + (ULONG)gPpmHigh);
        PutU(key, L"Pep_PpmHigh", (ULONG)gPpmHigh);
        PutU(key, L"Pep_PpmLastId", (ULONG)gPpmLastId);
        PutU(key, L"Pep_PpmMaxIrql", ((ULONG)gPpmMaxIrql > PepFbMaxIrql()) ? (ULONG)gPpmMaxIrql : PepFbMaxIrql());
        PutU(key, L"Pep_PpmNoDev", (ULONG)gPpmNoDev);
        PutU(key, L"Pep_CapsPerf", (ULONG)gCapsPerf);
        PutU(key, L"Pep_PerfSetCnt", (ULONG)gPerfSetCnt);
        PutU(key, L"Pep_PerfSetIrql", (ULONG)gPerfSetIrql);
        PutU(key, L"Pep_PerfWrites", (ULONG)gPerfWrites);
        PutU(key, L"Pep_PerfLastDes", (ULONG)gPerfLastDes);
        PutU(key, L"Pep_PerfLastMin", (ULONG)gPerfLastMin);
        PutU(key, L"Pep_PerfLastMax", (ULONG)gPerfLastMax);
        PutU(key, L"Pep_PerfLastIdx", (ULONG)gPerfLastIdx);
        PutU(key, L"Pep_PerfStateLast", (ULONG)gPerfStateLast);
        for (i = 0; i < PEP_CPUS; i++) want[i] = (ULONG)gCpuWant[i];
        PutB(key, L"Pep_CpuWant", want, sizeof(want));
    }

    /* v2 */
    PutU(key, L"Pep_PrepAcc", (ULONG)gPrepAcc);
    PutU(key, L"Pep_PrepRej", (ULONG)gPrepRej);
    PutU(key, L"Pep_DevAccepted", (ULONG)gDevAcc);
    PutU(key, L"Pep_DevRejected", (ULONG)gDevRej);
    PutU(key, L"Pep_NoSlot", (ULONG)gNoSlot);
    PutU(key, L"Pep_BadHandle", (ULONG)gBadHandle);
    PutU(key, L"Pep_NullData", (ULONG)gNullData);
    for (i = 0; i < PEP_MAX_DEV; i++) active += (gDev[i].InUse != 0) ? 1UL : 0UL;
    PutU(key, L"Pep_DevActive", active);

    PutU(key, L"Pep_RegComp", (ULONG)gRegComp);
    PutU(key, L"Pep_RegFlags", (ULONG)gRegFlags);
    PutU(key, L"Pep_RegFStates", (ULONG)gRegFStates);
    PutU(key, L"Pep_DState", (ULONG)gDState);
    PutU(key, L"Pep_DStateCpl", (ULONG)gDStateCpl);
    PutU(key, L"Pep_IdleLast", (ULONG)gIdleLast);

    PutU(key, L"Pep_PerfReg", (ULONG)gPerfReg);
    PutU(key, L"Pep_PerfRegDrv", (ULONG)gPerfRegDrv);
    PutU(key, L"Pep_PerfSets", (ULONG)gPerfSets);
    PutU(key, L"Pep_PerfStates0", (ULONG)gPerfStates0);
    PutU(key, L"Pep_PerfUnitType0", (ULONG)gPerfUnitType0);
    PutU(key, L"Pep_PerfReq", (ULONG)gPerfReq);
    PutU(key, L"Pep_PerfReqLast", (ULONG)gPerfReqLast);
    PutU(key, L"Pep_PerfQry", (ULONG)gPerfQry);
    PutU(key, L"Pep_PwrCtl", (ULONG)gPwrCtl);
    PutU(key, L"Pep_PwrCtlGuid", (ULONG)gPwrCtlGuid);

    for (i = 0; i < ARRAYSIZE(gCntNames); i++) {
        PutU(key, gCntNames[i].Name, (ULONG)gCnt[gCntNames[i].Id]);
        known += (ULONG)gCnt[gCntNames[i].Id];
    }
    for (i = 0; i < PEP_NCNT; i++) total += (ULONG)gCnt[i];
    PutU(key, L"Pep_N_Total", total + (ULONG)gCntHigh);
    PutU(key, L"Pep_N_Other", total - known + (ULONG)gCntHigh);
    PutU(key, L"Pep_N_LastHighId", (ULONG)gLastHighId);

    PutS(key, L"Pep_LastAcc", gLastAcc);
    PutS(key, L"Pep_LastRej", gLastRej);
    for (i = 0; i < PEP_SEEN; i++) {
        PutS(key, gSeenPrepNames[i], gSeenPrep[i]);
        PutS(key, gSeenRegNames[i], gSeenReg[i]);
    }
    for (i = 0; i < PEP_WATCH; i++) PutS(key, gWatchNames[i], gWatchId[i]);

    Se6Flush(key);                                              /* 3.0.0.19 */
    QcFlush(key);                                               /* 3.0.0.22 */
    RpFlush(key);                                               /* 3.0.0.25 */
    TscFlush(key);                                              /* 3.0.0.26 */
    EpsFlush(key);                                              /* 3.0.0.27 */
    AdFlush(key);                                               /* 3.0.0.28 */
    if (gSlp0.On) Slp0Flush(key);                               /* 3.0.0.32 */
    if (gBcm.On) BcmFlush(key);                                 /* 3.0.0.33 */
    if (gSlg.On) SlgFlush(key);                                 /* 3.0.0.34 */

    if (ZwFlush) InterlockedExchange(&gSe6LastZwSt, (LONG)ZwFlushKey(WdfRegistryWdmGetHandle(key)));   /* 3.0.0.21 */
    WdfRegistryClose(key);
}

/* ------------------------------------------------------------------ діагностика E1 у Parameters (PASSIVE) */

static VOID PepRegU(_In_ WDFKEY Key, _In_ PCWSTR Name, _In_ ULONG V, _Inout_ NTSTATUS *St)
{
    UNICODE_STRING n;
    NTSTATUS st;

    RtlInitUnicodeString(&n, Name);
    st = WdfRegistryAssignULong(Key, &n, V);
    if (!NT_SUCCESS(st) && NT_SUCCESS(*St)) *St = st;
}

/* Усі E1_Last* одним відкриттям ключа + один ZwFlushKey. Why: 1 = 60 с, 2 = 30 с, 3 = зміна FailSafe/ENTER_SYSTEM_STATE,
 * 4 = D0Exit. Перший запис у бут збільшує E1_LastBoot. */
static VOID PepE1DiagWrite(_In_ ULONG Why)
{
    WDFKEY key;
    UNICODE_STRING n;
    NTSTATUS st, w = STATUS_SUCCESS;
    ULONG64 ids = 0;
    ULONG i, fs, fsMs, boot;
    LONG64 now = (LONG64)KeQueryInterruptTime();

    if (!gE1Diag || KeGetCurrentIrql() != PASSIVE_LEVEL) return;
    for (i = 0; i < PEP_NCNT && i < 64; i++) {
        if (gPpmCnt[i] != 0) ids |= 1ULL << i;
    }
    fs = (ULONG)gFailSafe;
    fsMs = PEP_ST_NONE_E1;
    if (fs != 0) {
        LONG64 ms = (LONG64)(ULONG)gFailMs - gDrvStart / 10000;
        fsMs = (ms < 0) ? 0UL : (ULONG)ms;
    }
    if (InterlockedCompareExchange(&gE1BootDone, 1, 0) == 0) gE1BootPrev++;
    boot = gE1BootPrev;

    st = WdfDriverOpenParametersRegistryKey(WdfGetDriver(), KEY_READ | KEY_WRITE, WDF_NO_OBJECT_ATTRIBUTES, &key);
    if (NT_SUCCESS(st)) {
        PepRegU(key, L"E1_LastBoot", boot, &w);
        PepRegU(key, L"E1_LastBuild", PEP_BUILD, &w);
        PepRegU(key, L"E1_LastMode", gModeEff, &w);
        PepRegU(key, L"E1_LastPinSt", (ULONG)gPinStatus, &w);
        PepRegU(key, L"E1_LastPpmSt", (ULONG)gPpmStatus, &w);
        PepRegU(key, L"E1_LastFbSt", (ULONG)gFbStatus, &w);   /* 0xFFFFFFFF — fallback DPM-only не було */
        PepRegU(key, L"E1_LastFs", fs, &w);
        PepRegU(key, L"E1_LastFsMs", fsMs, &w);               /* мс від DriverEntry до першого FailSafe */
        PepRegU(key, L"E1_LastFsId", (ULONG)gFailSrc, &w);    /* 0x1xx PPM, 0x2xx DPM, 0 — не колбек */
        PepRegU(key, L"E1_LastUpS", (ULONG)(now / 10000000), &w);
        PepRegU(key, L"E1_LastDrvS", (ULONG)((now - gDrvStart) / 10000000), &w);
        PepRegU(key, L"E1_LastWhy", Why, &w);
        PepRegU(key, L"E1_LastSysSt", (ULONG)gSysStateCnt, &w);
        PepRegU(key, L"E1_LastSysIrql", (ULONG)gSysStateIrql, &w);
        PepRegU(key, L"E1_LastPpmHigh", (ULONG)gPpmHigh, &w);
        PepRegU(key, L"E1_LastStWrErr", (ULONG)gStageWrErr, &w);     /* невдалі записи Stage_x і E2_x (у т.ч. Done E1) */
        PepRegU(key, L"E1_LastStWrSt", (ULONG)gStageWrLast, &w);
        PepRegU(key, L"E1_LastWrPend", (ULONG)gStageWrPend, &w);    /* записи DriverEntry, відкладені до раннього flush */
        PepRegU(key, L"E1_LastEfMs", gEfOkMs, &w);                  /* перший успішний ранній flush, мс від DriverEntry */
        PepRegU(key, L"E1_LastEfFail", gEfFailN, &w);
        PepRegU(key, L"E1_LastDone", gStageDone, &w);
        PepRegU(key, L"E1_LastPpmIdle", (ULONG)(gPpmCnt[PEP_NOTIFY_PPM_IDLE_EXECUTE] + gPpmCnt[PEP_NOTIFY_PPM_IDLE_PRE_EXECUTE]), &w);
        RtlInitUnicodeString(&n, L"E1_LastPpmIds");             /* біт i = приходило PPM-сповіщення з ID i (0x00..0x3F) */
        st = WdfRegistryAssignValue(key, &n, REG_QWORD, sizeof(ids), &ids);
        if (!NT_SUCCESS(st) && NT_SUCCESS(w)) w = st;
        st = ZwFlushKey(WdfRegistryWdmGetHandle(key));
        if (!NT_SUCCESS(st) && NT_SUCCESS(w)) w = st;
        WdfRegistryClose(key);
    } else {
        w = st;
    }
    gE1DiagSt = w;
    gE1DiagN++;
    gE1DiagLast = now;
    gE1DiagFs = fs;
    gE1DiagSys = (ULONG)gSysStateCnt;
}

/* Таймер: перший тік після 60 с від DriverEntry, далі раз на 30 с і при зміні FailSafe / ENTER_SYSTEM_STATE. */
static VOID PepE1DiagTick(VOID)
{
    LONG64 now = (LONG64)KeQueryInterruptTime();

    if (!gE1Diag || now - gDrvStart < PEP_CONFIRM_100NS) return;
    if (gE1BootDone == 0) {
        PepE1DiagWrite(1);
    } else if (InterlockedExchange(&gE1DiagNow, 0) != 0 || (ULONG)gFailSafe != gE1DiagFs ||
               (ULONG)gSysStateCnt != gE1DiagSys) {
        PepE1DiagWrite(3);
    } else if (now - gE1DiagLast >= (LONG64)((gProd != 0) ? gProdFlushMin * 60UL : 30UL) * 10 * 1000 * 1000) {
        PepE1DiagWrite(2);                                    /* 3.0.0.22: ProdProfile => раз на ProdFlushMin хв */
    }
}

/* ------------------------------------------------------------------ дослід E1 файлом (PASSIVE) */

static ULONG PepCrc32(_In_reads_bytes_(Len) const UCHAR *P, _In_ ULONG Len)
{
    ULONG crc = 0xFFFFFFFFUL, i, k;
    for (i = 0; i < Len; i++) {
        crc ^= P[i];
        for (k = 0; k < 8; k++) crc = (crc >> 1) ^ (0xEDB88320UL & (0UL - (crc & 1UL)));
    }
    return ~crc;
}

static VOID PepStgFill(_In_ ULONG Magic, _In_ ULONG Seq, _In_ ULONG S0, _In_ ULONG S1, _In_ ULONG S2, _In_ ULONG S3)
{
    PEP_STG_REC *r = (PEP_STG_REC *)gFileBuf;
    LARGE_INTEGER t;

    RtlZeroMemory(gFileBuf, PEP_STG_SECTOR);
    KeQuerySystemTimePrecise(&t);
    r->Magic = Magic;
    r->Ver = 1;
    r->BootNo = gFileBootNo;
    r->Seq = Seq;
    r->ITime = KeQueryInterruptTime();
    r->STime = (ULONG64)t.QuadPart;
    r->St[0] = S0;
    r->St[1] = S1;
    r->St[2] = S2;
    r->St[3] = S3;
    r->Build = PEP_BUILD;
    r->Crc = PepCrc32(gFileBuf, FIELD_OFFSET(PEP_STG_REC, Crc));
}

/* Один вирівняний сектор з gFileBuf + ZwFlushBuffersFile. Статуси — у gFileWrSt/gFileFlSt. */
static BOOLEAN PepStgWrite(_In_ ULONG Off)
{
    IO_STATUS_BLOCK io;
    LARGE_INTEGER off;
    NTSTATUS st;

    off.QuadPart = Off;
    st = ZwWriteFile(gFile, NULL, NULL, NULL, &io, gFileBuf, PEP_STG_SECTOR, &off, NULL);
    if (NT_SUCCESS(st) && io.Information != PEP_STG_SECTOR) st = STATUS_END_OF_FILE;
    gFileWrSt = st;
    if (!NT_SUCCESS(st)) {
        gFileErr++;
        return FALSE;
    }
    st = ZwFlushBuffersFile(gFile, &io);
    gFileFlSt = st;
    if (!NT_SUCCESS(st)) {
        gFileErr++;
        return FALSE;
    }
    return TRUE;
}

/* Викликати під gFileMx. */
static VOID PepStgCloseLocked(VOID)
{
    gFileLoop = FALSE;
    if (gFile != NULL) {
        (VOID)ZwClose(gFile);
        gFile = NULL;
        gFileClosed++;
    }
    if (gFileBuf != NULL) {
        ExFreePoolWithTag(gFileBuf, PEP_POOL_TAG);
        gFileBuf = NULL;
    }
}

static VOID PepStgClose(VOID)
{
    if (!gStageTestSet || gStageTestIgn != 0) return;
    (VOID)KeWaitForSingleObject(&gFileMx, Executive, KernelMode, FALSE, NULL);
    PepStgCloseLocked();
    (VOID)KeReleaseMutex(&gFileMx, FALSE);
}

/* 3.0.0.14: PepStgStart (відкриття файлу в DriverEntry) видалено — boot-start; дослід вимкнено (Pep_StageTestIgn=3). */

/* Таймер: сектор 1 раз на 1 с протягом 600 с від DriverEntry (seq 1..600), потім закрити. */
static VOID PepStgTick(VOID)
{
    LONG prevWr, prevFl;

    if (!gFileLoop) return;
    (VOID)KeWaitForSingleObject(&gFileMx, Executive, KernelMode, FALSE, NULL);
    if (gFileLoop && gFile != NULL && gFileBuf != NULL) {
        if (gFileSeq < PEP_STG_SEQ_MAX &&
            (LONG64)KeQueryInterruptTime() - gDrvStart < (LONG64)PEP_STG_SEQ_MAX * 10 * 1000 * 1000) {
            prevWr = gFileWrSt;
            prevFl = gFileFlSt;
            PepStgFill(PEP_STG_MAGIC1, gFileSeq + 1, (ULONG)gFileS0WrSt, (ULONG)gFileS0FlSt, (ULONG)prevWr, (ULONG)prevFl);
            if (PepStgWrite(PEP_STG_SECTOR)) {
                gFileSeq++;
            } else if (gFileErr >= 10) {
                PepStgCloseLocked();                          /* не мучимо диск */
            }
            InterlockedExchange(&gDirty, 1);
        } else {
            PepStgCloseLocked();
        }
    }
    (VOID)KeReleaseMutex(&gFileMx, FALSE);
}

/* 3.0.0.7: відкладена ініціалізація (PASSIVE, таймер, >= PepDelayS після DriverEntry — після ініціалізації реєстру,
 * тож Attempt + ZwFlushKey справді на диску). Порядок кожного етапу: Attempt+flush -> (лише при успіху) дія -> Done+flush. */
static VOID PepDeferredInit(VOID)
{
    ULONG stop = (ULONG)gFailSafe & (FS_D0EXIT | FS_SYSSTATE | FS_UNLOAD);

    gHwTime = (LONG64)KeQueryInterruptTime();
    /* С-2: система вже вимикається / засинає / драйвер вивантажується => ні MMIO, ні Attempt R1/R2. */
    if (stop != 0) {
        ULONG hw = gModeEff & (PM_R1 | PM_R2);
        gDeferStop = stop;
        if (hw != 0) {
            gModeEff &= ~hw;
            gSkipMask |= hw;
            gSkipReason |= hw << 24;
        }
        PepStageDeps();
        InterlockedExchange(&gFlushNow, 1);
        return;
    }
    if ((gModeEff & (PM_R1 | PM_R2)) != 0) PepHwInit();       /* R1: Attempt -> EPSS -> Done; R2: Attempt -> LUT */
    if ((gModeEff & PM_R2) != 0) {
        PepThermal();                                          /* перше читання TSENS */
        PepStageEnd(PM_R2);                                    /* LUT + TSENS прочитано й перевірено */
    }
    PepStageDeps();                                            /* R1/R2 випали => E2 теж */
    /* 3.0.0.13: бут з Arm=1 — бар'єр частоти. Не ON (без PPM / запис Arm=2 у DriverEntry не вдався) => без E2;
     * ON, але Arm=2 до цього моменту не став durable (PepArmGate) => E2 цього буту вимкнено (ArmSkip=13). PERF_SET далі
     * лише відповідає: без gE2On і RW-відображення запису немає. */
    if (gArmCand) {
        if (gE2Adv != PEP_ADV_ON && gArmSkip == 0) gArmSkip = 7;
        if (gE2Adv == PEP_ADV_ON && !gArmDurable && gArmSkip == 0) gArmSkip = 13;
        if ((gE2Adv != PEP_ADV_ON || !gArmDurable) && (gModeEff & PM_E2) != 0) {
            gModeEff &= ~PM_E2;
            gSkipMask |= PM_E2;
            gSkipReason |= ((gE2Adv != PEP_ADV_ON) ? 0x01UL : 0x08UL) << 24;
        }
    }
    /* С-1: перше оголошення (ArmOk != 1) — durable Arm=2 (реєстр уже ініціалізовано) ДО E2Init. Не вдалось => без E2.
     * 3.0.0.11: сюди доходить лише бут, де ворота вже записали durable Arm=2; тут — повтор і свіжий gArmT2.
     * 3.0.0.13: виконується і при ArmSkip=13 (E2 вже вимкнено) — лише ще раз Arm=2 на диск (безпечний бік). */
    if (gE2Adv == PEP_ADV_ON && gArmOk != 1) {
        if (NT_SUCCESS(PepParamPutU(L"E2_Arm", 2))) {
            gArmT2 = (LONG64)KeQueryInterruptTime();
            gArmAct |= 4;
        } else if ((gModeEff & PM_E2) != 0) {
            gModeEff &= ~PM_E2;
            gSkipMask |= PM_E2;
            gSkipReason |= 0x80UL << 24;
            gArmSkip = 3;
        }
    }
    if ((gModeEff & PM_E2) != 0) PepE2Init();                 /* TryIdx+flush -> Attempt E2+flush -> RW-map -> gE2On */
    InterlockedExchange(&gFlushNow, 1);
}

_Use_decl_annotations_
VOID PepEvtTimer(WDFTIMER Timer)
{
    /* PASSIVE_LEVEL (ExecutionLevel таймера); одноразовий, переозброюємо самі. */
    BOOLEAN hw = ((gModeEff & (PM_R1 | PM_R2)) != 0);
    BOOLEAN zw, ring, now;
    ULONG d;
    KIRQL old;

    gTick++;
    Se6Tick();                                                 /* 3.0.0.19: інкремент Se6_Tries => durable */
    QcTick((WDFDEVICE)WdfTimerGetParentObject(Timer));         /* 3.0.0.22: параметри на льоту, WLAN_EN, 4a0, UAR7 */
    RpTick();                                                  /* 3.0.0.25: RpmhMode=0 => одразу вихід */
    AdTick();                                                  /* 3.0.0.28: AdspMode=0 => одразу вихід */
    PepStgTick();
    PepE1DiagTick();
    PepArmGate();                                              /* 3.0.0.11 (К-2): лише бут з Arm=1, до PepDelayS */
    /* К-1: записи в Parameters з DriverEntry (Attempt E1, Arm=2) могли не дійти до диска — флашимо щотіку до PepDelayS. */
    /* до PepDelayS, а якщо жоден ранній flush ще не вдався — і далі, доки не вдасться */
    if (gEarlyFlush && (!gHwDone || gEfOkMs == 0xFFFFFFFFUL)) {
        gEarlyFlushSt = PepParamFlush();
        gEarlyFlushN++;
        if (!NT_SUCCESS(gEarlyFlushSt)) {
            gEfFailN++;
        } else if (gEfOkMs == 0xFFFFFFFFUL) {
            gEfOkMs = (ULONG)(((LONG64)KeQueryInterruptTime() - gDrvStart) / 10000);
            InterlockedExchange(&gE1DiagNow, 1);              /* E1_LastEfMs — одразу */
        }
    }
    if (!gHwDone && (LONG64)KeQueryInterruptTime() - gDrvStart >= (LONG64)gDelayS * 10 * 1000 * 1000) {
        gHwDone = TRUE;
        PepDeferredInit();
    }
    PepArmWhyTick();
    if (gHwDone) {                                             /* до цього — жодного MMIO EPSS/TSENS */
        PepThermal();
        PepLmh();
        TscTick();                                             /* 3.0.0.26: стеля TSENS-капу ДО запису цього тіку */
        EpsTick();                                             /* 3.0.0.27: EpssMode=0 => одразу вихід; пише лише без E2 */
        if (gBcm.On) BcmTick();                                /* 3.0.0.33: DDR/BCM (TCS1), BcmMode=0 => не кличеться */
        if (gSlg.On) SstTick();                                /* 3.0.0.34: M1, лише читання; SlpStats=0 => одразу вихід */
    }

    /* E2: щосекунди переписуємо цільовий індекс з поточною стелею (теплова стеля діє одразу, гонки виправляються).
     * К1(2): секція запису на DISPATCH_LEVEL — fail-safe з <= DISPATCH на цьому CPU її не перерве. */
    if (gE2On != 0) {
        KeRaiseIrql(DISPATCH_LEVEL, &old);
        InterlockedIncrement(&gInFlight);
        if (gFailSafe == 0) {
            for (d = 0; d < EPSS_DOMAINS; d++) PepApplyDomain(d, TRUE);   /* з пост-перевіркою gFailSafe */
            /* 3.0.0.13: перший тік після gE2On застосував останні запити до бар'єра (уже обрізані PepDomCap) */
            if (gPreBarAppIdx == -1 && gFailSafe == 0) {
                ULONG pk = 0;
                for (d = 0; d < EPSS_DOMAINS; d++) pk |= ((ULONG)gDom[d].LastIdx & 0xFFUL) << (8 * d);
                InterlockedExchange(&gPreBarAppIdx, (LONG)pk);
                if (InterlockedCompareExchange(&gPreBarReq, 0, 0) > 0) InterlockedExchange(&gPreBarApplied, 1);
            }
        }
        InterlockedDecrement(&gInFlight);
        KeLowerIrql(old);
    }
    TscVerify();                                               /* 3.0.0.26: readback +0x320 (лише читання) і відкат */

    PepStageTick();                                            /* Done E1/E2, підтвердження E2_OkIdx (PASSIVE) */
    PepArmWhy12(FALSE);                                        /* 3.0.0.13 (З2): лише діагностика */

    /* К1(3): після fail-safe ще PEP_RESTORE_RETRY тіків ідемпотентно переписуємо безпечні індекси (поза секцією),
     * щоб закрити будь-яку гонку із записом, що встиг після відновлення. */
    if (gFailSafe != 0 && gWroteMask != 0 && gRestoreRetry < PEP_RESTORE_RETRY) {
        for (d = 0; d < EPSS_DOMAINS; d++) {
            if ((gWroteMask & (1L << d)) != 0) PepHwRestore(d);
        }
        InterlockedIncrement(&gRestoreRetry);
    }

    /* 3.0.0.34 M2: стандбай без активних модулів керування => без флашу (gFlushNow/gDirty лишаються до першого звичайного
     * тіку), наступний тік через 30 с. SlpQuiet=0 => SlqQuiet не кличеться. */
    if (gSlg.On && SlqQuiet()) {
        (VOID)WdfTimerStart(Timer, WDF_REL_TIMEOUT_IN_MS(SLQ_TICK_MS));
        return;
    }
    now = (InterlockedExchange(&gFlushNow, 0) != 0);
    ring = (gSe6On != 0 && Se6RingDirty()) || QcRingsDirty();   /* 3.0.0.22: + Pcie_Ring / Uar7_Ring */
    if (gProd != 0) {
        /* 3.0.0.22 ProdProfile=1: Device Parameters лише на подію (gFlushNow) або раз на ProdFlushMin хв (тоді ж
         * ZwFlushKey); нові події кілець -- не частіше QC_PROD_RING_S; Se6RingZw не діє; перший флаш буту -- одразу. */
        ULONG since = gTick - gProdLastTick;
        BOOLEAN per = (gProdFlushN == 0) || (since >= gProdFlushMin * 60UL);
        zw = now || per;
        if (zw || (ring && since >= QC_PROD_RING_S)) {
            gProdLastTick = gTick;
            gProdFlushN++;
            (VOID)InterlockedExchange(&gDirty, 0);
            PepFlush((WDFDEVICE)WdfTimerGetParentObject(Timer), zw);
        }
    } else {
        zw = now || (hw && (gTick % PEP_ZWFLUSH_TICKS) == 0);
        /* 3.0.0.21: нові події в кільці UAR7 => флаш цього ж тіку (1 с); Se6RingZw=1 => і ZwFlushKey (поки NoGate або
         * перші 600 с буту). */
        if ((gSe6On != 0 && Se6RingDirty()) && gSe6RingZw == 1 && !zw && (gSe6NoGate == 1 || PepNowMs() < 600000UL)) {
            zw = TRUE;
            InterlockedIncrement(&gSe6RingZwN);
        }
        if (zw || ring || ((gTick % PEP_FLUSH_TICKS) == 0 && (InterlockedExchange(&gDirty, 0) != 0 || hw))) {
            PepFlush((WDFDEVICE)WdfTimerGetParentObject(Timer), zw);
        }
    }
    (VOID)WdfTimerStart(Timer, WDF_REL_TIMEOUT_IN_MS(PEP_TICK_MS));
}

/* ------------------------------------------------------------------ PnP */

/* 3.0.0.18 (зауваження reviewer до 3.0.0.17): повернення в D0 => 0x0A знову читає MMIO (+0x20). Лише gNoMmio:
 * засувка gFailSafe (FS_D0EXIT) лишається до ребуту — запису +0x320 після D0Exit, як і раніше, немає. */
_Use_decl_annotations_
NTSTATUS PepEvtD0Entry(WDFDEVICE Device, WDF_POWER_DEVICE_STATE PreviousState)
{
    UNREFERENCED_PARAMETER(Device);
    UNREFERENCED_PARAMETER(PreviousState);
    InterlockedIncrement(&gD0EntryN);
    InterlockedAnd(&gNoMmio, ~(LONG)FS_D0EXIT);
    InterlockedExchange(&gClean, 0);
    InterlockedExchange(&gDirty, 1);
    return STATUS_SUCCESS;
}

_Use_decl_annotations_
NTSTATUS PepEvtD0Exit(WDFDEVICE Device, WDF_POWER_DEVICE_STATE TargetState)
{
    InterlockedIncrement(&gD0ExitN);
    if (TargetState == WdfPowerDeviceD3Final) QcDiOff();   /* 3.0.0.22: {55beca03} вимкнути перед видаленням */
    AdD0Exit();                                     /* 3.0.0.28: автозняття голосів/load_state лише без Pin/Hold; ДО FailSafe */
    if (gBcm.On) BcmD0Exit();                       /* 3.0.0.33: лише засувка «нових записів BCM немає» */
    InterlockedExchange(&gClean, 1);                /* 3.0.0.18: Pep_Sum.Clean=1 у PepFlush нижче (з ZwFlushKey) */
    PepFailSafe(FS_D0EXIT);                         /* вимкнення / D3: повертаємо безпечні індекси */
    PepStgClose();                                  /* дослід E1: закрити хендл (PASSIVE) */
    PepE1DiagWrite(4);                              /* E1_Last*: стан на момент D0Exit (і до 60 с теж) */
    PepArmWhy12(TRUE);                              /* 3.0.0.13 (З2): perf=TRUE було, Done E2 немає => E2_ArmWhy=12 */
    PepFlush(Device, TRUE);
    return STATUS_SUCCESS;
}

_Use_decl_annotations_
VOID PepEvtDriverUnload(WDFDRIVER Driver)
{
    UNREFERENCED_PARAMETER(Driver);
    Se6BugUnreg();                                  /* 3.0.0.21 */
    PepFailSafe(FS_UNLOAD);                         /* не має статися (драйвер прибито), але про всяк випадок */
    PepStgClose();
    PepUnmapAll();                                  /* П.2 */
}

/* 3.0.0.18 (§10.18.5): прочитати Pep_Sum; валідний => true, *S заповнено. */
static BOOLEAN PepSumGet(_In_ WDFKEY Key, _In_ PCUNICODE_STRING Name, _Out_ PEP_SUM *S)
{
    ULONG len = 0, type = 0;
    NTSTATUS st;

    PAGED_CODE();
    RtlZeroMemory(S, sizeof(*S));
    st = WdfRegistryQueryValue(Key, Name, sizeof(*S), S, &len, &type);
    if (!NT_SUCCESS(st) || type != REG_BINARY || len != sizeof(*S)) return FALSE;
    return (BOOLEAN)(S->Ver == PEP_SUM_VER && S->Size == sizeof(*S) && S->BootSeq != 0);
}

/* 3.0.0.18 (§10.18.5): ротація підсумку на старті — у DeviceAdd після WdfDeviceCreate, ДО WdfTimerStart (першого
 * PepFlush). Pep_Sum попереднього буту => Pep_SumPrev1 (Prev1 => Prev2 => Prev3) і плоскі Pep_*Prev, якщо його BootSeq
 * ще не ротовано. Без ZwFlushKey: якщо ротація не дійшла до диска до краху, наступний бут повторить її (BootSeq не дасть
 * подвоєння). Лише Device Parameters (Services\pipapep\Parameters не чіпаємо). */
static VOID PepRotate(_In_ WDFDEVICE Device)
{
    DECLARE_CONST_UNICODE_STRING(nSum, L"Pep_Sum");
    DECLARE_CONST_UNICODE_STRING(nP1, L"Pep_SumPrev1");
    DECLARE_CONST_UNICODE_STRING(nP2, L"Pep_SumPrev2");
    DECLARE_CONST_UNICODE_STRING(nSeq, L"Pep_BootSeq");
    DECLARE_CONST_UNICODE_STRING(nEver, L"Pep_TmaxEver");
    DECLARE_CONST_UNICODE_STRING(nRing, L"Pep_ThrRing");
    DECLARE_CONST_UNICODE_STRING(nRingPos, L"Pep_ThrRingPos");
    DECLARE_CONST_UNICODE_STRING(nBuild, L"Pep_Build");
    DECLARE_CONST_UNICODE_STRING(nTmax, L"Pep_TmaxDC");
    DECLARE_CONST_UNICODE_STRING(nSoftC, L"Pep_ThrSoftCnt");
    DECLARE_CONST_UNICODE_STRING(nHardC, L"Pep_ThrHardCnt");
    DECLARE_CONST_UNICODE_STRING(nLmhC, L"Pep_LmhDiffCnt");
    DECLARE_CONST_UNICODE_STRING(nLmhM, L"Pep_LmhMaxDiff");
    DECLARE_CONST_UNICODE_STRING(nMs, L"Pep_Ms");
    WDFKEY key;
    PEP_SUM *cur = &gRotSum[0], *p1 = &gRotSum[1], *p2 = &gRotSum[2];
    BOOLEAN hc, h1, h2;
    ULONG seq = 0, v = 0, len = 0, type = 0;
    LONG tmax = (LONG)0x80000000;

    PAGED_CODE();
    if (gRotated) return;
    gRotated = TRUE;
    if (!NT_SUCCESS(WdfDeviceOpenRegistryKey(Device, PLUGPLAY_REGKEY_DEVICE, KEY_READ | KEY_SET_VALUE,
                                             WDF_NO_OBJECT_ATTRIBUTES, &key))) {
        gRotSt = 4;
        gBootSeq = 1;
        return;
    }
    if (NT_SUCCESS(WdfRegistryQueryULong(key, &nSeq, &v))) seq = v;
    if (NT_SUCCESS(WdfRegistryQueryULong(key, &nEver, &v))) tmax = (LONG)v;
    hc = PepSumGet(key, &nSum, cur);
    h1 = PepSumGet(key, &nP1, p1);
    h2 = PepSumGet(key, &nP2, p2);
    if (hc) {
        if (cur->BootSeq > seq) seq = cur->BootSeq;
        if (cur->TmaxDC > tmax) tmax = cur->TmaxDC;
        if (h1 && p1->BootSeq == cur->BootSeq) {
            gRotSt = 2;                                         /* уже ротовано (повторний старт без нового Pep_Sum) */
        } else {
            if (h2) PutB(key, L"Pep_SumPrev3", p2, sizeof(*p2));
            if (h1) PutB(key, L"Pep_SumPrev2", p1, sizeof(*p1));
            PutB(key, L"Pep_SumPrev1", cur, sizeof(*cur));
            PutU(key, L"Pep_PrevBootSeq", cur->BootSeq);
            PutU(key, L"Pep_PrevBuild", cur->Build);
            PutU(key, L"Pep_PrevUpS", cur->UpS);
            PutU(key, L"Pep_PrevClean", cur->Clean);
            PutU(key, L"Pep_TmaxPrev", (ULONG)cur->TmaxDC);
            PutU(key, L"Pep_ThrSoftPrev", cur->ThrSoftCnt);
            PutU(key, L"Pep_ThrHardPrev", cur->ThrHardCnt);
            PutU(key, L"Pep_ThrRevPrev", cur->ThrRev);
            PutU(key, L"Pep_LmhDiffPrev", cur->LmhDiffCnt);
            PutU(key, L"Pep_LmhMaxPrev", cur->LmhMaxDiff);
            PutU(key, L"Pep_FailSafePrev", cur->FailSafe);
            len = 0;
            type = 0;
            if (NT_SUCCESS(WdfRegistryQueryValue(key, &nRing, sizeof(gRotRing), gRotRing, &len, &type)) &&
                type == REG_BINARY && len == sizeof(gRotRing)) {
                PutB(key, L"Pep_ThrRingPrev", gRotRing, sizeof(gRotRing));
                if (NT_SUCCESS(WdfRegistryQueryULong(key, &nRingPos, &v))) PutU(key, L"Pep_ThrRingPosPrev", v);
            }
            gRotSt = 1;

        }
    } else {
        /* Pep_Sum немає: перший бут 3.0.0.18 після старішої збірки => плоскі Prev з її лічильників (Clean невідомий). */
        gRotSt = 3;
        if (NT_SUCCESS(WdfRegistryQueryULong(key, &nBuild, &v)) && v != 0 && v < PEP_BUILD) {
            PutU(key, L"Pep_PrevBootSeq", 0);
            PutU(key, L"Pep_PrevBuild", v);
            PutU(key, L"Pep_PrevClean", 0xFFFFFFFFUL);
            if (NT_SUCCESS(WdfRegistryQueryULong(key, &nMs, &v))) PutU(key, L"Pep_PrevUpS", v / 1000UL);
            if (NT_SUCCESS(WdfRegistryQueryULong(key, &nTmax, &v))) {
                PutU(key, L"Pep_TmaxPrev", v);
                if ((LONG)v > tmax) tmax = (LONG)v;
            }
            if (NT_SUCCESS(WdfRegistryQueryULong(key, &nSoftC, &v))) PutU(key, L"Pep_ThrSoftPrev", v);
            if (NT_SUCCESS(WdfRegistryQueryULong(key, &nHardC, &v))) PutU(key, L"Pep_ThrHardPrev", v);
            if (NT_SUCCESS(WdfRegistryQueryULong(key, &nLmhC, &v))) PutU(key, L"Pep_LmhDiffPrev", v);
            if (NT_SUCCESS(WdfRegistryQueryULong(key, &nLmhM, &v))) PutU(key, L"Pep_LmhMaxPrev", v);
            gRotSt = 5;
        }
    }
    Se6RotateNote(key);                                        /* 3.0.0.19: лише лог (Se6_EnablePrev) */
    if (seq == 0xFFFFFFFFUL) seq = 0;
    gBootSeq = seq + 1;
    InterlockedExchange(&gTmaxEver, tmax);
    PutU(key, L"Pep_BootSeq", gBootSeq);
    PutU(key, L"Pep_RotSt", gRotSt);
    PutU(key, L"Pep_TmaxEver", (ULONG)tmax);
    WdfRegistryClose(key);
}

_Use_decl_annotations_
NTSTATUS PepEvtDeviceAdd(WDFDRIVER Driver, PWDFDEVICE_INIT DeviceInit)
{
    WDF_OBJECT_ATTRIBUTES attr;
    WDF_TIMER_CONFIG tcfg;
    WDF_PNPPOWER_EVENT_CALLBACKS pnp;
    WDFDEVICE device;
    WDFTIMER timer;
    NTSTATUS status;

    PAGED_CODE();
    UNREFERENCED_PARAMETER(Driver);
    PepStampOnce(&gTsDevAdd);                       /* 3.0.0.14: boot-start => пристрій може з'явитися пізніше за PoFx */

    WDF_PNPPOWER_EVENT_CALLBACKS_INIT(&pnp);
    pnp.EvtDeviceD0Entry = PepEvtD0Entry;           /* 3.0.0.18: знімає FS_D0EXIT з gNoMmio */
    pnp.EvtDeviceD0Exit = PepEvtD0Exit;
    WdfDeviceInitSetPnpPowerEventCallbacks(DeviceInit, &pnp);
    QcDeviceInit(DeviceInit);                       /* 3.0.0.22: IRP_MN_QUERY_INTERFACE (рішення -- за Pep_QcIfaces) */

    status = WdfDeviceCreate(&DeviceInit, WDF_NO_OBJECT_ATTRIBUTES, &device);
    if (!NT_SUCCESS(status)) return status;

    if (NT_SUCCESS(gRegStatus)) WdfDeviceSetStaticStopRemove(device, FALSE);
    if (NT_SUCCESS(gRegStatus)) gPnpDev = device;   /* 3.0.0.19: для PepFlush з IRP_MJ_SHUTDOWN (лише прибитий пристрій) */
    AdDeviceAdd(device);                            /* 3.0.0.30: device interface pepif -- лише збірка E і AdspMode 3 */
    PepRotate(device);                              /* 3.0.0.18: ДО першого PepFlush (таймер нижче) */

    WDF_TIMER_CONFIG_INIT(&tcfg, PepEvtTimer);
    tcfg.AutomaticSerialization = FALSE;
    WDF_OBJECT_ATTRIBUTES_INIT(&attr);
    attr.ParentObject = device;
    attr.ExecutionLevel = WdfExecutionLevelPassive;
    if (NT_SUCCESS(WdfTimerCreate(&tcfg, &attr, &timer))) {
        InterlockedExchange(&gDirty, 1);
        (VOID)WdfTimerStart(timer, WDF_REL_TIMEOUT_IN_MS(500));
    }
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ ініціалізація (INIT, PASSIVE) */

_Use_decl_annotations_
static VOID PepReadParameters(WDFDRIVER Driver)
{
    DECLARE_CONST_UNICODE_STRING(nMode, L"PepMode");
    DECLARE_CONST_UNICODE_STRING(nModeNext, L"PepModeNext");
    DECLARE_CONST_UNICODE_STRING(nModeE2, L"PepModeE2");
    DECLARE_CONST_UNICODE_STRING(nAllow, L"Allow");
    DECLARE_CONST_UNICODE_STRING(nMaxIdx, L"PepMaxIdx");
    DECLARE_CONST_UNICODE_STRING(nSoft, L"PepTempSoft");
    DECLARE_CONST_UNICODE_STRING(nHard, L"PepTempHard");
    DECLARE_CONST_UNICODE_STRING(nDisc, L"PepDiscrete");
    DECLARE_CONST_UNICODE_STRING(nAtt, L"Stage_Attempt");
    DECLARE_CONST_UNICODE_STRING(nDone, L"Stage_Done");
    DECLARE_CONST_UNICODE_STRING(nTry, L"E2_TryIdx");
    DECLARE_CONST_UNICODE_STRING(nOk, L"E2_OkIdx");
    DECLARE_CONST_UNICODE_STRING(nDelay, L"PepDelayS");
    DECLARE_CONST_UNICODE_STRING(nArm, L"E2_Arm");
    DECLARE_CONST_UNICODE_STRING(nArmOk, L"E2_ArmOk");
    DECLARE_CONST_UNICODE_STRING(nStgT, L"PepStageTest");
    DECLARE_CONST_UNICODE_STRING(nE1Boot, L"E1_LastBoot");
    DECLARE_CONST_UNICODE_STRING(nThrMode, L"PepThrMode");     /* 3.0.0.18 (§10.18.3) */
    DECLARE_CONST_UNICODE_STRING(nHyst, L"PepTempHyst");
    DECLARE_CONST_UNICODE_STRING(nMid, L"PepTempMid");
    DECLARE_CONST_UNICODE_STRING(nHigh, L"PepTempHigh");
    DECLARE_CONST_UNICODE_STRING(nHold, L"PepThrHoldS");
    DECLARE_CONST_UNICODE_STRING(nUp, L"PepThrUpS");
    DECLARE_CONST_UNICODE_STRING(nFloor, L"PepThrFloor");
    DECLARE_CONST_UNICODE_STRING(nTsSet, L"PepTsSet");
    WDFKEY key;
    UCHAR mi[8];
    ULONG v = 0, len = 0, type = 0, p, n = 0, cch, d;
    NTSTATUS status;

    gMaxIdxRaw = 0xFFFFFFFFUL;
    for (d = 0; d < EPSS_DOMAINS; d++) gMaxIdxPar[d] = gMaxIdxDef[d];
    if (!NT_SUCCESS(WdfDriverOpenParametersRegistryKey(Driver, KEY_READ, WDF_NO_OBJECT_ATTRIBUTES, &key))) return;

    if (NT_SUCCESS(WdfRegistryQueryULong(key, &nMode, &v))) {
        gMode = v;
        gModePepRaw = v;
    }
    /* 3.0.0.10: PepModeNext (DWORD) має пріоритет над PepMode. Драйвер його НЕ пише і НЕ видаляє (це робить Linux
     * при відкаті). Старі збірки (<= 3.0.0.9) його не знають і беруть PepMode. Невалідні біти — тими самими
     * правилами, що й PepMode (PM_KNOWN, E2 без R1+R2+E1 => Pep_E2Ignored). */
    if (NT_SUCCESS(WdfRegistryQueryULong(key, &nModeNext, &v))) {
        gModeNextRaw = v;
        gMode = v;
        gModeSrc = 1;
    }
    /* 3.0.0.12: PepModeE2 (DWORD) має пріоритет над PepModeNext і PepMode. Збірки <= 3.0.0.11 його не знають, тож біт
     * E2 кладуть лише сюди: стара збірка, що стартувала замість нової, бачить PepModeNext без E2 (gE2Req=FALSE) і
     * E2_Arm не пише. Валідація та сама; драйвер PepModeE2 НЕ пише і НЕ видаляє (це робить Linux при відкаті). */
    if (NT_SUCCESS(WdfRegistryQueryULong(key, &nModeE2, &v))) {
        gModeE2Raw = v;
        gMode = v;
        gModeSrc = 2;
    }

    /* PepMaxIdx: REG_BINARY рівно 3 байти = silver, gold, prime (напр. hex:10,0b,0a). Інше — типові 16/11/10. */
    len = 0;
    type = 0;
    status = WdfRegistryQueryValue(key, &nMaxIdx, sizeof(mi), mi, &len, &type);
    if (NT_SUCCESS(status) && type == REG_BINARY && len == EPSS_DOMAINS) {
        for (d = 0; d < EPSS_DOMAINS; d++) gMaxIdxPar[d] = mi[d];
        gMaxIdxRaw = ((ULONG)mi[2] << 16) | ((ULONG)mi[1] << 8) | mi[0];
    }

    if (NT_SUCCESS(WdfRegistryQueryULong(key, &nSoft, &v))) gTempSoft = v;
    if (NT_SUCCESS(WdfRegistryQueryULong(key, &nHard, &v))) gTempHard = v;
    if (gTempSoft < 500 || gTempSoft > 950) gTempSoft = 850;          /* межі здорового глузду, °C*10 */
    if (gTempHard < gTempSoft || gTempHard > 1000) gTempHard = (gTempSoft < 950) ? 950 : gTempSoft;
    if (NT_SUCCESS(WdfRegistryQueryULong(key, &nDisc, &v))) gDiscrete = (v != 0) ? 1UL : 0UL;

    /* 3.0.0.18: ступінчастий обмежувач. Значення поза межами => типові (як PepTempSoft/Hard). */
    if (NT_SUCCESS(WdfRegistryQueryULong(key, &nThrMode, &v))) {
        gThrModeRaw = v;
        gThrMode = (v <= 1) ? v : 1UL;
    }
    if (NT_SUCCESS(WdfRegistryQueryULong(key, &nHyst, &v)) && v >= 20 && v <= 100) gTempHyst = v;
    gTempMid = (gTempSoft + 30 <= gTempHard) ? gTempSoft + 30 : gTempHard;
    if (NT_SUCCESS(WdfRegistryQueryULong(key, &nMid, &v)) && v >= gTempSoft && v <= gTempHard) gTempMid = v;
    gTempHigh = (gTempSoft + 70 <= gTempHard) ? gTempSoft + 70 : gTempHard;
    if (gTempHigh < gTempMid) gTempHigh = gTempMid;
    if (NT_SUCCESS(WdfRegistryQueryULong(key, &nHigh, &v)) && v >= gTempMid && v <= gTempHard) gTempHigh = v;
    if (NT_SUCCESS(WdfRegistryQueryULong(key, &nHold, &v)) && v >= 1 && v <= 60) gThrHoldS = v;
    if (NT_SUCCESS(WdfRegistryQueryULong(key, &nUp, &v)) && v >= 1 && v <= 30) gThrUpS = v;
    if (NT_SUCCESS(WdfRegistryQueryULong(key, &nTsSet, &v))) gTsSet = (v == 0) ? 0UL : 1UL;
    /* PepThrFloor: REG_BINARY рівно 3 байти (silver, gold, prime), кожен < EPSS_ROWS_MAX; далі min(Floor, MaxIdx). */
    len = 0;
    type = 0;
    status = WdfRegistryQueryValue(key, &nFloor, sizeof(mi), mi, &len, &type);
    if (NT_SUCCESS(status) && type == REG_BINARY && len == EPSS_DOMAINS &&
        mi[0] < EPSS_ROWS_MAX && mi[1] < EPSS_ROWS_MAX && mi[2] < EPSS_ROWS_MAX) {
        for (d = 0; d < EPSS_DOMAINS; d++) gThrFloorPar[d] = mi[d];
        gThrFloorRaw = ((ULONG)mi[2] << 16) | ((ULONG)mi[1] << 8) | mi[0];
    }

    /* PepDelayS: мінімум 60 (менші значення ігноруються), максимум 3600. */
    if (NT_SUCCESS(WdfRegistryQueryULong(key, &nDelay, &v)) && v >= 60 && v <= 3600) gDelayS = v;

    if (NT_SUCCESS(WdfRegistryQueryULong(key, &nStgT, &v))) {
        gStageTest = v;
        gStageTestSet = TRUE;
    }
    if (NT_SUCCESS(WdfRegistryQueryULong(key, &nArm, &v))) gArm = v;
    if (NT_SUCCESS(WdfRegistryQueryULong(key, &nArmOk, &v))) gArmOk = v;
    if (NT_SUCCESS(WdfRegistryQueryULong(key, &nE1Boot, &v))) gE1BootPrev = v;

    /* Запобіжник */
    if (NT_SUCCESS(WdfRegistryQueryULong(key, &nAtt, &v))) gStageAttempt = v;
    if (NT_SUCCESS(WdfRegistryQueryULong(key, &nDone, &v))) gStageDone = v;
    len = 0;
    type = 0;
    status = WdfRegistryQueryValue(key, &nTry, sizeof(mi), mi, &len, &type);
    if (NT_SUCCESS(status) && type == REG_BINARY && len == EPSS_DOMAINS) {
        for (d = 0; d < EPSS_DOMAINS; d++) gTryIdx[d] = mi[d];
        gTryPresent = TRUE;
    }
    len = 0;
    type = 0;
    status = WdfRegistryQueryValue(key, &nOk, sizeof(mi), mi, &len, &type);
    if (NT_SUCCESS(status) && type == REG_BINARY && len == EPSS_DOMAINS) {
        for (d = 0; d < EPSS_DOMAINS; d++) gOkIdx[d] = mi[d];
        gOkPresent = TRUE;
    }

    len = 0;
    type = 0;
    status = WdfRegistryQueryValue(key, &nAllow, sizeof(gExtraRaw) - 2 * sizeof(WCHAR), gExtraRaw, &len, &type);
    if (NT_SUCCESS(status) && (type == REG_MULTI_SZ || type == REG_SZ)) {
        cch = len / sizeof(WCHAR);
        if (cch > PEP_EXTRA_RAW_CCH - 2) cch = PEP_EXTRA_RAW_CCH - 2;
        p = 0;
        while (p < cch && gExtraRaw[p] != 0 && n < PEP_EXTRA_MAX) {
            ULONG start = p;
            while (p < cch && gExtraRaw[p] != 0) p++;
            if (p - start <= PEP_ID_CCH) {
                gExtra[n].Text = &gExtraRaw[start];
                gExtra[n].Cch = (USHORT)(p - start);
                gExtra[n].Substring = (gExtraRaw[start] != L'\\');
                n++;
            }
            p++;
        }
        gExtraCount = n;
    } else {
        RtlZeroMemory(gExtraRaw, sizeof(gExtraRaw));
    }
    Se6ReadParameters(key);                                    /* 3.0.0.19 */
    QcReadParameters(key);                                     /* 3.0.0.22 (далі -- на льоту, QcTick) */
    RpReadParameters(key);                                     /* 3.0.0.25 (RpmhMode далі -- QcTick) */
    TscReadParameters(key);                                    /* 3.0.0.26 */
    EpsReadParameters(key);                                    /* 3.0.0.27 (після TscReadParameters: бере gTscCfg) */
    AdReadParameters(key);                                     /* 3.0.0.28 (AdspMode лише тут: наживо не міняється) */
    Slp0ReadParameters(key);                                   /* 3.0.0.32 (SleepM0 лише тут: наживо не міняється) */
    BcmReadParameters(key);                                    /* 3.0.0.33 (BcmMode лише тут; 0 => більше нічого не читає) */
    SlgReadParameters(key);                                    /* 3.0.0.34 (SlpStats/SlpQuiet лише тут; 0 => більше нічого) */
    WdfRegistryClose(key);
}

_Use_decl_annotations_
static NTSTATUS PepPinDriver(WDFDRIVER Driver, PDRIVER_OBJECT DriverObject)
{
    DECLARE_CONST_UNICODE_STRING(sddl, L"D:P(A;;GA;;;SY)(A;;GA;;;BA)");
    PWDFDEVICE_INIT init;
    WDFDEVICE ctl;
    NTSTATUS status;

    init = WdfControlDeviceInitAllocate(Driver, &sddl);
    if (init == NULL) return STATUS_INSUFFICIENT_RESOURCES;
    /* 3.0.0.19: IRP_MJ_SHUTDOWN приходить ДО закриття реєстру => Pep_ShutN, Pep_Sum.Clean=1 (лише діагностика). */
    WdfControlDeviceInitSetShutdownNotification(init, PepEvtShutdown, WdfDeviceShutdown);

    status = WdfDeviceCreate(&init, WDF_NO_OBJECT_ATTRIBUTES, &ctl);
    if (!NT_SUCCESS(status)) {
        WdfDeviceInitFree(init);
        return status;
    }
    WdfControlFinishInitializing(ctl);

    ObReferenceObject(DriverObject);
    return STATUS_SUCCESS;
}

_Use_decl_annotations_
static NTSTATUS PepRegister(BOOLEAN WithPpm)
{
    PEP_INFORMATION info;
    NTSTATUS st;

    RtlZeroMemory(&info, sizeof(info));
    info.Version = PEP_INFORMATION_VERSION;                 /* v3 */
    info.Size = sizeof(info);
    info.AcceptDeviceNotification = PepDpmNotify;
    info.AcceptProcessorNotification = WithPpm ? PepPpmNotify : NULL;
    info.AcceptAcpiNotification = NULL;                     /* ACPI-нотифікацій не беремо ніколи (не ACPI PEP) */

    RtlZeroMemory(&gKernelInfo, sizeof(gKernelInfo));
    gKernelInfo.Version = PEP_KERNEL_INFORMATION_V3;
    gKernelInfo.Size = sizeof(gKernelInfo);

    PepStampOnce(&gTsPofxPre);                      /* 3.0.0.14: лише перша спроба */
    st = PoFxRegisterPluginEx(&info, 0, &gKernelInfo);
    PepStampOnce(&gTsPofxPost);
    return st;
}

/* 3.0.0.14: kill-switch. ЛИШЕ читання <RegistryPath>\Parameters\Enable чистим Zw* (без KMDF-об'єктів, без запису).
 * FALSE (вимкнено) — лише якщо Enable = REG_DWORD 0. Немає ключа/значення, інший тип/довжина, помилка => TRUE (Enable=1). */
_Use_decl_annotations_
static BOOLEAN PepReadEnable(PUNICODE_STRING RegistryPath)
{
    DECLARE_CONST_UNICODE_STRING(nPar, L"Parameters");
    DECLARE_CONST_UNICODE_STRING(nEn, L"Enable");
    OBJECT_ATTRIBUTES oa;
    HANDLE svc = NULL, par = NULL;
    NTSTATUS st;
    ULONG got = 0;
    union {
        KEY_VALUE_PARTIAL_INFORMATION i;
        UCHAR b[sizeof(KEY_VALUE_PARTIAL_INFORMATION) + 2 * sizeof(ULONG)];
    } u;

    RtlZeroMemory(&u, sizeof(u));                            /* C4701: u читається лише після успішного запиту */
    if (RegistryPath == NULL || RegistryPath->Buffer == NULL) {
        gEnableSt = STATUS_INVALID_PARAMETER;
        return TRUE;
    }
    InitializeObjectAttributes(&oa, RegistryPath, OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE, NULL, NULL);
    st = ZwOpenKey(&svc, KEY_READ, &oa);
    if (NT_SUCCESS(st)) {
        InitializeObjectAttributes(&oa, (PUNICODE_STRING)&nPar, OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE, svc, NULL);
        st = ZwOpenKey(&par, KEY_READ, &oa);
        if (NT_SUCCESS(st)) {
            st = ZwQueryValueKey(par, (PUNICODE_STRING)&nEn, KeyValuePartialInformation, &u, sizeof(u), &got);
            ZwClose(par);
        }
        ZwClose(svc);
    }
    gEnableSt = st;
    if (!NT_SUCCESS(st) || u.i.Type != REG_DWORD || u.i.DataLength != sizeof(ULONG)) return TRUE;
    gEnableRaw = *(ULONG UNALIGNED *)u.i.Data;
    return (gEnableRaw != 0);
}

/* 3.0.0.14: dcvs_ctrl (+0xB0) і enable (+0x0) трьох доменів для 0x2A — ЛИШЕ читання (READONLY-відображення, яке одразу
 * знімається), без жодного запису. Лише коли P-стани будуть оголошені (gE2Adv=ON) і R1 уже Done з попередніх бутів
 * (ці самі регістри читалися на залізі) та не в незавершеній спробі. Інакше CoordinationType невідомий => 0x2A = FALSE. */
_Use_decl_annotations_
static VOID PepEntryDcvs(VOID)
{
    ULONG d;
    BOOLEAN fb;
    PUCHAR p;
    UCHAR c[EPSS_DOMAINS] = { 0, 0, 0 };

    for (d = 0; d < EPSS_DOMAINS; d++) {
        gDcvsEntry[d] = 0xFFFFFFFFUL;
        gEnEntry[d] = 0xFFFFFFFFUL;
    }
    if (gE2Adv != PEP_ADV_ON) { gDcvsWhy = 1; return; }
    if ((gStageDone & PM_R1) == 0 || (gStagePend & PM_R1) != 0 || (gModeEff & PM_R1) == 0) { gDcvsWhy = 2; return; }
    for (d = 0; d < EPSS_DOMAINS; d++) {
        p = PepMap(gEpssPhys[d], FALSE, &fb);
        if (p == NULL) { gDcvsWhy = 3; return; }
        gEnEntry[d] = PepRd(p, EPSS_ENABLE);
        gDcvsEntry[d] = PepRd(p, EPSS_DCVS);
        MmUnmapIoSpace(p, EPSS_MAP_SIZE);
        if ((gEnEntry[d] & 1UL) == 0) { gDcvsWhy = 4; return; }
        c[d] = ((gDcvsEntry[d] & 1UL) != 0) ? PROCESSOR_DOMAIN_COORDINATION_HW_ALL : PROCESSOR_DOMAIN_COORDINATION_SW_ALL;
    }
    for (d = 0; d < EPSS_DOMAINS; d++) gCoord[d] = c[d];
    gCoordKnown = TRUE;
    gDcvsWhy = 0;
}

_Use_decl_annotations_
NTSTATUS DriverEntry(PDRIVER_OBJECT DriverObject, PUNICODE_STRING RegistryPath)
{
    WDF_DRIVER_CONFIG config;
    WDFDRIVER driver;
    NTSTATUS status;
    ULONG d;

    /* 3.0.0.14: KILL-SWITCH — ПЕРШИЙ крок (до WdfDriverCreate, PoFx, MMIO і будь-якого запису). Enable=0 => драйвер
     * інертний: немає WDFDRIVER/AddDevice, PIPA0002 не стартує (UCP0 без PEP), boot триває (NOTES §10.14). */
    if (!PepReadEnable(RegistryPath)) return STATUS_SUCCESS;
    PepStampOnce(&gTsDrvEntry);

    WDF_DRIVER_CONFIG_INIT(&config, PepEvtDeviceAdd);
    config.DriverPoolTag = PEP_POOL_TAG;
    config.EvtDriverUnload = PepEvtDriverUnload;
    status = WdfDriverCreate(DriverObject, RegistryPath, WDF_NO_OBJECT_ATTRIBUTES, &config, &driver);
    if (!NT_SUCCESS(status)) return status;

    KeInitializeSpinLock(&gLock);
    KeInitializeMutex(&gFileMx, 0);
    if (!NT_SUCCESS(WdfWaitLockCreate(WDF_NO_OBJECT_ATTRIBUTES, &gFlushLock))) gFlushLock = NULL;   /* 3.0.0.19 */
    gInEntry = TRUE;
    gDrvStart = (LONG64)KeQueryInterruptTime();
    PepReadParameters(driver);

    /* Дослід E1 файлом: лише PepMode == 1 РІВНО і PepStageTest 0/1; інакше файл не відкриваємо взагалі.
     * 3.0.0.14: boot-start => у DriverEntry файлову систему не чіпаємо НІКОЛИ (PepStageTest ігнорується, Ign=3). */
    if (gStageTestSet) {
        if (gMode != PM_V2) gStageTestIgn = 1;
        else if (gStageTest > 1) gStageTestIgn = 2;
        else gStageTestIgn = 3;
    }

    /* Фактичний режим: невідомі біти відкидаємо; E2 без R1+R2+E1 ігноруємо. */
    gModeEff = gMode & PM_KNOWN;
    if ((gModeEff & PM_E2) != 0 && (gModeEff & PM_E2_NEED) != PM_E2_NEED) {
        gModeEff &= ~PM_E2;
        gE2Ignored = 1;
    }
    gE2Req = ((gModeEff & PM_E2) != 0);

    /* Запобіжник від BSOD-циклу — ДО будь-якого MMIO/PoFx: етапи з Attempt без Done пропускаємо. */
    PepStageCheck();

    /* E1 і E2 — окремими бутами: E2 лише коли E1 уже Done з попереднього буту. */
    if ((gModeEff & PM_E2) != 0 && (gStageDone & PM_E1) == 0) {
        gModeEff &= ~PM_E2;
        gSkipMask |= PM_E2;
        gSkipReason |= PM_E2 << 24;
        InterlockedExchange(&gFlushNow, 1);
    }

    /* С-1: оголошувати P-стани лише «озброєним» бутом (Arm ставить таймер попереднього буту). */
    if ((gModeEff & PM_E2) != 0) {
        ULONG why = 0;
        if (gArm == 2 && gArmOk == 1) {
            why = 0;                                   /* оголошення вже доживало >= 60 с */
        } else if (gArm == 1) {
            /* 3.0.0.13: Arm=2 пише PepArmEntry нижче (AllowPend), оголошення — одразу; частота — лише після
             * durable Arm=2 (PepArmGate, до PepDeferredInit). Краш до durable => знову Arm=1 => повтор (NOTES §10.13). */
            gArmCand = TRUE;
        } else if (gArm == 2) {
            why = 2;                                   /* попереднє оголошення не дожило до ArmOk */
        } else if (gArm == 0) {
            why = 1;                                   /* ще не озброєно: цей бут лише ставить Arm (таймер) */
        } else {
            why = 4;
        }
        if (why != 0) {
            gArmSkip = why;
            gModeEff &= ~PM_E2;
            gSkipMask |= PM_E2;
            gSkipReason |= ((why == 1) ? 0x20UL : (why == 2) ? 0x40UL : 0x80UL) << 24;
            InterlockedExchange(&gFlushNow, 1);
        }
    }

    /* 3.0.0.7: у DriverEntry НІЯКОГО MMIO (EPSS/LUT/TSENS) і RW-відображень — R1/R2/E2 відкладено в таймер
     * (PepDeferredInit, >= PepDelayS). Тут лише очікувана таблиця для оголошення можливостей. */
    PepExpInit();
    /* 3.0.0.14: шкала оголошення заморожується тут, ДО PoFx (0x01/0x0B/0x29/0x2B беруть gAdvTop, не поточний MaxIdx). */
    for (d = 0; d < EPSS_DOMAINS; d++) gAdvTop[d] = (UCHAR)gDom[d].MaxIdx;
    /* 3.0.0.16 (§10.16.4): шкала має строго зростати, інакше fxppm відкине 0x29 (E0x18) — тоді P-стани НЕ оголошуємо
     * (fail-closed, ДО Arm=2 і PoFx): E2 вимкнено, E2_ArmWhy=14, причина — Pep_MhzBad/Pep_MhzBadAt. */
    if (!PepMhzMonoOk()) {
        if (gE2Req) gArmWhy14 = TRUE;                         /* 3.0.0.17 (З3): E2_ArmWhy=14 навіть за іншого gArmSkip */
        if ((gModeEff & PM_E2) != 0) {
            gModeEff &= ~PM_E2;
            gSkipMask |= PM_E2;
            if (gArmSkip == 0) gArmSkip = 14;
        }
        InterlockedExchange(&gFlushNow, 1);
    }
    /* Attempt E1 — ДО PoFxRegisterPluginEx з PPM. До ініціалізації реєстру (smss) ZwFlushKey може не дійти до диска:
     * від крашу на цьому кроці запобіжник НЕ захищає (див. NOTES §10.6). */
    if ((gModeEff & PM_E1) != 0) (VOID)PepStageBeginEx(PM_E1, TRUE);   /* єдиний запис з AllowPend (§10.9) */
    PepStageDeps();
    if ((gModeEff & PM_E2) != 0 && gArmCand) PepArmEntry();   /* 3.0.0.13: Arm=2 (AllowPend) ДО PoFx; невдача => без E2 */
    if ((gModeEff & PM_E2) != 0) InterlockedExchange(&gE2Adv, PEP_ADV_ON);
    PepEntryDcvs();                                           /* 3.0.0.14: лише читання +0x0/+0xB0, лише при ON і R1 Done */
    Se6Entry();                                               /* 3.0.0.19: авто-kill, проба SE6 (читання), маркер — ДО PoFx */
    QcEntry();                                                /* 3.0.0.22: авто-kill WLAN_EN (WlanEn_Pend), без MMIO */
    RpEntry();                                                /* 3.0.0.25: авто-kill модуля cmd-db (Rpmh_Pend), без MMIO */
    TscEntry();                                               /* 3.0.0.26: авто-kill TSENS-капу (TsCap_Pend), без MMIO */
    EpsEntry();                                               /* 3.0.0.27: авто-kill EPSS (Epss_Pend), без MMIO */
    AdEntry();                                                /* 3.0.0.28: м'ютекс, авто-kill ADSP rails (Adsp_Pend), без MMIO */
    if (gBcm.On) BcmEntry();                                  /* 3.0.0.33: авто-kill DDR/BCM (Bcm_Pend), без MMIO */
    if (gSlg.On) SlgEntry();                                  /* 3.0.0.34: авто-kill M1 (Sst_Pend), без MMIO */

    /*
     * Порядок важить: спершу «прибити» драйвер, потім реєструвати PEP. Після вдалої реєстрації DriverEntry вже НЕ
     * може повернути помилку. Реєстрація з PPM не вдалась => fail-safe (E2 вимкнено) і, якщо є біт V2, повтор
     * лише з DPM (UCP0 не має втратитись). DriverEntry завжди повертає успіх.
     */
    if ((gModeEff & (PM_V2 | PM_E1)) != 0) {
        gPinStatus = PepPinDriver(driver, DriverObject);
        if (NT_SUCCESS(gPinStatus)) {
            if ((gModeEff & PM_E1) != 0) {
                gE1Diag = TRUE;
                gPpmWanted = TRUE;
                gPpmStatus = PepRegister(TRUE);
                gRegStatus = gPpmStatus;
                gE1Time = (LONG64)KeQueryInterruptTime();
                if (!NT_SUCCESS(gPpmStatus)) {
                    gPpmWanted = FALSE;
                    PepFailSafe(FS_POFX);
                    if ((gModeEff & PM_V2) != 0) {
                        gRegStatus = PepRegister(FALSE);
                        gFbStatus = gRegStatus;
                    }
                }
            } else {
                gRegStatus = PepRegister(FALSE);
                if (!NT_SUCCESS(gRegStatus)) PepFailSafe(FS_POFX);
            }
        } else {
            if ((gModeEff & PM_E1) != 0) gE1Diag = TRUE;   /* E1 хотів, але прибити драйвер не вдалось (E1_LastPinSt) */
            if ((gModeEff & PM_E2) != 0) PepFailSafe(FS_POFX);   /* без PoFx P-станів не буде */
        }
    }
    Se6AfterRegister(NT_SUCCESS(gPinStatus), NT_SUCCESS(gRegStatus));   /* 3.0.0.19 */
    if (!gPpmWanted) InterlockedExchange(&gE2Adv, PEP_ADV_NO);
    /* З1: Rw знімаємо лише якщо PPM-колбек НЕ реєструвався (інакше гонка з колбеком/fail-safe — лишаємо). */
    if (!gPpmWanted && gE2On == 0 && gWroteMask == 0) PepUnmapRw();
    gInEntry = FALSE;
    return STATUS_SUCCESS;
}
