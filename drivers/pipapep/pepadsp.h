// SPDX-License-Identifier: MIT
/*
 * pepadsp.h -- 3.0.0.29 (pep-mod-29; логіка як у .28): чиста логіка модуля 4 «ADSP rails» (AOP QMP load_state + голоси RPMh LCX/LMX), без WDK.
 * Включають pipapep_adsp.h (драйвер) і test/adspsim.c (хост): тестується ТОЙ САМИЙ код. NOTES §10.28.
 *
 * Код написано з нуля; з чужих сирців узято лише числа. Джерела кожного зсуву (L = Linux з пам'яті, локального drivers/soc/qcom
 * НЕМАЄ; QP = QualcommPEP, MIT, локально third_party/QualcommPEP, гілка sm8845; DT = sm8250.dtsi локально; [?] = не доведено):
 *   адреси        apps_rsc drv-2 0x18220000, tcs-offset 0xd00, ACTIVE 2 => TCS0 = ACTIVE (DT :6163-6176); aoss_qmp 0x0c300000/0x400
 *                 (DT :5069-5076); ipcc 0x408000 (DT :961-963); cmd-db 0x80860000/0x20000 (DT :780-783).
 *   QMP дескриптор 0x00 magic 'MAIL' / 0x04 version 1 / 0x0C..0x38, UP 0x0000FFFF, DOWN 0xFFFF0000, пакет 64 Б, тайм-аут 1 с:
 *                 L qcom_aoss.c + QP SystemLibs/GLINK/src/qmp.c:4-21 (збіг усіх зсувів). Порядок handshake і надсилання: L + QP :84-175.
 *   рядок         "{class: image, res: load_state, name: %s, val: %s}" -- локально drivers/remoteproc/qcom_q6v5.c:31-32.
 *   IPCC SEND_ID  база 0x00408000 + 0x0C = 0x0040800C, значення (client << 16) | signal = (IPCC_CLIENT_AOP 0 << 16) |
 *                 IPCC_MPROC_SIGNAL_GLINK_QMP 0 = 0. Звірено з Linux v6.12 5.12.2026 (NOTES §10.28.2, цитати й URL):
 *                 drivers/mailbox/qcom-ipcc.c:17, :24-25, :66-70, :152-153; include/dt-bindings/mailbox/qcom-ipcc.h:10, :16;
 *                 sm8250.dtsi:961-963, :5066-5067; qmp_kick -- drivers/soc/qcom/qcom_aoss.c:97-101. Не доведено лише те, що
 *                 AOP на pipa справді реагує на цей дзвінок (покаже бут C: MLINK_ACK за 1 с).
 *   RSC           tcs_base 0xD00, крок TCS 0x2A0, IRQ_ENABLE/STATUS/CLEAR +0x00/+0x04/+0x08, біти AMC_EN b16 / TRIGGER b24,
 *                 MSGID = LEN 8 | RESP_REQ b8 | WRITE b16, CMD_STATUS ISSUED b8 / COMPL b16, STATUS idle b0, DRV_ID +0x000
 *                 (major 23:16), PRNT_CHLD_CONFIG +0x00C (TCS 6 біт на DRV, NCPT 31:27): L rpmh-rsc.c + QP RPMh/8845/inc/rpmh_tcs.h
 *                 :13-48 (збіг).
 *   розкладка v2.7 WAIT_FOR_CMPL +0x10, CONTROL +0x14, STATUS +0x18, CMD_ENABLE +0x1C, MSGID +0x30, ADDR +0x34, DATA +0x38,
 *                 CMD_STATUS +0x3C, крок команди 0x14: Linux v6.12 drivers/soc/qcom/rpmh-rsc.c:157-174
 *                 (rpmh_rsc_reg_offset_ver_2_7; звірено з мережі 5.12.2026 -- збіг усіх зсувів і кроків 672 / 20).
 *                 QP має ІНШУ розкладку (+0x20/+0x24/+0x28/+0x2C/+0x34/+0x38/+0x3C/+0x40, крок 0x18) -- це v3.0 (SM8550+),
 *                 у Linux обирається за DRV_ID major = 3 (:1078). Тому PaRscCheck: major мусить бути рівно 2, інакше голосів немає.
 *   cmd-db / hlvl  rpmh_core.h (L cmd-db.c + QP CmdDb); aux = u16 vlvl, голос = ІНДЕКС рядка (L rpmhpd.c; QP ARC/src/rail.c:61-73
 *                 ті самі межі: slave 3, парна довжина, <= 16 рівнів); INT_MAX => останній індекс; нулі в хвості відкидаються.
 * Завершення транзакції TCS0 -- IRQ_STATUS b0 (рішення власника TG 2793; так опитує UEFI RpmhDxe churn_all); COMPL і STATUS b0 -- вторинні, лише в журнал.
 * Не доведено взагалі [?]: чи CMD_STATUS скидається новим тригером (тому PA_T_STALE_US); чи WAIT_FOR_CMPL = 0 після UEFI;
 *   чи вистачає PA_T_TMO_MS для підняття рейки (Linux чекає до 10 с); чи IRQ_STATUS фіксується без IRQ_ENABLE.
 *
 * Заборонені адреси (ніколи не в білому списку, перевіряє тест): 0x03DA0000, 0x03DA2000..0x03DA7FFF, 0x0B295500.
 * Правила: кожен доступ -- через PaRd/PaWr => PaWlOk; Live = 0 (dry) => PaWr нічого не пише, лише план; помилка => засувка до
 * ребуту (ErrAll -- усе, ErrQ -- QMP, ErrT -- TCS).
 * Drop і LoadState -- ДВІ окремі операції (план S1 rv4): Drop знімає лише голоси LCX/LMX і НІКОЛИ не шле load_state off.
 * Пін (research/audio-s1/e-rollback-20261205.md §4): pipadsp ставить Pin ПЕРЕД AUTH. Під піном немає ні автозняття (D0Exit,
 * FailSafe, вимкнення, AutoKill), ні Drop(PREAUTH), ні load_state off. Пін знімає лише Drop(AUTHFAIL) -- AUTH_DENIED, тобто код
 * з явного білого списку відмов TZ (список веде pipadsp) -- або Drop(HANDOVER) (лише голоси; load_state on тримається до
 * вимкнення -- Hold, як Linux: handover знімає лише proxy-голоси). Drop(TIMEOUT) і Drop(UNSURE) (EBUSY, INTERRUPTED > 2000,
 * WAITQ_SLEEP, тайм-аут SMC, невідомий код, несподівана пара x0/x1) нічого не знімають і ставлять Hold: після нього й AUTHFAIL
 * відмовлено. Отже load_state off можливий лише (а) до AUTH без піна, (б) після Drop(AUTHFAIL).
 */
#pragma once
#include "rpmh_core.h"

/* ---- вікна (усе, що модуль може відобразити) ---- */
#define PA_W_CMDDB       0u   /* 0x80860000 / 0x20000, лише читання */
#define PA_W_MSGRAM      1u   /* 0x0C300000 / 0x400: читання дескриптора і скриньки; запис 4 слів стану і скриньки */
#define PA_W_IPCC        2u   /* 0x0040800C / 4: ЛИШЕ запис PA_IPCC_VAL = 0 (SEND_ID), без читання */
#define PA_W_TCS         3u   /* 0x18220D00 / 0x40: TCS0 APPS DRV2, команда 0 */
#define PA_W_RSC         4u   /* 0x18220000: лише читання DRV_ID (+0x00) і PRNT_CHLD_CONFIG (+0x0C) */
#define PA_W_N           5u

