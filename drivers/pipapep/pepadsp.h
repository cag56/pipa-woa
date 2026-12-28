// SPDX-License-Identifier: MIT
/*
 * pepadsp.h -- 3.0.0.29 (logic as in .28): the pure logic of module 4 "ADSP rails" (AOP QMP load_state + RPMh votes LCX/LMX), without the WDK.
 * Included by pipapep_adsp.h (driver) and test/adspsim.c (host): the SAME code is tested.
 *
 * Written from scratch; only numbers were taken from other sources. Where every offset comes from (L = Linux from memory, no local copy of
 * drivers/soc/qcom; QP = QualcommPEP, MIT, branch sm8845; DT = sm8250.dtsi; [?] = not proven):
 *   addresses     apps_rsc drv-2 0x18220000, tcs-offset 0xd00, ACTIVE 2 => TCS0 = ACTIVE (DT :6163-6176); aoss_qmp 0x0c300000/0x400
 *                 (DT :5069-5076); ipcc 0x408000 (DT :961-963); cmd-db 0x80860000/0x20000 (DT :780-783).
 *   QMP descriptor 0x00 magic 'MAIL' / 0x04 version 1 / 0x0C..0x38, UP 0x0000FFFF, DOWN 0xFFFF0000, packet 64 B, time-out 1 s:
 *                 L qcom_aoss.c + QP SystemLibs/GLINK/src/qmp.c:4-21 (all offsets agree). Order of handshake and send: L + QP :84-175.
 *   the string    "{class: image, res: load_state, name: %s, val: %s}" -- drivers/remoteproc/qcom_q6v5.c:31-32.
 *   IPCC SEND_ID  base 0x00408000 + 0x0C = 0x0040800C, value (client << 16) | signal = (IPCC_CLIENT_AOP 0 << 16) |
 *                 IPCC_MPROC_SIGNAL_GLINK_QMP 0 = 0. Compared with Linux v6.12 on 5 Dec 2026:
 *                 drivers/mailbox/qcom-ipcc.c:17, :24-25, :66-70, :152-153; include/dt-bindings/mailbox/qcom-ipcc.h:10, :16;
 *                 sm8250.dtsi:961-963, :5066-5067; qmp_kick -- drivers/soc/qcom/qcom_aoss.c:97-101. Not proven is only that
 *                 the AOP of pipa really answers this doorbell (boot C will show it: MLINK_ACK within 1 s).
 *   RSC           tcs_base 0xD00, TCS step 0x2A0, IRQ_ENABLE/STATUS/CLEAR +0x00/+0x04/+0x08, bits AMC_EN b16 / TRIGGER b24,
 *                 MSGID = LEN 8 | RESP_REQ b8 | WRITE b16, CMD_STATUS ISSUED b8 / COMPL b16, STATUS idle b0, DRV_ID +0x000
 *                 (major 23:16), PRNT_CHLD_CONFIG +0x00C (TCS 6 bits per DRV, NCPT 31:27): L rpmh-rsc.c + QP RPMh/8845/inc/rpmh_tcs.h
 *                 :13-48 (they agree).
 *   layout v2.7   WAIT_FOR_CMPL +0x10, CONTROL +0x14, STATUS +0x18, CMD_ENABLE +0x1C, MSGID +0x30, ADDR +0x34, DATA +0x38,
 *                 CMD_STATUS +0x3C, command step 0x14: Linux v6.12 drivers/soc/qcom/rpmh-rsc.c:157-174
 *                 (rpmh_rsc_reg_offset_ver_2_7; all offsets and the steps 672 / 20 agree).
 *                 QP has ANOTHER layout (+0x20/+0x24/+0x28/+0x2C/+0x34/+0x38/+0x3C/+0x40, step 0x18) -- that is v3.0 (SM8550+),
 *                 which Linux picks by DRV_ID major = 3 (:1078). Hence PaRscCheck: major must be exactly 2, otherwise no votes.
 *   cmd-db / hlvl  rpmh_core.h (L cmd-db.c + QP CmdDb); aux = u16 vlvl, a vote = the INDEX of the row (L rpmhpd.c; QP ARC/src/rail.c:61-73
 *                 same limits: slave 3, even length, <= 16 levels); INT_MAX => the last index; zeros at the end are dropped.
 * End of a TCS0 transaction -- IRQ_STATUS b0 (this is what UEFI RpmhDxe churn_all polls); COMPL and STATUS b0 are secondary, for the log only.
 * Not proven at all [?]: whether CMD_STATUS is cleared by a new trigger (hence PA_T_STALE_US); whether WAIT_FOR_CMPL = 0 after UEFI;
 *   whether PA_T_TMO_MS is enough to raise a rail (Linux waits up to 10 s); whether IRQ_STATUS latches without IRQ_ENABLE.
 *
 * Forbidden addresses (never in the whitelist, a test checks it): 0x03DA0000, 0x03DA2000..0x03DA7FFF, 0x0B295500.
 * Rules: every access goes through PaRd/PaWr => PaWlOk; Live = 0 (dry) => PaWr writes nothing, plan only; an error => a latch until the
 * reboot (ErrAll -- everything, ErrQ -- QMP, ErrT -- TCS).
 * Drop and LoadState are TWO separate operations: Drop takes back only the votes LCX/LMX and NEVER sends load_state off.
 * Pin: pipadsp sets Pin BEFORE AUTH. While pinned there is no automatic release (D0Exit,
 * FailSafe, shutdown, AutoKill), no Drop(PREAUTH) and no load_state off. Only Drop(AUTHFAIL) removes the pin -- AUTH_DENIED, that is a code
 * from the explicit whitelist of TZ refusals (pipadsp keeps the list) -- or Drop(HANDOVER) (votes only; load_state on is held until
 * shutdown -- Hold, as in Linux: handover takes back only the proxy votes). Drop(TIMEOUT) and Drop(UNSURE) (EBUSY, INTERRUPTED > 2000,
 * WAITQ_SLEEP, SMC time-out, unknown code, unexpected pair x0/x1) release nothing and set Hold: after it AUTHFAIL is refused
 * too. So load_state off is possible only (a) before AUTH without a pin, (b) after Drop(AUTHFAIL).
 */
