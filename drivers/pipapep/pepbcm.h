// SPDX-License-Identifier: MIT
/*
 * pepbcm.h -- 3.0.0.33: чиста логіка модуля «DDR/BCM» (голоси BCM SH4/SH0/MC0/ACV шляху CPU->EBI через APPS RSC DRV2, TCS1),
 * без WDK. Включають pipapep_bcm.h (драйвер) і test/bcmsim.c (хост): тестується ТОЙ САМИЙ код. NOTES §10.33,
 * plans/ddr-bcm-design-20261215.md.
 *
 * !!! Запис голосів (BcmMode 2 + BcmWriteOk 1) ПОТРЕБУЄ рев'ю opus, бенчмарку Windows і Y власника. До того -- лише BcmMode 1. !!!
 *
 * Джерела (L = Linux, локально repos/pipa-mainline-base; DT = arch/arm64/boot/dts/qcom/sm8250.dtsi):
 *   BCM/вузли     drivers/interconnect/qcom/sm8250.c: chm_apps :367 (ch 2, bw 32) -> bcm_sh4 :1476; qns_llcc :1119 (ch 4, bw 16)
 *                 -> bcm_sh0 :1413 (keepalive); ebi :1158 (ch 4, bw 4) -> bcm_mc0 :1406 (keepalive), bcm_acv :1398 (enable_mask BIT(3)).
 *   формула       drivers/interconnect/qcom/bcm-voter.c bcm_aggregate / bcm_aggregate_mask / tcs_cmd_gen / tcs_list_gen;
 *                 vote_scale 1000 (icc-rpmh.c:183-184); aux cmd-db = struct bcm_db { le32 unit; le16 width; u8 vcd; u8 rsv }
 *                 (icc-rpmh.h:49-54). Слово: BCM_TCS_CMD (include/soc/qcom/tcs.h:66-77): commit b30, valid b29, x 27:14, y 13:0.
 *   RSC           apps_rsc drv-id 2, tcs-offset 0xd00, tcs-config ACTIVE 2 першим (DT :6163-6176) => TCS0, TCS1 = ACTIVE;
 *                 крок TCS 0x2A0, розкладка v2.7 як pepadsp.h (WAITC +0x10, CTRL +0x14, STATUS +0x18, CMD_ENABLE +0x1C,
 *                 команда j: MSGID +0x30, ADDR +0x34, DATA +0x38, CMD_STATUS +0x3C, крок 0x14); IRQ_ENABLE/STATUS/CLEAR
 *                 +0x00/+0x04/+0x08 від tcs-offset -- регістри DRV, біт n = TCSn.
 *
 * Правила (перевіряють test/bcmsim.c і test/bcmguard.py):
 *   - кожен доступ -- через BcmRd/BcmWr => BcmWlOk. Запис дозволено ЛИШЕ в TCS1 (CTRL, CMD_ENABLE, MSGID/ADDR/DATA команд 0..3)
 *     і в DRV IRQ_CLEAR (0xD08) рівно значенням 0x2 (біт TCS1; так Linux tcs_tx_done знімає IRQ свого TCS). TCS0/2..8, RSC
 *     ID/CFG, cmd-db, PMIC/SPMI -- ніколи (вікон для них немає взагалі, крім читання cmd-db і RSC).
 *   - Live = 0 (BcmMode 1 або 2 без BcmWriteOk) => BcmWr не пише нічого, лише план (Plan).
 *   - перед транзакцією TCS1 мусить бути idle (STATUS b0 = 1, CTRL = 0, CMD_ENABLE = 0, IRQ_STATUS b1 = 0), інакше без записів.
 *   - голоси -- окремою транзакцією на кожен VCD (за зростанням VCD, як cmp_vcd), commit на останній команді VCD.
 *   - помилка до тригера (readback) => прибрати TCS1 і ВІДКОТИТИ вже змінені групи до попередніх слів (Lkg); тайм-аут після
 *     тригера => TCS1 вважається зайнятим, жодного запису більше (відкату немає: TCS1 недоступний). Будь-яка помилка => засувка.
 *   - кап TSENS (як TsCap): T1 = 75 °C => стеля normal (2092), T2 = 80 °C => стеля floor (1017); датчик невалідний / застарілий
 *     BadRun тіків поспіль => стеля floor; вниз (зняття капу) -- по одному рівню після MinS справних тіків з T <= поріг - Hyst.
 */
#ifndef PEPBCM_H
#define PEPBCM_H
#include "rpmh_core.h"

#ifndef BCM_XCHG                         /* драйвер: InterlockedExchange (колбеки PPM на будь-якому IRQL) */
#define BCM_XCHG(p, v)   (*(p) = (v))
#endif

#define BCM_N            4u
#define BCM_I_SH4        0u
#define BCM_I_SH0        1u
#define BCM_I_MC0        2u
#define BCM_I_ACV        3u
#define BCM_LVL_N        3u
#define BCM_LVL_FLOOR    0u              /* DDR 1017 МГц */
#define BCM_LVL_NORMAL   1u              /* DDR 2092 МГц */
#define BCM_LVL_PERF     2u              /* DDR 2736 МГц (лише BcmPerfTop = 1) */
#define BCM_HW_NONE      0xFFFFFFFFu     /* нашого голосу ще не було */