#define PA_CMDDB_PHYS    0x80860000u
#define PA_CMDDB_BYTES   0x20000u
#define PA_MSGRAM_PHYS   0x0C300000u
#define PA_MSGRAM_BYTES  0x400u
#define PA_IPCC_SEND     0x0040800Cu  /* ipcc 0x00408000 + IPCC_REG_SEND_ID 0x0C */
#define PA_IPCC_AOP      0u           /* IPCC_CLIENT_AOP: біти 31:16 SEND_ID */
#define PA_IPCC_QMP      0u           /* IPCC_MPROC_SIGNAL_GLINK_QMP: біти 15:0 */
#define PA_IPCC_VAL      ((PA_IPCC_AOP << 16) | PA_IPCC_QMP)
#define PA_RSC_PHYS      0x18220000u
#define PA_TCS_PHYS      0x18220D00u
#define PA_TCS_BYTES     0x40u

/* TCS0 (зсуви від PA_TCS_PHYS), розкладка v2.7 */
#define PA_T_IRQ_EN      0x00u
#define PA_T_IRQ_ST      0x04u
#define PA_T_IRQ_CLR     0x08u
#define PA_T_WAITC       0x10u
#define PA_T_CTRL        0x14u
#define PA_T_STATUS      0x18u
#define PA_T_CMDEN       0x1Cu
#define PA_T_MSGID       0x30u
#define PA_T_ADDR        0x34u
#define PA_T_DATA        0x38u
#define PA_T_CMDST       0x3Cu
#define PA_MSGID_WR      (8u | (1u << 8) | (1u << 16))
#define PA_CTRL_EN       (1u << 16)
#define PA_CTRL_TRIG     (1u << 24)
#define PA_CMDST_ISSUED  (1u << 8)
#define PA_CMDST_COMPL   (1u << 16)
#define PA_T_TMO_MS      100u         /* стеля очікування COMPL; проєкт §10.25.5 казав 20 мс -- див. NOTES §10.28.3 */
#define PA_T_POLL_US     200u
#define PA_T_STALE_US    5000u        /* COMPL уже стояв до тригера => стільки чекаємо перед першим опитуванням [?] */
#define PA_RB_TRIES      50u          /* зворотне читання регістра TCS: Linux write_tcs_reg_sync опитує, тут до 50 x 20 мкс */
#define PA_RB_US         20u
#define PA_R_ID          0x00u
#define PA_R_CFG         0x0Cu
#define PA_RSC_MAJOR     2u
#define PA_DRV_ID        2u

/* QMP (зсуви від PA_MSGRAM_PHYS) */
#define PA_Q_MAGIC       0x4D41494Cu
#define PA_Q_UP          0x0000FFFFu
#define PA_Q_DOWN        0xFFFF0000u
#define PA_Q_MSG_LEN     64u
#define PA_Q_BOX         68u          /* слово довжини + 64 Б: більше в скриньці не чіпаємо */
#define PA_Q_WORDS       15u          /* 0x00..0x38 */
#define PA_Q_TMO_MS      1000u
#define PA_Q_GAP_US      2000u        /* між двома знімками дескриптора */
#define PA_QD_ULINK      0x0Cu
#define PA_QD_ULINK_ACK  0x10u
#define PA_QD_UCH        0x14u
#define PA_QD_UCH_ACK    0x18u
#define PA_QD_MLINK      0x24u
#define PA_QD_MLINK_ACK  0x28u
#define PA_QD_MCH        0x2Cu
#define PA_QD_MCH_ACK    0x30u
#define PA_QD_MSIZE      0x34u
#define PA_QD_MOFF       0x38u

#define PA_QS_NONE       0u
#define PA_QS_FREE       1u           /* 0x0C будь-яке з 0/UP/DOWN, решта 0 або DOWN: повний handshake */
#define PA_QS_UP         2u           /* усі 8 слів UP: лише з AdspUpOk, без handshake */
#define PA_QS_PART       3u           /* UP десь, крім 0x0C, але не всюди: відмова */
#define PA_QS_FOREIGN    4u           /* слово не 0/UP/DOWN: відмова */
#define PA_QS_DESC       5u           /* magic / version / OFFSET / SIZE */
#define PA_QS_MOVING     6u           /* знімки різні */
#define PA_QS_BOXBUSY    7u           /* довжина у скриньці != 0 */

#define PA_ACC_RD        1u
#define PA_ACC_WR        2u

#define PA_LVL_TOP       0xFFFFFFFFu  /* «як Linux INT_MAX» => верхній індекс таблиці cmd-db */
#define PA_LVL_MAXN      16u          /* RPMH_ARC_MAX_LEVELS; aux <= 32 байти */
#define PA_SLV_ARC       3u
#define PA_HW_NONE       0xFFFFFFFEu  /* у TCS ще нічого не писали */
#define PA_CL_N          2u           /* клієнти pepif: 0 ADSP, 1 SLPI (load_state у цій збірці лише ADSP) */
#define PA_CL_ADSP       0u
#define PA_RAIL_LCX      0u
#define PA_RAIL_LMX      1u

/* причини Drop (pepif v2) */
#define PA_DR_PREAUTH    1u   /* INIT або MEM_SETUP впав (AUTH не кликали): голоси; під піном -- відмова */
#define PA_DR_AUTHFAIL   2u   /* AUTH_DENIED (білий список кодів): пін знято, голоси; після Hold -- відмова */
#define PA_DR_HANDOVER   3u   /* після HANDOVER: голоси; load_state лишається on до вимкнення (Hold) */
#define PA_DR_TIMEOUT    4u   /* AUTH rc = 0, потім тайм-аут / fatal: НІЧОГО не знімати до вимкнення (Hold) */
#define PA_DR_UNSURE     5u   /* результат AUTH невизначений: як TIMEOUT */

/* результати */
#define PA_R_OK          0u
#define PA_R_ARG         1u
#define PA_R_DB          2u   /* рейки немає в cmd-db / таблиця непридатна */
#define PA_R_FAIL        3u   /* залізо: див. Err* */
#define PA_R_PIN         4u   /* заборонено піном / Hold */
#define PA_R_KEPT        5u   /* TIMEOUT / UNSURE: нічого не знято (для викликача це успіх) */

/* помилки (засувки) */
#define PA_E_WL          1u   /* доступ поза білим списком (помилка коду): нічого не зроблено */
#define PA_E_IO          2u   /* Rd/Wr відмовив: вимкнення, SEH (лише помилка трансляції; SError / abort шини на ARM64 SEH не ловить), немає відображення */
#define PA_E_RB          3u   /* зворотне читання не збіглось */
#define PA_E_QSTATE      4u   /* канал не «вільний» / не «UP з дозволом» / дескриптор змінився */
#define PA_E_QTMO        5u   /* крок handshake (QStep) */
#define PA_E_QTMO_MSG    6u   /* AOP не забрав повідомлення за 1 с: один раз довжина 0 (як Linux qmp_send), без дзвінка */
#define PA_E_QBUSY       7u   /* у скриньці чуже повідомлення */
#define PA_E_TBUSY       8u   /* TCS0 не порожній / не idle до першого запису */
#define PA_E_TTMO        9u   /* немає COMPL: TCS не чіпаємо */
#define PA_E_LVL         10u  /* індекс >= рядків таблиці (другий рубіж) */
#define PA_E_RSC         11u  /* DRV_ID major != 2 або геометрія */

#define PA_PLAN_N        64u