#pragma once
#include "rpmh_core.h"

/* ---- windows (all that the module may map) ---- */
#define PA_W_CMDDB       0u   /* 0x80860000 / 0x20000, read only */
#define PA_W_MSGRAM      1u   /* 0x0C300000 / 0x400: reads the descriptor and the mailbox; writes 4 state words and the mailbox */
#define PA_W_IPCC        2u   /* 0x0040800C / 4: ONLY a write of PA_IPCC_VAL = 0 (SEND_ID), no read */
#define PA_W_TCS         3u   /* 0x18220D00 / 0x40: TCS0 APPS DRV2, command 0 */
#define PA_W_RSC         4u   /* 0x18220000: only reads of DRV_ID (+0x00) and PRNT_CHLD_CONFIG (+0x0C) */
#define PA_W_N           5u

#define PA_CMDDB_PHYS    0x80860000u
#define PA_CMDDB_BYTES   0x20000u
#define PA_MSGRAM_PHYS   0x0C300000u
#define PA_MSGRAM_BYTES  0x400u
#define PA_IPCC_SEND     0x0040800Cu  /* ipcc 0x00408000 + IPCC_REG_SEND_ID 0x0C */
#define PA_IPCC_AOP      0u           /* IPCC_CLIENT_AOP: bits 31:16 of SEND_ID */
#define PA_IPCC_QMP      0u           /* IPCC_MPROC_SIGNAL_GLINK_QMP: bits 15:0 */
#define PA_IPCC_VAL      ((PA_IPCC_AOP << 16) | PA_IPCC_QMP)
#define PA_RSC_PHYS      0x18220000u
#define PA_TCS_PHYS      0x18220D00u
#define PA_TCS_BYTES     0x40u