/* ---- вікна ---- */
#define BCM_W_CMDDB      0u              /* 0x80860000 / 0x20000, лише читання */
#define BCM_W_RSC        1u              /* 0x18220000 (APPS RSC DRV2): читання ID/CFG/IRQ/TCS0..8, запис -- лише TCS1 + IRQ_CLEAR b1 */
#define BCM_W_N          2u
#define BCM_CMDDB_PHYS   0x80860000u
#define BCM_CMDDB_BYTES  0x20000u
#define BCM_RSC_PHYS     0x18220000u
#define BCM_RSC_RD_BYTES 0x3000u         /* dry: TCS0..8 (0xD00 + 9 * 0x2A0 = 0x2680) */
#define BCM_RSC_WR_BYTES 0x2000u         /* live: IRQ + TCS1 (0xFA0..0x123F) */

#define BCM_R_ID         0x000u
#define BCM_R_CFG        0x00Cu
#define BCM_TCS_BASE     0xD00u
#define BCM_TCS_STRIDE   0x2A0u
#define BCM_TCS_ID       1u              /* ЄДИНИЙ TCS, у який модуль пише */
#define BCM_TCS_RDMAX    9u              /* читаємо TCS0..8 (DT: 2+3+3+1) */
#define BCM_NCPT_RDMAX   16u
#define BCM_R_IRQ_EN     (BCM_TCS_BASE + 0x00u)
#define BCM_R_IRQ_ST     (BCM_TCS_BASE + 0x04u)
#define BCM_R_IRQ_CLR    (BCM_TCS_BASE + 0x08u)
#define BCM_IRQ_BIT      (1u << BCM_TCS_ID)
#define BCM_TR(t, r)     (BCM_TCS_BASE + (t) * BCM_TCS_STRIDE + (r))
#define BCM_T_WAITC      0x10u
#define BCM_T_CTRL       0x14u
#define BCM_T_STATUS     0x18u
#define BCM_T_CMDEN      0x1Cu
#define BCM_C_MSGID(j)   (0x30u + 0x14u * (j))
#define BCM_C_ADDR(j)    (0x34u + 0x14u * (j))
#define BCM_C_DATA(j)    (0x38u + 0x14u * (j))
#define BCM_C_CMDST(j)   (0x3Cu + 0x14u * (j))
#define BCM_T1           BCM_TR(BCM_TCS_ID, 0u)       /* 0xFA0 */
#define BCM_CMD_MAX      4u              /* команд у транзакції (BCM_N) */
#define BCM_MSGID        (8u | (1u << 16))            /* LEN 8 | WRITE */
#define BCM_MSGID_RESP   (1u << 8)                    /* RESP_REQ -- на commit-команді (Linux: wait = commit для AMC) */
#define BCM_CTRL_EN      (1u << 16)
#define BCM_CTRL_TRIG    (1u << 24)
#define BCM_CMDST_COMPL  (1u << 16)
#define BCM_RB_TRIES     50u
#define BCM_RB_US        20u
#define BCM_POLL_US      20u
#define BCM_POLL_N       250u            /* 250 x 20 мкс = 5 мс стеля очікування (дизайн R6 казав 1 мс -- NOTES §10.33.4) */
#define BCM_SLV_BCM      5u

#define BCM_ACC_RD       1u
#define BCM_ACC_WR       2u

/* ---- помилки (засувки) ---- */
#define BCM_E_WL         1u    /* доступ поза білим списком */
#define BCM_E_IO         2u    /* Rd/Wr відмовив (немає відображення / виняток) */
#define BCM_E_DB         3u    /* cmd-db: немає імені / aux / слейв / unit 0 / width 0 / однакові адреси */
#define BCM_E_RSC        4u    /* DRV_ID major != 2, TCS < 2, команд < 4 */
#define BCM_E_TBUSY      5u    /* TCS1 не idle до запису */
#define BCM_E_RB         6u    /* зворотне читання не збіглось (до тригера) */
#define BCM_E_TMO        7u    /* немає завершення після тригера: TCS1 більше не чіпаємо */
#define BCM_E_LVL        8u    /* рівень поза таблицею / план не готовий */
#define BCM_E_RBK        9u    /* відкат не вдався */

#define BCM_DB_IRQ       1u
#define BCM_DB_COMPL     2u

typedef struct BCM_IO {
    void *Ctx;
    int  (*Rd)(void *Ctx, unsigned int Win, unsigned int Off, unsigned int *Val);
    int  (*Wr)(void *Ctx, unsigned int Win, unsigned int Off, unsigned int Val);   /* NULL => запису немає */
    void (*Wait)(void *Ctx, unsigned int Us);
} BCM_IO;

#define BCM_PLAN_N       32u