/* Діагностика бута C (NOTES §10.28.5a, план bootc-tcs-risk-plan-20261205 §3-4): ЛИШЕ читання регістрів і журнал; жодного нового запису. */
#define PA_RING_N        8u           /* кільце транзакцій: останні 8 (RingN -- скільки було всього) */
#define PA_RT_LCX        1u           /* тип запису кільця: голос LCX (TCS0) */
#define PA_RT_LMX        2u           /* голос LMX (TCS0) */
#define PA_RT_QON        3u           /* QMP load_state on */
#define PA_RT_QOFF       4u           /* QMP load_state off */
#define PA_DB_IRQ        1u           /* TDoneBy: завершено за IRQ_STATUS b0 (основна ознака) */
#define PA_DB_COMPL      2u           /* TDoneBy: запасна ознака COMPL=1 && STATUS idle && у TPre COMPL був 0 */
#define PA_DB_TMO        3u           /* TDoneBy: тайм-аут 100 мс (0 -- ще не завершено / транзакції не було) */
#define PA_LATE_N        3u           /* пізні читання після тайм-ауту COMPL: +1 с, +10 с, +60 с */

typedef struct PA_IO {
    void *Ctx;
    int (*Rd)(void *Ctx, unsigned int Win, unsigned int Off, unsigned int *Val);   /* 0 => відмова */
    int (*Wr)(void *Ctx, unsigned int Win, unsigned int Off, unsigned int Val);
    void (*Wait)(void *Ctx, unsigned int Us);
    unsigned int (*NowMs)(void *Ctx);
} PA_IO;

typedef struct PA_PUB {                  /* лише unsigned int: REG_BINARY Adsp_St / Adsp_Dry */
    unsigned int Live;                   /* 1 => PaWr справді пише */
    unsigned int ErrAll, ErrQ, ErrT, ErrAt, ErrVal;      /* ErrAt = код << 24 | вікно << 20 | зсув (перша помилка) */
    unsigned int NRd[PA_W_N], NWr[PA_W_N];
    unsigned int MbOff, MbSize, MbLen;
    unsigned int QState, QOpen, QStep, QMsgN, QLoad;     /* QOpen: 1 handshake наш, 2 прийнято «UP»; QLoad: 1 on, 2 off */
    unsigned int DescA[PA_Q_WORDS], DescB[PA_Q_WORDS];
    unsigned int RscId, RscCfg, RscOk;
    unsigned int TPre[6], TcsN, TPolls, TStaleN, TFirst; /* TPre: STATUS, CTRL, CMDEN, WAITC, IRQ_ST, CMDST до запису */
    unsigned int DbRc, RAddr[2], RCnt[2], RTop[2];
    unsigned int Lvl[PA_CL_N][2], Agg[2], Hw[2];         /* Lvl[клієнт][рейка] -- 4 слова підряд: ADSP lcx, ADSP lmx, SLPI lcx, SLPI lmx
                                                          * (НЕ «lcx: 2 слова, lmx: 2 слова»); Agg / Hw -- [lcx, lmx] */
    unsigned int Pin, Hold, KeepN, PinSkipN, DropN, VoteN;   /* Pin / Hold -- маски клієнтів */
    unsigned int PlanN;
    struct { unsigned int At, Val; } Plan[PA_PLAN_N];    /* At = вікно << 28 | зсув */
    /* --- 3.0.0.28 діагностика C: нові поля ТІЛЬКИ в кінці, зсуви старих не змінились --- */
    unsigned int TIrqEn;                 /* DRV IRQ_ENABLE (лише читання) до запису, остання транзакція; dry теж */
    unsigned int TTmoSt, TTmoIrq, TTmoOp, TTmoMs; /* STATUS у мить тайм-ауту COMPL (поряд з ErrVal = CMD_STATUS), тип транзакції PA_RT_*, NowMs */
    unsigned int QAckMs;                 /* мс від дзвінка до ack QMP (довжина 0), остання повідомлення; тайм-аут => до виходу */
    unsigned int TLateOn, TLateN;        /* пізні читання: озброєно тайм-аутом / скільки зроблено */
    unsigned int TLateMs[PA_LATE_N];     /* фактичні мс після тайм-ауту на момент читання */
    unsigned int TLate[PA_LATE_N][3];    /* STATUS, CMD_STATUS, IRQ_STATUS */
    unsigned int RingN;                  /* усього транзакцій; запис i -- у Ring[i % PA_RING_N] */
    struct { unsigned int Type, Ms, CmdSt, St, Res, Aux, IrqEn, Irq; } Ring[PA_RING_N];
                                         /* TCS: Irq = IRQ_STATUS (b0 TCS0 -- ОСНОВНИЙ сигнал завершення), CmdSt/St = останні прочитані (вторинні), Aux = TPolls; QMP: CmdSt = St = 0, Aux = ack мс;
                                          * Res = 0 успіх, інакше код засувки (ErrT / ErrQ; 0x80 | ErrAll) */
    /* --- 3.0.0.28 pep-28 правка 2: ще в кінці --- */
    unsigned int TComplStale;            /* остання транзакція: у TPre CMD_STATUS COMPL != 0 => запасна ознака COMPL вимкнена, лишається лише IRQ */
    unsigned int TDoneBy;                /* остання транзакція: PA_DB_IRQ / PA_DB_COMPL / PA_DB_TMO (0 -- не дійшло до очікування або dry) */
    unsigned int RingBy[PA_RING_N];      /* TDoneBy кожного запису Ring (той самий індекс); QMP -- 0 */
    /* --- 3.0.0.29 рев'ю C: ще в кінці (PA_PUB 1248 -> 1256 Б) --- */
    unsigned int TPreAddr, TPreData;     /* лише dry (Adsp_Dry): що лишилось у TCS0 cmd0 ADDR (+0x34) / DATA (+0x38) до наших записів; ЛИШЕ читання.
                                          * У Adsp_St (живий екземпляр) обидва 0 */
} PA_PUB;

typedef struct PA_ST { PA_PUB P; PA_IO Io; } PA_ST;

/* Білий список: 1 => доступ дозволено. Off -- зсув у вікні; MbOff/MbSize -- перевірена геометрія скриньки (0 => ще немає). */
static int PaWlOk(unsigned int Win, unsigned int Off, unsigned int Acc, unsigned int MbOff, unsigned int MbSize)
{
    if ((Off & 3u) != 0) return 0;
    switch (Win) {
    case PA_W_CMDDB:
        return Acc == PA_ACC_RD && Off < PA_CMDDB_BYTES;
    case PA_W_MSGRAM:
        if (Off >= PA_MSGRAM_BYTES) return 0;
        if (MbSize != 0 && Off >= MbOff && Off - MbOff < PA_Q_BOX && Off - MbOff < MbSize) return Acc == PA_ACC_RD || Acc == PA_ACC_WR;
        if (Acc == PA_ACC_RD) return Off <= PA_QD_MOFF;
        return Acc == PA_ACC_WR && (Off == PA_QD_ULINK_ACK || Off == PA_QD_UCH_ACK || Off == PA_QD_MLINK || Off == PA_QD_MCH);
    case PA_W_IPCC:
        return Acc == PA_ACC_WR && Off == 0;
    case PA_W_TCS:
        if (Acc == PA_ACC_RD) return Off == PA_T_IRQ_EN || Off == PA_T_IRQ_ST || Off == PA_T_WAITC || Off == PA_T_CTRL ||
                                     Off == PA_T_STATUS || Off == PA_T_CMDEN || Off == PA_T_MSGID || Off == PA_T_ADDR ||
                                     Off == PA_T_DATA || Off == PA_T_CMDST;
        return Acc == PA_ACC_WR && (Off == PA_T_IRQ_CLR || Off == PA_T_CTRL || Off == PA_T_CMDEN || Off == PA_T_MSGID ||
                                    Off == PA_T_ADDR || Off == PA_T_DATA);
    case PA_W_RSC:
        return Acc == PA_ACC_RD && (Off == PA_R_ID || Off == PA_R_CFG);
    default:
        return 0;
    }
}