/* TCS0 (offsets from PA_TCS_PHYS), layout v2.7 */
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
#define PA_T_TMO_MS      100u         /* upper limit of the wait for COMPL */
#define PA_T_POLL_US     200u
#define PA_T_STALE_US    5000u        /* COMPL was set before the trigger => wait this long before the first poll [?] */
#define PA_RB_TRIES      50u          /* read-back of a TCS register: Linux write_tcs_reg_sync polls, here up to 50 x 20 us */
#define PA_RB_US         20u
#define PA_R_ID          0x00u
#define PA_R_CFG         0x0Cu
#define PA_RSC_MAJOR     2u
#define PA_DRV_ID        2u

/* QMP (offsets from PA_MSGRAM_PHYS) */
#define PA_Q_MAGIC       0x4D41494Cu
#define PA_Q_UP          0x0000FFFFu
#define PA_Q_DOWN        0xFFFF0000u
#define PA_Q_MSG_LEN     64u
#define PA_Q_BOX         68u          /* length word + 64 B: nothing more of the mailbox is touched */
#define PA_Q_WORDS       15u          /* 0x00..0x38 */
#define PA_Q_TMO_MS      1000u
#define PA_Q_GAP_US      2000u        /* between two snapshots of the descriptor */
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
#define PA_QS_FREE       1u           /* 0x0C is any of 0/UP/DOWN, the others 0 or DOWN: full handshake */
#define PA_QS_UP         2u           /* all 8 words UP: only with AdspUpOk, no handshake */
#define PA_QS_PART       3u           /* UP somewhere besides 0x0C but not everywhere: refuse */
#define PA_QS_FOREIGN    4u           /* a word is not 0/UP/DOWN: refuse */
#define PA_QS_DESC       5u           /* magic / version / OFFSET / SIZE */
#define PA_QS_MOVING     6u           /* the snapshots differ */
#define PA_QS_BOXBUSY    7u           /* length in the mailbox != 0 */

#define PA_ACC_RD        1u
#define PA_ACC_WR        2u

#define PA_LVL_TOP       0xFFFFFFFFu  /* "like Linux INT_MAX" => the top index of the cmd-db table */
#define PA_LVL_MAXN      16u          /* RPMH_ARC_MAX_LEVELS; aux <= 32 bytes */
#define PA_SLV_ARC       3u
#define PA_HW_NONE       0xFFFFFFFEu  /* nothing written to the TCS yet */
#define PA_CL_N          2u           /* pepif clients: 0 ADSP, 1 SLPI (load_state in this build only for the ADSP) */
#define PA_CL_ADSP       0u
#define PA_RAIL_LCX      0u
#define PA_RAIL_LMX      1u

/* reasons of Drop (pepif v2) */
#define PA_DR_PREAUTH    1u   /* INIT or MEM_SETUP failed (AUTH was not called): votes; refused while pinned */
#define PA_DR_AUTHFAIL   2u   /* AUTH_DENIED (whitelist of codes): pin removed, votes; refused after Hold */
#define PA_DR_HANDOVER   3u   /* after HANDOVER: votes; load_state stays on until shutdown (Hold) */
#define PA_DR_TIMEOUT    4u   /* AUTH rc = 0, then a time-out / fatal: release NOTHING until shutdown (Hold) */
#define PA_DR_UNSURE     5u   /* result of AUTH unknown: as TIMEOUT */

/* results */
#define PA_R_OK          0u
#define PA_R_ARG         1u
#define PA_R_DB          2u   /* the rail is not in cmd-db / table unusable */
#define PA_R_FAIL        3u   /* hardware: see Err* */
#define PA_R_PIN         4u   /* forbidden by pin / Hold */
#define PA_R_KEPT        5u   /* TIMEOUT / UNSURE: nothing released (a success for the caller) */

/* errors (latches) */
#define PA_E_WL          1u   /* access outside the whitelist (a bug in the code): nothing was done */
#define PA_E_IO          2u   /* Rd/Wr refused: shutdown, SEH (translation faults only; SEH on ARM64 does not catch an SError / bus abort), not mapped */
#define PA_E_RB          3u   /* read-back differs */
#define PA_E_QSTATE      4u   /* channel not "free" / not "UP with permission" / descriptor changed */
#define PA_E_QTMO        5u   /* a handshake step (QStep) */
#define PA_E_QTMO_MSG    6u   /* AOP did not take the message in 1 s: length 0 once (like Linux qmp_send), no doorbell */
#define PA_E_QBUSY       7u   /* a foreign message is in the mailbox */
#define PA_E_TBUSY       8u   /* TCS0 not empty / not idle before the first write */
#define PA_E_TTMO        9u   /* no COMPL: the TCS is not touched */
#define PA_E_LVL         10u  /* index >= rows of the table (second barrier) */
#define PA_E_RSC         11u  /* DRV_ID major != 2 or the geometry */