/* REG_BINARY Bcm_St (dry і live). Лише unsigned int: розкладка однакова на хості й ARM64. */
typedef struct BCM_P {
    unsigned int Live, DbRc, DbOk, RscOk;
    unsigned int Addr[BCM_N], Unit[BCM_N], Width[BCM_N], Vcd[BCM_N], AuxLen[BCM_N];
    unsigned int RscId, RscCfg, NTcs, Ncpt;
    unsigned int T1Pre[6];               /* TCS1 до будь-якого запису: STATUS, CTRL, CMDEN, WAITC, IRQ_EN, IRQ_ST (DRV) */
    unsigned int T1Cmd[BCM_CMD_MAX][4];  /* TCS1 команди 0..3: MSGID, ADDR, DATA, CMD_STATUS (лише читання) */
    unsigned int CurAt[BCM_N];           /* «поточні голоси»: де в TCS0..8 знайдено ADDR цього BCM ((tcs << 8) | cmd), 0xFFFFFFFF -- ні */
    unsigned int CurData[BCM_N], CurHits[BCM_N];
    unsigned int TcsSt[BCM_TCS_RDMAX][3];/* STATUS, CTRL, CMDEN кожного TCS (лише читання) */
    unsigned int Order[BCM_N];           /* порядок надсилання (VCD за зростанням, далі індекс) */
    unsigned int Commit[BCM_N];          /* 1 -- остання команда свого VCD (за Order) */
    unsigned int X[BCM_LVL_N][BCM_N], Y[BCM_LVL_N][BCM_N], Word[BCM_LVL_N][BCM_N];
    unsigned int PlanOk;
    unsigned int Hw;                     /* рівень, який стоїть у залізі (BCM_HW_NONE -- нашого ще не було) */
    unsigned int Lkg[BCM_N], LkgKnown;   /* останні УСПІШНІ слова кожного BCM (відкат); до першого -- floor */
    unsigned int TxN, TxFail, RbkN, RbkFail, ApplyN;
    unsigned int ErrAll, ErrT, ErrAt, ErrVal;
    unsigned int NRd, NWr, TPolls, TDoneBy, TIrq, TCmdSt, TSt;
    unsigned int PlanN;
    unsigned int Plan[BCM_PLAN_N][2];    /* dry: (Win << 28 | Off), Val */
} BCM_P;

typedef struct BCM_ST {
    BCM_IO Io;
    BCM_P  P;
} BCM_ST;

/* ---- вимикач і сповіщення ядра (поза драйвером -- лише через ці функції) ---- */
typedef struct BCM_GLB {
    volatile int On;                     /* 1 лише при BcmMode 1/2; 0 => жоден рядок модуля не виконується */
    volatile int Sys;                    /* 0x27 без 0x28: TCS не чіпаємо */
    volatile int Epoch;                  /* 0x18 low-power epoch (екран вимкнено): ціль -- floor */
    volatile int SysN, EpochN;
} BCM_GLB;

static int BcmModeOn(unsigned int Raw) { return Raw == 1u || Raw == 2u; }

static void BcmGlbSys(BCM_GLB *g, unsigned int Enter)
{
    if (!g->On) return;
    BCM_XCHG(&g->Sys, Enter ? 1 : 0);
    BCM_XCHG(&g->SysN, g->SysN + 1);
}

static void BcmGlbEpoch(BCM_GLB *g, unsigned int On)
{
    if (!g->On) return;
    BCM_XCHG(&g->Epoch, On ? 1 : 0);
    BCM_XCHG(&g->EpochN, g->EpochN + 1);
}

/* ---- рівні (kBps, як Linux OPP; plans/ddr-bcm-design-20261215.md §1) ---- */
static const unsigned int gBcmIb[BCM_LVL_N] = { 4068000u, 8368000u, 10944000u };
static const unsigned int gBcmAb[BCM_LVL_N] = { 2400000u, 2400000u, 4236888u };
static const unsigned int gBcmBw[BCM_N]   = { 32u, 16u, 4u, 4u };      /* buswidth вузла */
static const unsigned int gBcmCh[BCM_N]   = { 2u, 4u, 4u, 4u };        /* channels */
static const unsigned int gBcmKeep[BCM_N] = { 0u, 1u, 1u, 0u };        /* keepalive */
static const unsigned int gBcmMask[BCM_N] = { 0u, 0u, 0u, 0x8u };      /* enable_mask (ACV) */
static const char gBcmName[BCM_N][4] = { "SH4", "SH0", "MC0", "ACV" };

/* ---------------- білий список ---------------- */
static int BcmWlOk(unsigned int Win, unsigned int Off, unsigned int Acc, unsigned int Val)
{
    unsigned int t, r, j;

    if ((Off & 3u) != 0) return 0;
    if (Win == BCM_W_CMDDB) return Acc == BCM_ACC_RD && Off < BCM_CMDDB_BYTES;
    if (Win != BCM_W_RSC) return 0;
    if (Acc == BCM_ACC_RD) {
        if (Off == BCM_R_ID || Off == BCM_R_CFG || Off == BCM_R_IRQ_EN || Off == BCM_R_IRQ_ST) return 1;
        if (Off < BCM_TCS_BASE) return 0;
        t = (Off - BCM_TCS_BASE) / BCM_TCS_STRIDE;
        r = (Off - BCM_TCS_BASE) % BCM_TCS_STRIDE;
        if (t >= BCM_TCS_RDMAX) return 0;
        if (r == BCM_T_WAITC || r == BCM_T_CTRL || r == BCM_T_STATUS || r == BCM_T_CMDEN) return 1;
        if (r < BCM_C_MSGID(0) || r >= BCM_C_MSGID(BCM_NCPT_RDMAX)) return 0;
        return 1;                                             /* MSGID/ADDR/DATA/CMD_STATUS команд 0..15 */
    }
    if (Acc != BCM_ACC_WR) return 0;
    if (Off == BCM_R_IRQ_CLR) return Val == BCM_IRQ_BIT;      /* лише біт TCS1 */
    if (Off == BCM_T1 + BCM_T_CTRL || Off == BCM_T1 + BCM_T_CMDEN) return 1;
    for (j = 0; j < BCM_CMD_MAX; j++) {
        if (Off == BCM_T1 + BCM_C_MSGID(j) || Off == BCM_T1 + BCM_C_ADDR(j) || Off == BCM_T1 + BCM_C_DATA(j)) return 1;
    }
    return 0;
}

/* ---------------- доступ ---------------- */
static void BcmErr(BCM_ST *s, unsigned int *Latch, unsigned int Code, unsigned int Win, unsigned int Off)
{
    if (*Latch == 0) *Latch = Code;
    if (s->P.ErrAt == 0) s->P.ErrAt = (Code << 24) | (Win << 20) | (Off & 0xFFFFFu);
}