/* Кількість рівнів aux-таблиці (u16 LE) як у rpmhpd; 0 => непридатна (непарна/порожня/>32 Б/не зростає/<2 рівнів). */
static unsigned int PaLvlCount(const unsigned char *Aux, unsigned int AuxLen)
{
    unsigned int n, i, c, prev = 0;
    if (Aux == 0 || AuxLen == 0 || (AuxLen & 1u) != 0 || AuxLen > 2u * PA_LVL_MAXN) return 0;
    n = AuxLen / 2u;
    c = n;
    for (i = 0; i < n; i++) {
        unsigned int v = (unsigned int)Aux[2u * i] | ((unsigned int)Aux[2u * i + 1u] << 8);
        if (i > 0 && v == 0) { c = i; break; }
        if (i > 0 && v <= prev) return 0;
        prev = v;
    }
    return (c >= 2u) ? c : 0u;
}

/* ---------------- доступ ---------------- */
static void PaErr(PA_ST *s, unsigned int *Latch, unsigned int Code, unsigned int Win, unsigned int Off)
{
    if (*Latch == 0) *Latch = Code;
    if (s->P.ErrAt == 0) s->P.ErrAt = (Code << 24) | (Win << 20) | (Off & 0xFFFFFu);
}

static void PaInit(PA_ST *s, const PA_IO *Io, unsigned int Live)
{
    unsigned char *z = (unsigned char *)s;
    unsigned int i;
    for (i = 0; i < sizeof(*s); i++) z[i] = 0;
    if (Io != 0) s->Io = *Io;
    s->P.Live = (Live != 0) ? 1u : 0u;
    s->P.Hw[0] = s->P.Hw[1] = PA_HW_NONE;
}

static int PaRd(PA_ST *s, unsigned int Win, unsigned int Off, unsigned int *Val)
{
    *Val = 0;
    if (s->P.ErrAll != 0) return 0;
    if (!PaWlOk(Win, Off, PA_ACC_RD, s->P.MbOff, s->P.MbSize)) {
        PaErr(s, &s->P.ErrAll, PA_E_WL, Win, Off);
        return 0;
    }
    if (s->Io.Rd == 0 || !s->Io.Rd(s->Io.Ctx, Win, Off, Val)) {
        *Val = 0;
        PaErr(s, &s->P.ErrAll, PA_E_IO, Win, Off);
        return 0;
    }
    s->P.NRd[Win]++;
    return 1;
}

static int PaWr(PA_ST *s, unsigned int Win, unsigned int Off, unsigned int Val)
{
    if (s->P.ErrAll != 0) return 0;
    if (!PaWlOk(Win, Off, PA_ACC_WR, s->P.MbOff, s->P.MbSize)) {
        PaErr(s, &s->P.ErrAll, PA_E_WL, Win, Off);
        return 0;
    }
    if (s->P.Live == 0) {                                    /* dry: лише план */
        if (s->P.PlanN < PA_PLAN_N) {
            s->P.Plan[s->P.PlanN].At = (Win << 28) | Off;
            s->P.Plan[s->P.PlanN].Val = Val;
        }
        s->P.PlanN++;
        return 1;
    }
    if (s->Io.Wr == 0 || !s->Io.Wr(s->Io.Ctx, Win, Off, Val)) {
        PaErr(s, &s->P.ErrAll, PA_E_IO, Win, Off);
        return 0;
    }
    s->P.NWr[Win]++;
    return 1;
}

/* Запис і зворотне читання (Tries > 1 -- з опитуванням, для TCS). Не збіглось => засувка Latch, більше нічого. */
static int PaWrV(PA_ST *s, unsigned int *Latch, unsigned int Win, unsigned int Off, unsigned int Val, unsigned int Tries)
{
    unsigned int r = 0, i;
    if (*Latch != 0 || !PaWr(s, Win, Off, Val)) return 0;
    if (s->P.Live == 0) return 1;
    for (i = 0; i < Tries; i++) {
        if (!PaRd(s, Win, Off, &r)) return 0;
        if (r == Val) return 1;
        if (i + 1u < Tries) s->Io.Wait(s->Io.Ctx, PA_RB_US);
    }
    PaErr(s, Latch, PA_E_RB, Win, Off);
    s->P.ErrVal = r;
    return 0;
}

/* RPDB_RD для RpDbScan: кожне слово cmd-db -- теж через білий список. */
static int PaDbRd(void *Ctx, unsigned int Off, unsigned int *Dst, unsigned int Words)
{
    PA_ST *s = (PA_ST *)Ctx;
    unsigned int i;
    for (i = 0; i < Words; i++) if (!PaRd(s, PA_W_CMDDB, Off + 4u * i, &Dst[i])) return 0;
    return 1;
}

/* ---------------- cmd-db: адреси й верхній індекс lcx.lvl / lmx.lvl ---------------- */
static int PaRailSet(PA_ST *s, unsigned int Rail, unsigned int Usable, unsigned int Addr, const unsigned char *Aux,
                     unsigned int AuxLen)
{
    unsigned int n;
    s->P.RAddr[Rail] = s->P.RCnt[Rail] = s->P.RTop[Rail] = 0;
    if (Usable == 0 || Addr == 0 || (Addr & 3u) != 0 || (Addr >> 16) != PA_SLV_ARC) return 0;
    n = PaLvlCount(Aux, AuxLen);
    if (n == 0) return 0;
    s->P.RAddr[Rail] = Addr;
    s->P.RCnt[Rail] = n;
    s->P.RTop[Rail] = n - 1u;
    return 1;
}

/* Hdr -- 36 слів, Rec -- RPDB_REC_MAX записів (тимчасові, викликача). 1 => обидві рейки придатні. */
static int PaRailsScan(PA_ST *s, unsigned int *Hdr, RPDB_REC *Rec)
{
    static const char n0[8] = { 'l', 'c', 'x', '.', 'l', 'v', 'l', 0 }, n1[8] = { 'l', 'm', 'x', '.', 'l', 'v', 'l', 0 };
    RPDB_WANT w[2];
    RPDB_STAT st;
    unsigned int i, ok = 1;

    for (i = 0; i < 8u; i++) {
        w[0].Id[i] = (unsigned char)n0[i];
        w[1].Id[i] = (unsigned char)n1[i];
    }
    s->P.DbRc = RpDbScan(PaDbRd, s, PA_CMDDB_BYTES, Hdr, Rec, w, 2u, &st);
    for (i = 0; i < 2u; i++) {
        if (!PaRailSet(s, i, (s->P.DbRc == RPDB_OK) ? w[i].Usable : 0u, w[i].Addr, w[i].Aux, w[i].AuxLen)) ok = 0;
    }
    if (s->P.RAddr[0] != 0 && s->P.RAddr[0] == s->P.RAddr[1]) {      /* дві рейки з однією адресою -- не та таблиця */
        s->P.RCnt[0] = s->P.RCnt[1] = 0;
        ok = 0;
    }
    return (int)ok;
}