#define PA_PLAN_N        64u

/* Diagnostics of boot C: ONLY register reads and the log; no new write. */
#define PA_RING_N        8u           /* ring of transactions: the last 8 (RingN -- how many there were) */
#define PA_RT_LCX        1u           /* kind of a ring record: vote LCX (TCS0) */
#define PA_RT_LMX        2u           /* vote LMX (TCS0) */
#define PA_RT_QON        3u           /* QMP load_state on */
#define PA_RT_QOFF       4u           /* QMP load_state off */
#define PA_DB_IRQ        1u           /* TDoneBy: finished by IRQ_STATUS b0 (the main sign) */
#define PA_DB_COMPL      2u           /* TDoneBy: spare sign COMPL=1 && STATUS idle && COMPL was 0 in TPre */
#define PA_DB_TMO        3u           /* TDoneBy: time-out 100 ms (0 -- not finished yet / no transaction) */
#define PA_LATE_N        3u           /* late reads after a COMPL time-out: +1 s, +10 s, +60 s */

typedef struct PA_IO {
    void *Ctx;
    int (*Rd)(void *Ctx, unsigned int Win, unsigned int Off, unsigned int *Val);   /* 0 => refusal */
    int (*Wr)(void *Ctx, unsigned int Win, unsigned int Off, unsigned int Val);
    void (*Wait)(void *Ctx, unsigned int Us);
    unsigned int (*NowMs)(void *Ctx);
} PA_IO;

typedef struct PA_PUB {                  /* only unsigned int: REG_BINARY Adsp_St / Adsp_Dry */
    unsigned int Live;                   /* 1 => PaWr really writes */
    unsigned int ErrAll, ErrQ, ErrT, ErrAt, ErrVal;      /* ErrAt = code << 24 | window << 20 | offset (the first error) */
    unsigned int NRd[PA_W_N], NWr[PA_W_N];
    unsigned int MbOff, MbSize, MbLen;
    unsigned int QState, QOpen, QStep, QMsgN, QLoad;     /* QOpen: 1 handshake was ours, 2 "UP" accepted; QLoad: 1 on, 2 off */
    unsigned int DescA[PA_Q_WORDS], DescB[PA_Q_WORDS];
    unsigned int RscId, RscCfg, RscOk;
    unsigned int TPre[6], TcsN, TPolls, TStaleN, TFirst; /* TPre: STATUS, CTRL, CMDEN, WAITC, IRQ_ST, CMDST before the write */
    unsigned int DbRc, RAddr[2], RCnt[2], RTop[2];
    unsigned int Lvl[PA_CL_N][2], Agg[2], Hw[2];         /* Lvl[client][rail] -- 4 words in a row: ADSP lcx, ADSP lmx, SLPI lcx, SLPI lmx
                                                          * (NOT "lcx: 2 words, lmx: 2 words"); Agg / Hw -- [lcx, lmx] */
    unsigned int Pin, Hold, KeepN, PinSkipN, DropN, VoteN;   /* Pin / Hold -- masks of clients */
    unsigned int PlanN;
    struct { unsigned int At, Val; } Plan[PA_PLAN_N];    /* At = window << 28 | offset */
    /* --- 3.0.0.28 diagnostics C: new fields ONLY at the end, offsets of the old ones did not change --- */
    unsigned int TIrqEn;                 /* DRV IRQ_ENABLE (read only) before the write, last transaction; in dry too */
    unsigned int TTmoSt, TTmoIrq, TTmoOp, TTmoMs; /* STATUS at the moment of the COMPL time-out (next to ErrVal = CMD_STATUS), kind of transaction PA_RT_*, NowMs */
    unsigned int QAckMs;                 /* ms from the doorbell to the QMP ack (length 0), last message; on a time-out => until the exit */
    unsigned int TLateOn, TLateN;        /* late reads: armed by a time-out / how many are done */
    unsigned int TLateMs[PA_LATE_N];     /* real ms after the time-out at the moment of the read */
    unsigned int TLate[PA_LATE_N][3];    /* STATUS, CMD_STATUS, IRQ_STATUS */
    unsigned int RingN;                  /* transactions in all; record i is in Ring[i % PA_RING_N] */
    struct { unsigned int Type, Ms, CmdSt, St, Res, Aux, IrqEn, Irq; } Ring[PA_RING_N];
                                         /* TCS: Irq = IRQ_STATUS (b0 TCS0 -- the MAIN sign of the end), CmdSt/St = last ones read (secondary), Aux = TPolls; QMP: CmdSt = St = 0, Aux = ack ms;
                                          * Res = 0 success, else the code of the latch (ErrT / ErrQ; 0x80 | ErrAll) */
    /* --- 3.0.0.28 change 2: also at the end --- */
    unsigned int TComplStale;            /* last transaction: CMD_STATUS COMPL != 0 in TPre => the spare sign COMPL is off, only IRQ is left */
    unsigned int TDoneBy;                /* last transaction: PA_DB_IRQ / PA_DB_COMPL / PA_DB_TMO (0 -- it did not get to the wait, or dry) */
    unsigned int RingBy[PA_RING_N];      /* TDoneBy of every Ring record (same index); QMP -- 0 */
    /* --- 3.0.0.29: also at the end (PA_PUB 1248 -> 1256 B) --- */
    unsigned int TPreAddr, TPreData;     /* dry only (Adsp_Dry): what was left in TCS0 cmd0 ADDR (+0x34) / DATA (+0x38) before our writes; ONLY reads.
                                          * Both are 0 in Adsp_St (the live instance) */
} PA_PUB;