static void BcmInit(BCM_ST *s, const BCM_IO *Io, unsigned int Live)
{
    unsigned char *z = (unsigned char *)s;
    unsigned int i;
    for (i = 0; i < sizeof(*s); i++) z[i] = 0;
    if (Io != 0) s->Io = *Io;
    s->P.Live = (Live != 0) ? 1u : 0u;
    s->P.Hw = BCM_HW_NONE;
    for (i = 0; i < BCM_N; i++) s->P.CurAt[i] = 0xFFFFFFFFu;
}

static int BcmRd(BCM_ST *s, unsigned int Win, unsigned int Off, unsigned int *Val)
{
    *Val = 0;
    if (s->P.ErrAll != 0) return 0;
    if (!BcmWlOk(Win, Off, BCM_ACC_RD, 0)) {
        BcmErr(s, &s->P.ErrAll, BCM_E_WL, Win, Off);
        return 0;
    }
    if (s->Io.Rd == 0 || !s->Io.Rd(s->Io.Ctx, Win, Off, Val)) {
        *Val = 0;
        BcmErr(s, &s->P.ErrAll, BCM_E_IO, Win, Off);
        return 0;
    }
    s->P.NRd++;
    return 1;
}

static int BcmWr(BCM_ST *s, unsigned int Win, unsigned int Off, unsigned int Val)
{
    if (s->P.ErrAll != 0) return 0;
    if (!BcmWlOk(Win, Off, BCM_ACC_WR, Val)) {
        BcmErr(s, &s->P.ErrAll, BCM_E_WL, Win, Off);
        return 0;
    }
    if (s->P.Live == 0) {                                     /* dry: лише план */
        if (s->P.PlanN < BCM_PLAN_N) {
            s->P.Plan[s->P.PlanN][0] = (Win << 28) | Off;
            s->P.Plan[s->P.PlanN][1] = Val;
        }
        s->P.PlanN++;
        return 1;
    }
    if (s->Io.Wr == 0 || !s->Io.Wr(s->Io.Ctx, Win, Off, Val)) {
        BcmErr(s, &s->P.ErrAll, BCM_E_IO, Win, Off);
        return 0;
    }
    s->P.NWr++;
    return 1;
}

static int BcmWrV(BCM_ST *s, unsigned int Off, unsigned int Val)
{
    unsigned int r = 0, i;
    if (!BcmWr(s, BCM_W_RSC, Off, Val)) return 0;
    if (s->P.Live == 0) return 1;
    for (i = 0; i < BCM_RB_TRIES; i++) {
        if (!BcmRd(s, BCM_W_RSC, Off, &r)) return 0;
        if (r == Val) return 1;
        if (i + 1u < BCM_RB_TRIES && s->Io.Wait != 0) s->Io.Wait(s->Io.Ctx, BCM_RB_US);
    }
    BcmErr(s, &s->P.ErrT, BCM_E_RB, BCM_W_RSC, Off);
    s->P.ErrVal = r;
    return 0;
}

static int BcmDbRd(void *Ctx, unsigned int Off, unsigned int *Dst, unsigned int Words)
{
    BCM_ST *s = (BCM_ST *)Ctx;
    unsigned int i;
    for (i = 0; i < Words; i++) if (!BcmRd(s, BCM_W_CMDDB, Off + 4u * i, &Dst[i])) return 0;
    return 1;
}

/* ---------------- cmd-db: адреси й aux (unit, width, vcd) ---------------- */
/* Hdr -- 36 слів, Rec -- RPDB_REC_MAX записів (тимчасові, викликача). 1 => усі 4 придатні (fail-closed). */
static int BcmDbScan(BCM_ST *s, unsigned int *Hdr, RPDB_REC *Rec)
{
    RPDB_WANT w[BCM_N];
    RPDB_STAT st;
    unsigned int i, j, ok = 1;

    for (i = 0; i < BCM_N; i++) {
        for (j = 0; j < 8u; j++) w[i].Id[j] = (unsigned char)((j < 3u) ? gBcmName[i][j] : 0);
    }
    s->P.DbOk = 0;
    s->P.DbRc = RpDbScan(BcmDbRd, s, BCM_CMDDB_BYTES, Hdr, Rec, w, BCM_N, &st);
    for (i = 0; i < BCM_N; i++) {
        const unsigned char *a = w[i].Aux;
        s->P.Addr[i] = w[i].Addr;
        s->P.AuxLen[i] = w[i].AuxLen;
        s->P.Unit[i] = (unsigned int)a[0] | ((unsigned int)a[1] << 8) | ((unsigned int)a[2] << 16) | ((unsigned int)a[3] << 24);
        s->P.Width[i] = (unsigned int)a[4] | ((unsigned int)a[5] << 8);
        s->P.Vcd[i] = a[6];
        if (s->P.DbRc != RPDB_OK || !w[i].Usable || w[i].AuxLen < 8u || s->P.Unit[i] == 0 || s->P.Width[i] == 0 ||
            ((w[i].Addr >> 16) & 0xFu) != BCM_SLV_BCM) ok = 0;
        for (j = 0; j < i; j++) if (s->P.Addr[j] == s->P.Addr[i]) ok = 0;
    }
    if (!ok) BcmErr(s, &s->P.ErrT, BCM_E_DB, BCM_W_CMDDB, 0);
    s->P.DbOk = ok;
    return (int)ok;
}