/* ---------------- RSC: версія розкладки ---------------- */
static int PaRscCheck(PA_ST *s)
{
    unsigned int id, cfg;
    s->P.RscOk = 0;
    if (!PaRd(s, PA_W_RSC, PA_R_ID, &id) || !PaRd(s, PA_W_RSC, PA_R_CFG, &cfg)) return 0;
    s->P.RscId = id;
    s->P.RscCfg = cfg;
    if (((id >> 16) & 0xFFu) != PA_RSC_MAJOR || ((cfg >> (6u * PA_DRV_ID)) & 0x3Fu) == 0 || ((cfg >> 27) & 0x1Fu) == 0) {
        PaErr(s, &s->P.ErrT, PA_E_RSC, PA_W_RSC, PA_R_ID);
        s->P.ErrVal = id;
        return 0;
    }
    s->P.RscOk = 1;
    return 1;
}

/* ---------------- QMP ---------------- */
static int PaQmpGeo(const unsigned int *d, unsigned int *Off, unsigned int *Size)
{
    unsigned int off = d[PA_QD_MOFF / 4u], size = d[PA_QD_MSIZE / 4u];
    if (d[0] != PA_Q_MAGIC || d[1] != 1u) return 0;
    if ((off & 3u) != 0 || off < PA_QD_MOFF + 4u || off >= PA_MSGRAM_BYTES || size < PA_Q_BOX || size > PA_MSGRAM_BYTES - off) return 0;
    *Off = off;
    *Size = size;
    return 1;
}

static int PaQmpSnap(PA_ST *s, unsigned int *d)
{
    unsigned int i;
    for (i = 0; i < PA_Q_WORDS; i++) if (!PaRd(s, PA_W_MSGRAM, 4u * i, &d[i])) return 0;
    return 1;
}

/* Два знімки вже перевіреної геометрії + довжина у скриньці => стан (design §2.4, зверху вниз). Без доступу до заліза. */
static unsigned int PaQmpClassify(const unsigned int *a, const unsigned int *b, unsigned int BoxLen)
{
    static const unsigned char S[8] = { PA_QD_ULINK, PA_QD_ULINK_ACK, PA_QD_UCH, PA_QD_UCH_ACK,
                                        PA_QD_MLINK, PA_QD_MLINK_ACK, PA_QD_MCH, PA_QD_MCH_ACK };
    unsigned int i, up = 0, upRest = 0, o, z;

    if (!PaQmpGeo(a, &o, &z) || !PaQmpGeo(b, &o, &z)) return PA_QS_DESC;
    for (i = 0; i < PA_Q_WORDS; i++) if (a[i] != b[i]) return PA_QS_MOVING;
    if (BoxLen != 0) return PA_QS_BOXBUSY;
    for (i = 0; i < 8u; i++) {
        unsigned int v = a[S[i] / 4u];
        if (v != 0 && v != PA_Q_UP && v != PA_Q_DOWN) return PA_QS_FOREIGN;
        if (v == PA_Q_UP) {
            up++;
            if (S[i] != PA_QD_ULINK) upRest++;
        }
    }
    if (up == 8u) return PA_QS_UP;
    if (upRest != 0) return PA_QS_PART;
    return PA_QS_FREE;
}

/* Лише читання: знімки, геометрія, довжина у скриньці, стан. */
static int PaQmpProbe(PA_ST *s)
{
    unsigned int off, size, len = 0;

    s->P.QState = PA_QS_NONE;
    if (!PaQmpSnap(s, s->P.DescA)) return 0;
    s->Io.Wait(s->Io.Ctx, PA_Q_GAP_US);
    if (!PaQmpSnap(s, s->P.DescB)) return 0;
    if (!PaQmpGeo(s->P.DescA, &off, &size) || !PaQmpGeo(s->P.DescB, &off, &size)) {
        s->P.QState = PA_QS_DESC;
        return 1;
    }
    s->P.MbOff = off;
    s->P.MbSize = size;
    if (!PaRd(s, PA_W_MSGRAM, off, &len)) return 0;
    s->P.MbLen = len;
    s->P.QState = PaQmpClassify(s->P.DescA, s->P.DescB, len);
    return 1;
}

static int PaKick(PA_ST *s)
{
    return PaWr(s, PA_W_IPCC, 0u, PA_IPCC_VAL);               /* SEND_ID = (IPCC_CLIENT_AOP << 16) | IPCC_MPROC_SIGNAL_GLINK_QMP = 0 */
}

static int PaQWait(PA_ST *s, unsigned int Off, unsigned int Want, unsigned int Code)
{
    unsigned int v, t0;
    if (s->P.Live == 0) return 1;
    t0 = s->Io.NowMs(s->Io.Ctx);
    for (;;) {
        if (!PaRd(s, PA_W_MSGRAM, Off, &v)) return 0;
        if (v == Want) return 1;
        if (s->Io.NowMs(s->Io.Ctx) - t0 >= PA_Q_TMO_MS) {
            PaErr(s, &s->P.ErrQ, Code, PA_W_MSGRAM, Off);
            s->P.ErrVal = v;
            return 0;
        }
        s->Io.Wait(s->Io.Ctx, 1000u);
    }
}

/* Дескриптор і геометрія ті самі, що під час проби (4 читання). */
static int PaQmpGeoSame(PA_ST *s)
{
    unsigned int m, v, z, o;
    if (!PaRd(s, PA_W_MSGRAM, 0u, &m) || !PaRd(s, PA_W_MSGRAM, 4u, &v) || !PaRd(s, PA_W_MSGRAM, PA_QD_MSIZE, &z) ||
        !PaRd(s, PA_W_MSGRAM, PA_QD_MOFF, &o)) return 0;
    return m == PA_Q_MAGIC && v == 1u && z == s->P.MbSize && o == s->P.MbOff && s->P.MbSize != 0;
}

/* «Вільно» => handshake (4 записи стану, 3 дзвінки); «усі UP» => лише з UpOk і без записів; інше => відмова без записів. */
static int PaQmpOpen(PA_ST *s, unsigned int UpOk)
{
    unsigned int v, ch = 0;

    if (s->P.ErrQ != 0 || s->P.ErrAll != 0) return 0;
    if (s->P.QOpen != 0) return 1;
    if (!PaQmpProbe(s)) return 0;
    if (s->P.QState == PA_QS_UP && UpOk != 0) {
        s->P.QOpen = 2;
        return 1;
    }
    if (s->P.QState != PA_QS_FREE) {
        PaErr(s, &s->P.ErrQ, PA_E_QSTATE, PA_W_MSGRAM, s->P.QState);
        return 0;
    }
    s->P.QStep = 1;
    if (!PaRd(s, PA_W_MSGRAM, PA_QD_ULINK, &v) || !PaWrV(s, &s->P.ErrQ, PA_W_MSGRAM, PA_QD_ULINK_ACK, v, 1u)) return 0;
    if (!PaWrV(s, &s->P.ErrQ, PA_W_MSGRAM, PA_QD_MLINK, PA_Q_UP, 1u) || !PaKick(s)) return 0;
    if (!PaQWait(s, PA_QD_MLINK_ACK, PA_Q_UP, PA_E_QTMO)) goto close;
    s->P.QStep = 2;
    if (!PaWrV(s, &s->P.ErrQ, PA_W_MSGRAM, PA_QD_MCH, PA_Q_UP, 1u)) return 0;
    ch = 1;
    if (!PaKick(s)) return 0;
    if (!PaQWait(s, PA_QD_UCH, PA_Q_UP, PA_E_QTMO)) goto close;
    s->P.QStep = 3;
    if (!PaWrV(s, &s->P.ErrQ, PA_W_MSGRAM, PA_QD_UCH_ACK, PA_Q_UP, 1u) || !PaKick(s)) return 0;
    if (!PaQWait(s, PA_QD_MCH_ACK, PA_Q_UP, PA_E_QTMO)) goto close;
    s->P.QStep = 4;
    s->P.QOpen = 1;
    return 1;
close:
    /* design §3.5: лише тайм-аут кроку з цілим дескриптором -- один раз CH=DOWN (якщо писали), LINK=DOWN, один дзвінок */
    if (s->P.ErrAll == 0 && s->P.ErrQ == PA_E_QTMO && PaQmpGeoSame(s)) {
        if (ch != 0) (void)PaWr(s, PA_W_MSGRAM, PA_QD_MCH, PA_Q_DOWN);
        (void)PaWr(s, PA_W_MSGRAM, PA_QD_MLINK, PA_Q_DOWN);
        (void)PaKick(s);
    }
    return 0;
}