typedef struct PA_ST { PA_PUB P; PA_IO Io; } PA_ST;

/* Whitelist: 1 => access allowed. Off -- offset in the window; MbOff/MbSize -- checked geometry of the mailbox (0 => none yet). */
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

/* Number of levels of the aux table (u16 LE) as in rpmhpd; 0 => unusable (odd/empty/>32 B/not rising/<2 levels). */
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

/* ---------------- access ---------------- */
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
    if (s->P.Live == 0) {                                    /* dry: plan only */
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

/* Write and read back (Tries > 1 -- with polling, for the TCS). No match => latch Latch and nothing more. */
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

/* RPDB_RD for RpDbScan: every word of cmd-db goes through the whitelist too. */
static int PaDbRd(void *Ctx, unsigned int Off, unsigned int *Dst, unsigned int Words)
{
    PA_ST *s = (PA_ST *)Ctx;
    unsigned int i;
    for (i = 0; i < Words; i++) if (!PaRd(s, PA_W_CMDDB, Off + 4u * i, &Dst[i])) return 0;
    return 1;
}

/* ---------------- cmd-db: addresses and the top index of lcx.lvl / lmx.lvl ---------------- */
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

/* Hdr -- 36 words, Rec -- RPDB_REC_MAX records (temporary, of the caller). 1 => both rails usable. */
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
    if (s->P.RAddr[0] != 0 && s->P.RAddr[0] == s->P.RAddr[1]) {      /* two rails with one address -- not that table */
        s->P.RCnt[0] = s->P.RCnt[1] = 0;
        ok = 0;
    }
    return (int)ok;
}

/* ---------------- RSC: layout version ---------------- */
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

/* Two snapshots of the already checked geometry + the length in the mailbox => state (top to bottom). No hardware access. */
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

/* Reads only: snapshots, geometry, length in the mailbox, state. */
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