/* ---------------- RSC: розкладка v2.x, DRV2, TCS >= 2, команд >= 4 ---------------- */
static int BcmRscCheck(BCM_ST *s)
{
    unsigned int id, cfg;
    s->P.RscOk = 0;
    if (!BcmRd(s, BCM_W_RSC, BCM_R_ID, &id) || !BcmRd(s, BCM_W_RSC, BCM_R_CFG, &cfg)) return 0;
    s->P.RscId = id;
    s->P.RscCfg = cfg;
    s->P.NTcs = (cfg >> (6u * 2u)) & 0x3Fu;
    s->P.Ncpt = (cfg >> 27) & 0x1Fu;
    if (((id >> 16) & 0xFFu) != 2u || s->P.NTcs < 2u || s->P.Ncpt < BCM_CMD_MAX) {
        BcmErr(s, &s->P.ErrT, BCM_E_RSC, BCM_W_RSC, BCM_R_ID);
        s->P.ErrVal = id;
        return 0;
    }
    s->P.RscOk = 1;
    return 1;
}

/* Лише читання: стан TCS1 і пошук адрес наших BCM у TCS0..min(NTcs,9)-1 («поточні голоси» -- що лишилось у командах). */
static int BcmReadState(BCM_ST *s)
{
    unsigned int t, j, k, a, d, nt, nc;

    if (s->P.RscOk == 0) return 0;
    if (!BcmRd(s, BCM_W_RSC, BCM_T1 + BCM_T_STATUS, &s->P.T1Pre[0]) || !BcmRd(s, BCM_W_RSC, BCM_T1 + BCM_T_CTRL, &s->P.T1Pre[1]) ||
        !BcmRd(s, BCM_W_RSC, BCM_T1 + BCM_T_CMDEN, &s->P.T1Pre[2]) || !BcmRd(s, BCM_W_RSC, BCM_T1 + BCM_T_WAITC, &s->P.T1Pre[3]) ||
        !BcmRd(s, BCM_W_RSC, BCM_R_IRQ_EN, &s->P.T1Pre[4]) || !BcmRd(s, BCM_W_RSC, BCM_R_IRQ_ST, &s->P.T1Pre[5])) return 0;
    for (j = 0; j < BCM_CMD_MAX; j++) {
        if (!BcmRd(s, BCM_W_RSC, BCM_T1 + BCM_C_MSGID(j), &s->P.T1Cmd[j][0]) ||
            !BcmRd(s, BCM_W_RSC, BCM_T1 + BCM_C_ADDR(j), &s->P.T1Cmd[j][1]) ||
            !BcmRd(s, BCM_W_RSC, BCM_T1 + BCM_C_DATA(j), &s->P.T1Cmd[j][2]) ||
            !BcmRd(s, BCM_W_RSC, BCM_T1 + BCM_C_CMDST(j), &s->P.T1Cmd[j][3])) return 0;
    }
    nt = (s->P.NTcs < BCM_TCS_RDMAX) ? s->P.NTcs : BCM_TCS_RDMAX;
    nc = (s->P.Ncpt < BCM_NCPT_RDMAX) ? s->P.Ncpt : BCM_NCPT_RDMAX;
    for (t = 0; t < nt; t++) {
        if (!BcmRd(s, BCM_W_RSC, BCM_TR(t, BCM_T_STATUS), &s->P.TcsSt[t][0]) ||
            !BcmRd(s, BCM_W_RSC, BCM_TR(t, BCM_T_CTRL), &s->P.TcsSt[t][1]) ||
            !BcmRd(s, BCM_W_RSC, BCM_TR(t, BCM_T_CMDEN), &s->P.TcsSt[t][2])) return 0;
        for (j = 0; j < nc; j++) {
            if (!BcmRd(s, BCM_W_RSC, BCM_TR(t, BCM_C_ADDR(j)), &a)) return 0;
            for (k = 0; k < BCM_N; k++) {
                if (a == 0 || a != s->P.Addr[k]) continue;
                if (!BcmRd(s, BCM_W_RSC, BCM_TR(t, BCM_C_DATA(j)), &d)) return 0;
                s->P.CurHits[k]++;
                if (s->P.CurAt[k] == 0xFFFFFFFFu) {          /* перший збіг (TCS0/1 ACTIVE ідуть першими) */
                    s->P.CurAt[k] = (t << 8) | j;
                    s->P.CurData[k] = d;
                }
            }
        }
    }
    return 1;
}

/* ---------------- формула (bcm-voter.c) ---------------- */
static unsigned long long BcmDiv(unsigned long long Num, unsigned long long Base)
{
    if (Base == 0) return 0;
    if (Num != 0 && Num < Base) return 1;
    return Num / Base;
}

/* x/y одного BCM з одним вузлом шляху (ab/ib у kBps). Без обрізання до 0x3FFF (робить BcmWord). */
static void BcmVote(unsigned int Bcm, unsigned int Ab, unsigned int Ib, unsigned int Unit, unsigned int Width,
                    unsigned long long *X, unsigned long long *Y)
{
    unsigned long long avg, peak;

    if (gBcmMask[Bcm] != 0) {                                 /* bcm_aggregate_mask: one-hot */
        *X = 0;
        *Y = (Ab != 0 || Ib != 0) ? gBcmMask[Bcm] : 0;
        if (gBcmKeep[Bcm] != 0) *X = *Y = gBcmMask[Bcm];
        return;
    }
    avg = BcmDiv((unsigned long long)Ab * Width, (unsigned long long)gBcmBw[Bcm] * gBcmCh[Bcm]);
    peak = BcmDiv((unsigned long long)Ib * Width, gBcmBw[Bcm]);
    *X = BcmDiv(avg * 1000ull, Unit);
    *Y = BcmDiv(peak * 1000ull, Unit);
    if (gBcmKeep[Bcm] != 0 && *X == 0 && *Y == 0) *X = *Y = 1;
}