/* Журнал транзакцій: кільце фіксованого розміру, лише пам'ять. */
static void PaRing(PA_ST *s, unsigned int Type, unsigned int Ms, unsigned int CmdSt, unsigned int St, unsigned int Res,
                   unsigned int Aux, unsigned int IrqEn, unsigned int Irq, unsigned int DoneBy)
{
    unsigned int i = s->P.RingN % PA_RING_N;
    s->P.Ring[i].Type = Type;
    s->P.Ring[i].Ms = Ms;
    s->P.Ring[i].CmdSt = CmdSt;
    s->P.Ring[i].St = St;
    s->P.Ring[i].Res = Res;
    s->P.Ring[i].Aux = Aux;
    s->P.Ring[i].IrqEn = IrqEn;
    s->P.Ring[i].Irq = Irq;
    s->P.RingBy[i] = DoneBy;
    s->P.RingN++;
}

/* Код результату для кільця: 0 успіх; ErrT / ErrQ -- свої коди; ErrAll -- 0x80 | код. */
static unsigned int PaRes(const PA_ST *s, unsigned int Ok, const unsigned int *Latch)
{
    if (Ok != 0) return 0;
    if (*Latch != 0) return *Latch;
    return (s->P.ErrAll != 0) ? (0x80u | s->P.ErrAll) : 0xFFu;
}

/* Пізні читання після тайм-ауту COMPL (ЛИШЕ читання STATUS, CMD_STATUS, IRQ_STATUS; без записів, без залежності від ErrT/kill).
 * Кличе тік драйвера. 1 => зроблено одне читання (за один виклик -- одне). Фактичний час після тайм-ауту -- у TLateMs. */
static unsigned int PaLate(PA_ST *s)
{
    static const unsigned int due[PA_LATE_N] = { 1000u, 10000u, 60000u };
    unsigned int n = s->P.TLateN, now, a, b, c;

    if (s->P.TLateOn == 0 || n >= PA_LATE_N || s->P.ErrAll != 0) return 0;
    now = s->Io.NowMs(s->Io.Ctx);
    if (now - s->P.TTmoMs < due[n]) return 0;
    if (!PaRd(s, PA_W_TCS, PA_T_STATUS, &a) || !PaRd(s, PA_W_TCS, PA_T_CMDST, &b) || !PaRd(s, PA_W_TCS, PA_T_IRQ_ST, &c)) return 0;
    s->P.TLate[n][0] = a;
    s->P.TLate[n][1] = b;
    s->P.TLate[n][2] = c;
    s->P.TLateMs[n] = now - s->P.TTmoMs;
    s->P.TLateN = n + 1u;
    return 1;
}

/* Чи пізнє читання вже пора (без доступу до заліза; для тіку, щоб не брати замок дарма). */
static unsigned int PaLateDue(const PA_ST *s)
{
    static const unsigned int due[PA_LATE_N] = { 1000u, 10000u, 60000u };
    if (s->P.TLateOn == 0 || s->P.TLateN >= PA_LATE_N || s->P.ErrAll != 0) return 0;
    return (s->Io.NowMs(s->Io.Ctx) - s->P.TTmoMs >= due[s->P.TLateN]) ? 1u : 0u;
}

/* 64 байти, доповнені нулями: як snprintf у Linux qmp_send. */
static void PaMsg(unsigned char *m, unsigned int On)
{
    static const char a[] = "{class: image, res: load_state, name: adsp, val: ";
    unsigned int i, n = 0;
    for (i = 0; i < PA_Q_MSG_LEN; i++) m[i] = 0;
    for (i = 0; a[i] != 0; i++) m[n++] = (unsigned char)a[i];
    m[n++] = 'o';
    if (On != 0) {
        m[n++] = 'n';
    } else {
        m[n++] = 'f';
        m[n++] = 'f';
    }
    m[n++] = '}';
}

/* Текст, довжина 64, зворотне читання довжини, дзвінок, чекати довжину 0 (1 с). Тайм-аут => засувка і ОДИН запис довжини 0
 * (Linux v6.12 qcom_aoss.c:261-266: «Clear message from buffer», writel(0, qmp->msgram + qmp->offset)), щоб AOP не виконав
 * повідомлення пізніше, коли модуль уже вважає його невдалим; без дзвінка, без зворотного читання, без повтору. */
static int PaQmpTx(PA_ST *s, unsigned int On, unsigned int *Started, unsigned int *Ack)
{
    unsigned char m[PA_Q_MSG_LEN];
    unsigned int d[PA_Q_WORDS], i, v, off, size, tk;

    if (s->P.ErrQ != 0 || s->P.ErrAll != 0 || s->P.QOpen == 0) return 0;
    *Started = 1;
    if (!PaQmpSnap(s, d)) return 0;
    if (!PaQmpGeo(d, &off, &size) || off != s->P.MbOff || size != s->P.MbSize ||
        (s->P.Live != 0 && (d[PA_QD_MLINK_ACK / 4u] != PA_Q_UP || d[PA_QD_MCH_ACK / 4u] != PA_Q_UP ||
                            d[PA_QD_UCH / 4u] != PA_Q_UP))) {
        PaErr(s, &s->P.ErrQ, PA_E_QSTATE, PA_W_MSGRAM, PA_QD_MOFF);
        return 0;
    }
    if (!PaRd(s, PA_W_MSGRAM, off, &v)) return 0;
    if (v != 0) {
        PaErr(s, &s->P.ErrQ, PA_E_QBUSY, PA_W_MSGRAM, off);
        s->P.ErrVal = v;
        return 0;
    }
    PaMsg(m, On);
    for (i = 0; i < PA_Q_MSG_LEN; i += 4u) {
        v = (unsigned int)m[i] | ((unsigned int)m[i + 1u] << 8) | ((unsigned int)m[i + 2u] << 16) | ((unsigned int)m[i + 3u] << 24);
        if (!PaWr(s, PA_W_MSGRAM, off + 4u + i, v)) return 0;
    }
    if (!PaWrV(s, &s->P.ErrQ, PA_W_MSGRAM, off, PA_Q_MSG_LEN, 1u)) return 0;
    tk = s->Io.NowMs(s->Io.Ctx);
    if (!PaKick(s)) return 0;
    v = PaQWait(s, off, 0u, PA_E_QTMO_MSG);
    if (s->P.Live != 0) *Ack = s->P.QAckMs = s->Io.NowMs(s->Io.Ctx) - tk;   /* і на тайм-ауті: скільки чекали */
    if (!v) {
        if (s->P.ErrAll == 0 && s->P.ErrQ == PA_E_QTMO_MSG) (void)PaWr(s, PA_W_MSGRAM, off, 0u);   /* зняти повідомлення; дзвінка немає */
        return 0;
    }
    s->P.QMsgN++;
    if (s->P.Live != 0) s->P.QLoad = (On != 0) ? 1u : 2u;
    return 1;
}