/* Descriptor and geometry are the same as at the probe (4 reads). */
static int PaQmpGeoSame(PA_ST *s)
{
    unsigned int m, v, z, o;
    if (!PaRd(s, PA_W_MSGRAM, 0u, &m) || !PaRd(s, PA_W_MSGRAM, 4u, &v) || !PaRd(s, PA_W_MSGRAM, PA_QD_MSIZE, &z) ||
        !PaRd(s, PA_W_MSGRAM, PA_QD_MOFF, &o)) return 0;
    return m == PA_Q_MAGIC && v == 1u && z == s->P.MbSize && o == s->P.MbOff && s->P.MbSize != 0;
}

/* "Free" => handshake (4 state writes, 3 doorbells); "all UP" => only with UpOk and without writes; other => refusal without writes. */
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
    /* only on a step time-out with an intact descriptor -- once CH=DOWN (if we wrote), LINK=DOWN, one doorbell */
    if (s->P.ErrAll == 0 && s->P.ErrQ == PA_E_QTMO && PaQmpGeoSame(s)) {
        if (ch != 0) (void)PaWr(s, PA_W_MSGRAM, PA_QD_MCH, PA_Q_DOWN);
        (void)PaWr(s, PA_W_MSGRAM, PA_QD_MLINK, PA_Q_DOWN);
        (void)PaKick(s);
    }
    return 0;
}

/* Log of transactions: a ring of fixed size, memory only. */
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

/* Result code for the ring: 0 success; ErrT / ErrQ -- their codes; ErrAll -- 0x80 | code. */
static unsigned int PaRes(const PA_ST *s, unsigned int Ok, const unsigned int *Latch)
{
    if (Ok != 0) return 0;
    if (*Latch != 0) return *Latch;
    return (s->P.ErrAll != 0) ? (0x80u | s->P.ErrAll) : 0xFFu;
}

/* Late reads after a COMPL time-out (ONLY reads of STATUS, CMD_STATUS, IRQ_STATUS; no writes, whatever ErrT/kill say).
 * Called by the tick of the driver. 1 => one read was done (one per call). The real time after the time-out is in TLateMs. */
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

/* Whether a late read is due (no hardware access; so that the tick does not take the lock for nothing). */
static unsigned int PaLateDue(const PA_ST *s)
{
    static const unsigned int due[PA_LATE_N] = { 1000u, 10000u, 60000u };
    if (s->P.TLateOn == 0 || s->P.TLateN >= PA_LATE_N || s->P.ErrAll != 0) return 0;
    return (s->Io.NowMs(s->Io.Ctx) - s->P.TTmoMs >= due[s->P.TLateN]) ? 1u : 0u;
}

/* 64 bytes padded with zeros: like snprintf in Linux qmp_send. */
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