static unsigned int BcmWord(unsigned int Commit, unsigned long long X, unsigned long long Y)
{
    unsigned int valid = (X != 0 || Y != 0) ? 1u : 0u;
    if (X > 0x3FFFull) X = 0x3FFFull;
    if (Y > 0x3FFFull) Y = 0x3FFFull;
    return ((Commit & 1u) << 30) | (valid << 29) | (((unsigned int)X & 0x3FFFu) << 14) | ((unsigned int)Y & 0x3FFFu);
}

/* Порядок за VCD, слова всіх рівнів, Lkg = floor. Потрібен DbOk. */
static int BcmPlan(BCM_ST *s)
{
    unsigned int i, j, k, t, l;
    unsigned long long x, y;

    s->P.PlanOk = 0;
    if (s->P.DbOk == 0) return 0;
    for (i = 0; i < BCM_N; i++) s->P.Order[i] = i;
    for (i = 1; i < BCM_N; i++) {                             /* вставками: стабільно за (Vcd, індекс) */
        t = s->P.Order[i];
        for (j = i; j > 0 && s->P.Vcd[s->P.Order[j - 1u]] > s->P.Vcd[t]; j--) s->P.Order[j] = s->P.Order[j - 1u];
        s->P.Order[j] = t;
    }
    for (i = 0; i < BCM_N; i++) {
        k = s->P.Order[i];
        s->P.Commit[k] = (i + 1u == BCM_N || s->P.Vcd[s->P.Order[i + 1u]] != s->P.Vcd[k]) ? 1u : 0u;
    }
    for (l = 0; l < BCM_LVL_N; l++) {
        for (k = 0; k < BCM_N; k++) {
            BcmVote(k, gBcmAb[l], gBcmIb[l], s->P.Unit[k], s->P.Width[k], &x, &y);
            s->P.X[l][k] = (x > 0xFFFFFFFFull) ? 0xFFFFFFFFu : (unsigned int)x;
            s->P.Y[l][k] = (y > 0xFFFFFFFFull) ? 0xFFFFFFFFu : (unsigned int)y;
            s->P.Word[l][k] = BcmWord(s->P.Commit[k], x, y);
        }
    }
    for (k = 0; k < BCM_N; k++) s->P.Lkg[k] = s->P.Word[BCM_LVL_FLOOR][k];
    s->P.LkgKnown = 0;
    s->P.PlanOk = 1;
    return 1;
}

/* ---------------- TCS1: одна транзакція = одна група VCD ---------------- */
/* Прибрати TCS1 після помилки ДО тригера (без зворотного читання: другої помилки не робимо засувкою тут). */
static void BcmTcsClean(BCM_ST *s)
{
    (void)BcmWr(s, BCM_W_RSC, BCM_T1 + BCM_T_CTRL, 0u);
    (void)BcmWr(s, BCM_W_RSC, BCM_T1 + BCM_T_CMDEN, 0u);
}

#define BCM_TX_OK        0
#define BCM_TX_NOWR      1     /* нічого не записано (зайнятий / засувка до початку) */
#define BCM_TX_ABORT     2     /* щось записано, тригера не було, TCS1 прибрано */
#define BCM_TX_DEAD      3     /* тригер був і немає завершення, або IO: TCS1 більше не чіпаємо */