static int PaQmpSend(PA_ST *s, unsigned int On)
{
    unsigned int st = 0, ack = 0, t0 = s->Io.NowMs(s->Io.Ctx);
    int r = PaQmpTx(s, On, &st, &ack);
    if (st != 0) PaRing(s, (On != 0) ? PA_RT_QON : PA_RT_QOFF, t0, 0, 0, PaRes(s, (unsigned int)r, &s->P.ErrQ), ack, 0, 0, 0);
    return r;
}

/* ---------------- TCS0: одна команда на транзакцію ---------------- */
/* X: [0] CMD_STATUS, [1] STATUS (останні прочитані), [2] TPolls, [3] IRQ_ENABLE, [4] транзакцію почато (пройдено ворота), [5] IRQ_STATUS, [6] TDoneBy. */
static int PaTcsTx(PA_ST *s, unsigned int Type, unsigned int Addr, unsigned int Data, unsigned int *X)
{
    unsigned int v = 0, st = 0, irq = 0, t0, first = 1;
    unsigned int *L = &s->P.ErrT;

    if (s->P.ErrT != 0 || s->P.ErrAll != 0 || s->P.RscOk == 0) return 0;
    X[4] = 1;
    s->P.TDoneBy = 0;
    s->P.TComplStale = 0;
    if (!PaRd(s, PA_W_TCS, PA_T_STATUS, &s->P.TPre[0]) || !PaRd(s, PA_W_TCS, PA_T_CTRL, &s->P.TPre[1]) ||
        !PaRd(s, PA_W_TCS, PA_T_CMDEN, &s->P.TPre[2]) || !PaRd(s, PA_W_TCS, PA_T_WAITC, &s->P.TPre[3]) ||
        !PaRd(s, PA_W_TCS, PA_T_IRQ_ST, &s->P.TPre[4]) || !PaRd(s, PA_W_TCS, PA_T_CMDST, &s->P.TPre[5]) ||
        !PaRd(s, PA_W_TCS, PA_T_IRQ_EN, &s->P.TIrqEn)) return 0;       /* IRQ_EN лише читаємо; у критерії TBUSY його немає */
    X[0] = s->P.TPre[5];
    X[1] = s->P.TPre[0];
    X[3] = s->P.TIrqEn;
    X[5] = s->P.TPre[4];
    s->P.TComplStale = ((s->P.TPre[5] & PA_CMDST_COMPL) != 0) ? 1u : 0u;      /* COMPL уже стояв до тригера: запасна ознака вимкнена */
    if ((s->P.TPre[0] & 1u) == 0 || s->P.TPre[1] != 0 || s->P.TPre[2] != 0 || s->P.TPre[3] != 0 || (s->P.TPre[4] & 1u) != 0) {
        PaErr(s, L, PA_E_TBUSY, PA_W_TCS, PA_T_STATUS);
        return 0;
    }
    if (!PaWrV(s, L, PA_W_TCS, PA_T_MSGID, PA_MSGID_WR, PA_RB_TRIES) || !PaWrV(s, L, PA_W_TCS, PA_T_ADDR, Addr, PA_RB_TRIES) ||
        !PaWrV(s, L, PA_W_TCS, PA_T_DATA, Data, PA_RB_TRIES) || !PaWrV(s, L, PA_W_TCS, PA_T_CMDEN, 1u, PA_RB_TRIES) ||
        !PaWrV(s, L, PA_W_TCS, PA_T_CTRL, 0u, PA_RB_TRIES) || !PaWrV(s, L, PA_W_TCS, PA_T_CTRL, PA_CTRL_EN, PA_RB_TRIES)) return 0;
    if (!PaWr(s, PA_W_TCS, PA_T_CTRL, PA_CTRL_EN | PA_CTRL_TRIG)) return 0;
    if (s->P.Live != 0) {
        if ((s->P.TPre[5] & PA_CMDST_COMPL) != 0) {          /* старий COMPL: не відрізнити від нового, даємо час [?] */
            s->P.TStaleN++;
            s->Io.Wait(s->Io.Ctx, PA_T_STALE_US);
        } else {
            s->Io.Wait(s->Io.Ctx, PA_T_POLL_US);
        }
        t0 = s->Io.NowMs(s->Io.Ctx);
        for (s->P.TPolls = 0;; s->P.TPolls++) {
            if (!PaRd(s, PA_W_TCS, PA_T_CMDST, &v) || !PaRd(s, PA_W_TCS, PA_T_STATUS, &st) || !PaRd(s, PA_W_TCS, PA_T_IRQ_ST, &irq)) return 0;
            X[0] = v;
            X[1] = st;
            X[5] = irq;
            X[2] = s->P.TPolls;
            if (first != 0) {
                s->P.TFirst = v;
                first = 0;
            }
            if ((irq & 1u) != 0) {                              /* основна ознака -- IRQ_STATUS b0 (як UEFI RpmhDxe churn_all) */
                s->P.TDoneBy = X[6] = PA_DB_IRQ;
                break;
            }
            if (s->P.TComplStale == 0 && (v & PA_CMDST_COMPL) != 0 && (st & 1u) != 0) {   /* запасна: COMPL (новий, у TPre його не було) і STATUS idle */
                s->P.TDoneBy = X[6] = PA_DB_COMPL;
                break;
            }
            if (s->Io.NowMs(s->Io.Ctx) - t0 >= PA_T_TMO_MS) {   /* TCS не чіпаємо: команда може ще виконуватись */
                PaErr(s, L, PA_E_TTMO, PA_W_TCS, PA_T_CMDST);
                s->P.ErrVal = v;
                s->P.TTmoIrq = irq;
                s->P.TTmoSt = st;                               /* STATUS у мить тайм-ауту -- окремо від ErrVal = CMD_STATUS */
                s->P.TTmoOp = Type;
                s->P.TTmoMs = s->Io.NowMs(s->Io.Ctx);
                s->P.TDoneBy = X[6] = PA_DB_TMO;
                s->P.TLateOn = 1;                               /* озброєно пізні читання (лише читання, з тіку) */
                return 0;
            }
            s->Io.Wait(s->Io.Ctx, PA_T_POLL_US);
        }
    }
    /* прибирання як tcs_tx_done: зняти тригер, зняти режим, CMD_ENABLE = 0, IRQ_CLEAR лише якщо біт стоїть */
    if (!PaWrV(s, L, PA_W_TCS, PA_T_CTRL, PA_CTRL_EN, PA_RB_TRIES) || !PaWrV(s, L, PA_W_TCS, PA_T_CTRL, 0u, PA_RB_TRIES) ||
        !PaWrV(s, L, PA_W_TCS, PA_T_CMDEN, 0u, PA_RB_TRIES)) return 0;
    if (!PaRd(s, PA_W_TCS, PA_T_IRQ_ST, &v)) return 0;
    if ((v & 1u) != 0 && !PaWr(s, PA_W_TCS, PA_T_IRQ_CLR, 1u)) return 0;
    s->P.TcsN++;
    return 1;
}

static int PaTcsSend(PA_ST *s, unsigned int Type, unsigned int Addr, unsigned int Data)
{
    unsigned int x[7] = { 0, 0, 0, 0, 0, 0, 0 }, t0 = s->Io.NowMs(s->Io.Ctx);
    int r = PaTcsTx(s, Type, Addr, Data, x);
    if (x[4] != 0) PaRing(s, Type, t0, x[0], x[1], PaRes(s, (unsigned int)r, &s->P.ErrT), x[2], x[3], x[5], x[6]);
    return r;
}