/* Text, length 64, read-back of the length, doorbell, wait for length 0 (1 s). Time-out => latch and ONE write of length 0
 * (Linux v6.12 qcom_aoss.c:261-266: "Clear message from buffer", writel(0, qmp->msgram + qmp->offset)), so that the AOP does not carry out
 * the message later, when the module already counts it as failed; no doorbell, no read-back, no retry. */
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
    if (s->P.Live != 0) *Ack = s->P.QAckMs = s->Io.NowMs(s->Io.Ctx) - tk;   /* on a time-out too: how long we waited */
    if (!v) {
        if (s->P.ErrAll == 0 && s->P.ErrQ == PA_E_QTMO_MSG) (void)PaWr(s, PA_W_MSGRAM, off, 0u);   /* take the message back; no doorbell */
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

/* ---------------- TCS0: one command per transaction ---------------- */
/* X: [0] CMD_STATUS, [1] STATUS (last read), [2] TPolls, [3] IRQ_ENABLE, [4] transaction started (gate passed), [5] IRQ_STATUS, [6] TDoneBy. */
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
        !PaRd(s, PA_W_TCS, PA_T_IRQ_EN, &s->P.TIrqEn)) return 0;       /* IRQ_EN is only read; it is not part of the TBUSY test */
    X[0] = s->P.TPre[5];
    X[1] = s->P.TPre[0];
    X[3] = s->P.TIrqEn;
    X[5] = s->P.TPre[4];
    s->P.TComplStale = ((s->P.TPre[5] & PA_CMDST_COMPL) != 0) ? 1u : 0u;      /* COMPL was set before the trigger: the spare sign is off */
    if ((s->P.TPre[0] & 1u) == 0 || s->P.TPre[1] != 0 || s->P.TPre[2] != 0 || s->P.TPre[3] != 0 || (s->P.TPre[4] & 1u) != 0) {
        PaErr(s, L, PA_E_TBUSY, PA_W_TCS, PA_T_STATUS);
        return 0;
    }
    if (!PaWrV(s, L, PA_W_TCS, PA_T_MSGID, PA_MSGID_WR, PA_RB_TRIES) || !PaWrV(s, L, PA_W_TCS, PA_T_ADDR, Addr, PA_RB_TRIES) ||
        !PaWrV(s, L, PA_W_TCS, PA_T_DATA, Data, PA_RB_TRIES) || !PaWrV(s, L, PA_W_TCS, PA_T_CMDEN, 1u, PA_RB_TRIES) ||
        !PaWrV(s, L, PA_W_TCS, PA_T_CTRL, 0u, PA_RB_TRIES) || !PaWrV(s, L, PA_W_TCS, PA_T_CTRL, PA_CTRL_EN, PA_RB_TRIES)) return 0;
    if (!PaWr(s, PA_W_TCS, PA_T_CTRL, PA_CTRL_EN | PA_CTRL_TRIG)) return 0;
    if (s->P.Live != 0) {
        if ((s->P.TPre[5] & PA_CMDST_COMPL) != 0) {          /* an old COMPL cannot be told from a new one, give it time [?] */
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
            if ((irq & 1u) != 0) {                              /* the main sign -- IRQ_STATUS b0 (as UEFI RpmhDxe churn_all) */
                s->P.TDoneBy = X[6] = PA_DB_IRQ;
                break;
            }
            if (s->P.TComplStale == 0 && (v & PA_CMDST_COMPL) != 0 && (st & 1u) != 0) {   /* spare: COMPL (new, it was not in TPre) and STATUS idle */
                s->P.TDoneBy = X[6] = PA_DB_COMPL;
                break;
            }
            if (s->Io.NowMs(s->Io.Ctx) - t0 >= PA_T_TMO_MS) {   /* the TCS is not touched: the command may still be running */
                PaErr(s, L, PA_E_TTMO, PA_W_TCS, PA_T_CMDST);
                s->P.ErrVal = v;
                s->P.TTmoIrq = irq;
                s->P.TTmoSt = st;                               /* STATUS at the moment of the time-out -- apart from ErrVal = CMD_STATUS */
                s->P.TTmoOp = Type;
                s->P.TTmoMs = s->Io.NowMs(s->Io.Ctx);
                s->P.TDoneBy = X[6] = PA_DB_TMO;
                s->P.TLateOn = 1;                               /* late reads armed (reads only, from the tick) */
                return 0;
            }
            s->Io.Wait(s->Io.Ctx, PA_T_POLL_US);
        }
    }
    /* clean up as tcs_tx_done: drop the trigger, drop the mode, CMD_ENABLE = 0, IRQ_CLEAR only if the bit is set */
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

/* ---------------- votes ---------------- */
static void PaAgg(PA_ST *s)
{
    unsigned int r, c;
    for (r = 0; r < 2u; r++) {
        unsigned int m = 0;
        for (c = 0; c < PA_CL_N; c++) if (s->P.Lvl[c][r] > m) m = s->P.Lvl[c][r];
        s->P.Agg[r] = m;
    }
}

/* Writes the aggregate of a rail if it differs from what is in the TCS. The TCS gets the INDEX hlvl, never the vlvl. */
static int PaRailWrite(PA_ST *s, unsigned int r)
{
    if (s->P.Agg[r] == s->P.Hw[r]) return 1;
    if (s->P.Hw[r] == PA_HW_NONE && s->P.Agg[r] == 0) return 1;      /* there was no vote of ours: nothing to take back */
    if (s->P.RCnt[r] == 0 || s->P.Agg[r] >= s->P.RCnt[r]) {
        PaErr(s, &s->P.ErrT, PA_E_LVL, PA_W_TCS, PA_T_DATA);
        return 0;
    }
    if (!PaTcsSend(s, (r == 0) ? PA_RT_LCX : PA_RT_LMX, s->P.RAddr[r], s->P.Agg[r])) return 0;
    if (s->P.Live != 0) s->P.Hw[r] = s->P.Agg[r];
    return 1;
}