/* Idx[0..N-1] -- індекси BCM, Data[] -- слова (commit уже в слові). */
static int BcmTx(BCM_ST *s, const unsigned int *Idx, const unsigned int *Data, unsigned int N)
{
    unsigned int v[6], j, irq = 0, cs = 0, st = 0, stale = 0, done = 0, en = 0, ok;

    if (s->P.ErrAll != 0 || s->P.RscOk == 0 || s->P.PlanOk == 0 || N == 0 || N > BCM_CMD_MAX) return BCM_TX_NOWR;
    if (!BcmRd(s, BCM_W_RSC, BCM_T1 + BCM_T_STATUS, &v[0]) || !BcmRd(s, BCM_W_RSC, BCM_T1 + BCM_T_CTRL, &v[1]) ||
        !BcmRd(s, BCM_W_RSC, BCM_T1 + BCM_T_CMDEN, &v[2]) || !BcmRd(s, BCM_W_RSC, BCM_R_IRQ_ST, &v[3]) ||
        !BcmRd(s, BCM_W_RSC, BCM_T1 + BCM_C_CMDST(N - 1u), &v[4])) return BCM_TX_DEAD;
    if ((v[0] & 1u) == 0 || v[1] != 0 || v[2] != 0 || (v[3] & BCM_IRQ_BIT) != 0) {
        BcmErr(s, &s->P.ErrT, BCM_E_TBUSY, BCM_W_RSC, BCM_T1 + BCM_T_STATUS);
        s->P.ErrVal = v[0];
        return BCM_TX_NOWR;
    }
    stale = ((v[4] & BCM_CMDST_COMPL) != 0) ? 1u : 0u;
    s->P.TxN++;
    for (j = 0; j < N; j++) {
        unsigned int k = Idx[j];
        unsigned int last = (j + 1u == N) ? 1u : 0u;
        if (k >= BCM_N || ((Data[j] >> 30) & 1u) != last) {   /* commit -- рівно на останній команді групи */
            BcmErr(s, &s->P.ErrT, BCM_E_LVL, BCM_W_RSC, BCM_T1 + BCM_C_DATA(j));
            if (j != 0) BcmTcsClean(s);
            return (j == 0) ? BCM_TX_NOWR : BCM_TX_ABORT;
        }
        if (!BcmWrV(s, BCM_T1 + BCM_C_MSGID(j), BCM_MSGID | (last ? BCM_MSGID_RESP : 0u)) ||
            !BcmWrV(s, BCM_T1 + BCM_C_ADDR(j), s->P.Addr[k]) || !BcmWrV(s, BCM_T1 + BCM_C_DATA(j), Data[j])) {
            if (s->P.ErrAll != 0) return BCM_TX_DEAD;
            BcmTcsClean(s);
            return (s->P.ErrAll != 0) ? BCM_TX_DEAD : BCM_TX_ABORT;
        }
        en |= 1u << j;
    }
    if (!BcmWrV(s, BCM_T1 + BCM_T_CMDEN, en) || !BcmWrV(s, BCM_T1 + BCM_T_CTRL, 0u) || !BcmWrV(s, BCM_T1 + BCM_T_CTRL, BCM_CTRL_EN)) {
        if (s->P.ErrAll != 0) return BCM_TX_DEAD;
        BcmTcsClean(s);
        return (s->P.ErrAll != 0) ? BCM_TX_DEAD : BCM_TX_ABORT;
    }
    if (!BcmWr(s, BCM_W_RSC, BCM_T1 + BCM_T_CTRL, BCM_CTRL_EN | BCM_CTRL_TRIG)) return BCM_TX_DEAD;
    if (s->P.Live != 0) {
        for (s->P.TPolls = 0; s->P.TPolls < BCM_POLL_N; s->P.TPolls++) {
            if (s->Io.Wait != 0) s->Io.Wait(s->Io.Ctx, BCM_POLL_US);
            if (!BcmRd(s, BCM_W_RSC, BCM_R_IRQ_ST, &irq) || !BcmRd(s, BCM_W_RSC, BCM_T1 + BCM_C_CMDST(N - 1u), &cs) ||
                !BcmRd(s, BCM_W_RSC, BCM_T1 + BCM_T_STATUS, &st)) return BCM_TX_DEAD;
            if ((irq & BCM_IRQ_BIT) != 0) { done = BCM_DB_IRQ; break; }
            if (stale == 0 && (cs & BCM_CMDST_COMPL) != 0 && (st & 1u) != 0) { done = BCM_DB_COMPL; break; }
        }
        s->P.TIrq = irq;
        s->P.TCmdSt = cs;
        s->P.TSt = st;
        s->P.TDoneBy = done;
        if (done == 0) {                                      /* TCS1 не чіпаємо: команда може ще виконуватись */
            BcmErr(s, &s->P.ErrT, BCM_E_TMO, BCM_W_RSC, BCM_T1 + BCM_C_CMDST(N - 1u));
            s->P.ErrVal = cs;
            return BCM_TX_DEAD;
        }
    }
    /* як tcs_tx_done: зняти тригер і режим, CMD_ENABLE = 0, IRQ_CLEAR біт TCS1 лише якщо стоїть */
    ok = BcmWrV(s, BCM_T1 + BCM_T_CTRL, BCM_CTRL_EN) && BcmWrV(s, BCM_T1 + BCM_T_CTRL, 0u) && BcmWrV(s, BCM_T1 + BCM_T_CMDEN, 0u);
    if (!ok) return BCM_TX_DEAD;
    if (s->P.Live != 0) {
        if (!BcmRd(s, BCM_W_RSC, BCM_R_IRQ_ST, &irq)) return BCM_TX_DEAD;
        if ((irq & BCM_IRQ_BIT) != 0 && !BcmWr(s, BCM_W_RSC, BCM_R_IRQ_CLR, BCM_IRQ_BIT)) return BCM_TX_DEAD;
    }
    return BCM_TX_OK;
}

/* Рівень Lvl: групи VCD по черзі. Помилка в групі g => відкат груп 0..g-1 до Lkg (якщо TCS1 живий), засувка ErrT.
 * 1 => усі групи прийняті. У dry (Live 0) -- лише план. */