/* ---------------- голоси ---------------- */
static void PaAgg(PA_ST *s)
{
    unsigned int r, c;
    for (r = 0; r < 2u; r++) {
        unsigned int m = 0;
        for (c = 0; c < PA_CL_N; c++) if (s->P.Lvl[c][r] > m) m = s->P.Lvl[c][r];
        s->P.Agg[r] = m;
    }
}

/* Пише агрегат рейки, якщо він відрізняється від того, що вже в TCS. У TCS -- ІНДЕКС hlvl, ніколи не vlvl. */
static int PaRailWrite(PA_ST *s, unsigned int r)
{
    if (s->P.Agg[r] == s->P.Hw[r]) return 1;
    if (s->P.Hw[r] == PA_HW_NONE && s->P.Agg[r] == 0) return 1;      /* нашого голосу не було: знімати нічого */
    if (s->P.RCnt[r] == 0 || s->P.Agg[r] >= s->P.RCnt[r]) {
        PaErr(s, &s->P.ErrT, PA_E_LVL, PA_W_TCS, PA_T_DATA);
        return 0;
    }
    if (!PaTcsSend(s, (r == 0) ? PA_RT_LCX : PA_RT_LMX, s->P.RAddr[r], s->P.Agg[r])) return 0;
    if (s->P.Live != 0) s->P.Hw[r] = s->P.Agg[r];
    return 1;
}

/* Lcx/Lmx: PA_LVL_TOP або індекс < рядків таблиці cmd-db. Порядок як Linux adsp_pds_enable: lcx, потім lmx. */
static unsigned int PaVote(PA_ST *s, unsigned int Client, unsigned int Lcx, unsigned int Lmx)
{
    unsigned int in[2], old[2], r;

    if (Client >= PA_CL_N) return PA_R_ARG;
    in[0] = Lcx;
    in[1] = Lmx;
    for (r = 0; r < 2u; r++) {
        if (s->P.RCnt[r] == 0) return PA_R_DB;
        if (in[r] == PA_LVL_TOP) in[r] = s->P.RTop[r];
        else if (in[r] >= s->P.RCnt[r]) return PA_R_ARG;
    }
    for (r = 0; r < 2u; r++) {
        old[r] = s->P.Lvl[Client][r];
        s->P.Lvl[Client][r] = in[r];
    }
    PaAgg(s);
    for (r = 0; r < 2u; r++) {
        if (PaRailWrite(s, r)) continue;
        s->P.Lvl[Client][0] = old[0];                        /* засувка вже стоїть: далі нічого не пишеться */
        s->P.Lvl[Client][1] = old[1];
        PaAgg(s);
        return PA_R_FAIL;
    }
    s->P.VoteN++;
    return PA_R_OK;
}

/* pipadsp кличе ПЕРЕД AUTH_AND_RESET: відтепер автозняття, Drop(PREAUTH) і load_state off заборонені. Без доступу до заліза. */
static unsigned int PaPin(PA_ST *s, unsigned int Client)
{
    if (Client >= PA_CL_N) return PA_R_ARG;
    s->P.Pin |= 1u << Client;
    return PA_R_OK;
}

static unsigned int PaLoad(PA_ST *s, unsigned int Client, unsigned int On, unsigned int UpOk)
{
    if (Client != PA_CL_ADSP) return PA_R_ARG;
    if (On != 0) return (PaQmpOpen(s, UpOk) && PaQmpSend(s, 1u)) ? PA_R_OK : PA_R_FAIL;
    if (((s->P.Pin | s->P.Hold) & (1u << Client)) != 0) {
        s->P.PinSkipN++;
        return PA_R_PIN;
    }
    if (s->P.QLoad != 1u) return PA_R_OK;                    /* «on» від нас не було: знімати нічого */
    return PaQmpSend(s, 0u) ? PA_R_OK : PA_R_FAIL;
}

/* Лише голоси LCX/LMX. load_state off -- окрема операція PaLoad(.., 0): викликач шле її після Drop (порядок як Linux на
 * помилці старту: adsp_pds_disable, потім qcom_q6v5_unprepare) і лише після PREAUTH без піна або AUTHFAIL. */
static unsigned int PaDrop(PA_ST *s, unsigned int Client, unsigned int Reason)
{
    unsigned int bit, r, ok = 1;

    if (Client >= PA_CL_N) return PA_R_ARG;
    bit = 1u << Client;
    switch (Reason) {
    case PA_DR_TIMEOUT:                                      /* AUTH був rc = 0 або невизначений: нічого не знімати */
    case PA_DR_UNSURE:
        s->P.Pin |= bit;
        s->P.Hold |= bit;
        s->P.KeepN++;
        return PA_R_KEPT;
    case PA_DR_PREAUTH:
        if (((s->P.Pin | s->P.Hold) & bit) != 0) {
            s->P.PinSkipN++;
            return PA_R_PIN;
        }
        break;
    case PA_DR_AUTHFAIL:                                     /* певна відмова TZ: ADSP не стартував */
        if ((s->P.Hold & bit) != 0) {
            s->P.PinSkipN++;
            return PA_R_PIN;
        }
        s->P.Pin &= ~bit;
        break;
    case PA_DR_HANDOVER:                                     /* рейки тримає сам ADSP; load_state лишається on до вимкнення */
        s->P.Pin &= ~bit;
        s->P.Hold |= bit;
        break;
    default:
        return PA_R_ARG;
    }
    s->P.Lvl[Client][0] = s->P.Lvl[Client][1] = 0;
    PaAgg(s);
    for (r = 0; r < 2u; r++) if (!PaRailWrite(s, r)) ok = 0;
    s->P.DropN++;
    return (ok != 0) ? PA_R_OK : PA_R_FAIL;
}

/* D0Exit / FailSafe: як збій до AUTH -- Drop(PREAUTH) кожного клієнта, потім окремо load_state off. Під піном / Hold обидві
 * операції відмовляють і нічого не пишуть. */
static void PaAutoDrop(PA_ST *s)
{
    unsigned int c;
    for (c = 0; c < PA_CL_N; c++) (void)PaDrop(s, c, PA_DR_PREAUTH);
    (void)PaLoad(s, PA_CL_ADSP, 0u, 0u);
}

/* Dry-прогін для плану: RSC, проба каналу, «on», голос top. Викликати на екземплярі з Live = 0 після PaRailsScan. */
static void PaDryPlan(PA_ST *s, unsigned int UpOk)
{
    (void)PaRscCheck(s);
    if (s->P.Live == 0 && s->P.RscOk != 0) {                 /* залишок попередньої команди в TCS0: лише читання, для звіту */
        if (PaRd(s, PA_W_TCS, PA_T_ADDR, &s->P.TPreAddr)) (void)PaRd(s, PA_W_TCS, PA_T_DATA, &s->P.TPreData);
    }
    if (PaQmpOpen(s, UpOk)) (void)PaQmpSend(s, 1u);
    (void)PaVote(s, PA_CL_ADSP, PA_LVL_TOP, PA_LVL_TOP);
}

/* Чи дозволяє dry-результат реальні дії (режим 2 після dry, режим 3 перед першою дією). */
static int PaDryClean(const PA_PUB *p, unsigned int UpOk)
{
    if (p->Live != 0 || p->ErrAll != 0 || p->ErrQ != 0 || p->ErrT != 0) return 0;
    if (p->QState != PA_QS_FREE && !(p->QState == PA_QS_UP && UpOk != 0)) return 0;
    return p->RscOk != 0 && p->RCnt[0] >= 2u && p->RCnt[1] >= 2u && p->PlanN != 0 && p->PlanN <= PA_PLAN_N;
}