/* Lcx/Lmx: PA_LVL_TOP or an index < rows of the cmd-db table. Order as in Linux adsp_pds_enable: lcx, then lmx. */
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
        s->P.Lvl[Client][0] = old[0];                        /* the latch is already set: nothing more is written */
        s->P.Lvl[Client][1] = old[1];
        PaAgg(s);
        return PA_R_FAIL;
    }
    s->P.VoteN++;
    return PA_R_OK;
}

/* pipadsp calls this BEFORE AUTH_AND_RESET: from now on automatic release, Drop(PREAUTH) and load_state off are forbidden. No hardware access. */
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
    if (s->P.QLoad != 1u) return PA_R_OK;                    /* there was no "on" from us: nothing to take back */
    return PaQmpSend(s, 0u) ? PA_R_OK : PA_R_FAIL;
}

/* Only the votes LCX/LMX. load_state off is a separate operation PaLoad(.., 0): the caller sends it after Drop (order as in Linux on a
 * failed start: adsp_pds_disable, then qcom_q6v5_unprepare) and only after PREAUTH without a pin or AUTHFAIL. */
static unsigned int PaDrop(PA_ST *s, unsigned int Client, unsigned int Reason)
{
    unsigned int bit, r, ok = 1;

    if (Client >= PA_CL_N) return PA_R_ARG;
    bit = 1u << Client;
    switch (Reason) {
    case PA_DR_TIMEOUT:                                      /* AUTH was rc = 0 or unknown: release nothing */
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
    case PA_DR_AUTHFAIL:                                     /* a definite refusal by TZ: the ADSP did not start */
        if ((s->P.Hold & bit) != 0) {
            s->P.PinSkipN++;
            return PA_R_PIN;
        }
        s->P.Pin &= ~bit;
        break;
    case PA_DR_HANDOVER:                                     /* the ADSP holds the rails itself; load_state stays on until shutdown */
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

/* D0Exit / FailSafe: like a failure before AUTH -- Drop(PREAUTH) of every client, then load_state off separately. With a pin / Hold both
 * operations refuse and write nothing. */
static void PaAutoDrop(PA_ST *s)
{
    unsigned int c;
    for (c = 0; c < PA_CL_N; c++) (void)PaDrop(s, c, PA_DR_PREAUTH);
    (void)PaLoad(s, PA_CL_ADSP, 0u, 0u);
}

/* Dry run for the plan: RSC, probe of the channel, "on", vote top. Call it on an instance with Live = 0 after PaRailsScan. */
static void PaDryPlan(PA_ST *s, unsigned int UpOk)
{
    (void)PaRscCheck(s);
    if (s->P.Live == 0 && s->P.RscOk != 0) {                 /* rest of the previous command in TCS0: reads only, for the report */
        if (PaRd(s, PA_W_TCS, PA_T_ADDR, &s->P.TPreAddr)) (void)PaRd(s, PA_W_TCS, PA_T_DATA, &s->P.TPreData);
    }
    if (PaQmpOpen(s, UpOk)) (void)PaQmpSend(s, 1u);
    (void)PaVote(s, PA_CL_ADSP, PA_LVL_TOP, PA_LVL_TOP);
}

/* Whether the dry result allows real actions (mode 2 after dry, mode 3 before the first action). */
static int PaDryClean(const PA_PUB *p, unsigned int UpOk)
{
    if (p->Live != 0 || p->ErrAll != 0 || p->ErrQ != 0 || p->ErrT != 0) return 0;
    if (p->QState != PA_QS_FREE && !(p->QState == PA_QS_UP && UpOk != 0)) return 0;
    return p->RscOk != 0 && p->RCnt[0] >= 2u && p->RCnt[1] >= 2u && p->PlanN != 0 && p->PlanN <= PA_PLAN_N;
}