static int BcmApply(BCM_ST *s, unsigned int Lvl)
{
    unsigned int idx[BCM_N] = { 0 }, dat[BCM_N] = { 0 }, gs[BCM_N] = { 0 }, gn[BCM_N] = { 0 }, ng = 0, i, g, n, k, r = BCM_TX_OK, done;

    if (s->P.ErrT != 0 || s->P.ErrAll != 0) return 0;
    if (s->P.PlanOk == 0 || Lvl >= BCM_LVL_N) {
        BcmErr(s, &s->P.ErrT, BCM_E_LVL, BCM_W_RSC, 0);
        return 0;
    }
    s->P.ApplyN++;
    for (i = 0; i < BCM_N; i++) {                             /* межі груп за Order/Commit */
        if (i == 0 || s->P.Commit[s->P.Order[i - 1u]] != 0) { gs[ng] = i; gn[ng] = 0; ng++; }
        gn[ng - 1u]++;
    }
    for (g = 0; g < ng; g++) {
        n = gn[g];
        for (i = 0; i < n; i++) {
            idx[i] = s->P.Order[gs[g] + i];
            dat[i] = s->P.Word[Lvl][idx[i]];
        }
        r = (unsigned int)BcmTx(s, idx, dat, n);
        if (r != BCM_TX_OK) break;
    }
    if (r == BCM_TX_OK) {
        if (s->P.Live != 0) {
            for (k = 0; k < BCM_N; k++) s->P.Lkg[k] = s->P.Word[Lvl][k];
            s->P.LkgKnown = 1;
            s->P.Hw = Lvl;
        }
        return 1;
    }
    s->P.TxFail++;
    if (s->P.ErrT == 0) BcmErr(s, &s->P.ErrT, BCM_E_LVL, BCM_W_RSC, 0);
    if (r == BCM_TX_DEAD || s->P.ErrAll != 0) return 0;      /* TCS1 недоступний: відкату немає */
    /* відкат: групи 0..g-1 уже прийняли нові слова => повернути Lkg (засувку ErrT тимчасово обходимо лише тут) */
    done = g;
    for (g = 0; g < done; g++) {
        unsigned int keep = s->P.ErrT, same = 1;
        n = gn[g];
        for (i = 0; i < n; i++) {
            idx[i] = s->P.Order[gs[g] + i];
            dat[i] = s->P.Lkg[idx[i]];
            if (dat[i] != s->P.Word[Lvl][idx[i]]) same = 0;
        }
        if (same) continue;
        s->P.ErrT = 0;
        s->P.RbkN++;
        r = (unsigned int)BcmTx(s, idx, dat, n);
        if (r != BCM_TX_OK) {
            s->P.RbkFail++;
            s->P.ErrT = keep;
            BcmErr(s, &s->P.ErrT, BCM_E_RBK, BCM_W_RSC, 0);
            return 0;
        }
        s->P.ErrT = keep;
    }
    return 0;
}

/* ---------------- тепловий кап (як TsCap, peptscap.h) ---------------- */
typedef struct BCM_CAP {
    int          T1, T2, Hyst;           /* °C*10 */
    unsigned int MinS, BadRun;
    unsigned int Lvl;                    /* 0 без капу, 1 (>= T1), 2 (>= T2) */
    unsigned int Fault, Good, Bad, Ticks, FaultN;
    int          Tlast;
} BCM_CAP;

static unsigned int BcmCfgOne(unsigned int Have, unsigned int V, unsigned int Lo, unsigned int Hi, unsigned int Def)
{
    return (Have != 0 && V >= Lo && V <= Hi) ? V : Def;
}

/* Межі як TsCap: T1/T2 600..900, T2 >= T1 + 2 °C, Hyst 20..150, MinS 5..300. Поза межами => типові 750/800/50/10. */
static void BcmCapInit(BCM_CAP *c, unsigned int HaveT1, unsigned int T1, unsigned int HaveT2, unsigned int T2,
                       unsigned int HaveHyst, unsigned int Hyst, unsigned int HaveMinS, unsigned int MinS)
{
    unsigned char *z = (unsigned char *)c;
    unsigned int i;
    for (i = 0; i < sizeof(*c); i++) z[i] = 0;
    c->T1 = (int)BcmCfgOne(HaveT1, T1, 600u, 900u, 750u);
    c->T2 = (int)BcmCfgOne(HaveT2, T2, 600u, 900u, 800u);
    if (c->T2 < c->T1 + 20) { c->T1 = 750; c->T2 = 800; }
    c->Hyst = (int)BcmCfgOne(HaveHyst, Hyst, 20u, 150u, 50u);
    c->MinS = BcmCfgOne(HaveMinS, MinS, 5u, 300u, 10u);
    c->BadRun = 2u;
    c->Tlast = -100000;
}

/* Раз на тік. Valid = 0 => поганий тік. Повертає СТЕЛЮ рівня BCM (BCM_LVL_*). */
static unsigned int BcmCapStep(BCM_CAP *c, unsigned int Valid, int T)
{
    unsigned int want;

    c->Ticks++;
    if (!Valid) {
        c->Good = 0;
        if (++c->Bad >= c->BadRun && c->Fault == 0) { c->Fault = 1; c->FaultN++; }
    } else {
        c->Bad = 0;
        c->Tlast = T;
        want = (T >= c->T2) ? 2u : (T >= c->T1) ? 1u : 0u;
        if (want > c->Lvl) c->Lvl = want;                     /* угору -- одразу (і у Fault) */
        if (c->Fault != 0) {
            if (++c->Good >= c->MinS) { c->Fault = 0; c->Lvl = 2u; c->Good = 0; }   /* вихід з Fault -- завжди на рівень 2 */
        } else if (want < c->Lvl && T <= ((c->Lvl == 2u) ? c->T2 : c->T1) - c->Hyst) {
            if (++c->Good >= c->MinS) { c->Lvl--; c->Good = 0; }       /* вниз -- по одному, після MinS поспіль */
        } else {
            c->Good = 0;
        }
    }
    if (c->Fault != 0 || c->Lvl >= 2u) return BCM_LVL_FLOOR;
    if (c->Lvl == 1u) return BCM_LVL_NORMAL;
    return BCM_LVL_PERF;
}

/* Бажаний рівень режиму 2: фіксований (0/1; 2 лише з PerfTop), екран вимкнено => floor, стеля капу. */
static unsigned int BcmTarget(unsigned int FixLvl, unsigned int PerfTop, unsigned int Epoch, unsigned int Ceil)
{
    unsigned int l = (FixLvl >= BCM_LVL_N) ? BCM_LVL_NORMAL : FixLvl;
    if (l == BCM_LVL_PERF && PerfTop != 1u) l = BCM_LVL_NORMAL;
    if (Epoch != 0) l = BCM_LVL_FLOOR;
    if (l > Ceil) l = Ceil;
    return l;
}

#endif /* PEPBCM_H */
