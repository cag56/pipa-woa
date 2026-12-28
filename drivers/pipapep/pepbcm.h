// SPDX-License-Identifier: MIT
/*
 * pepbcm.h -- 3.0.0.33: the pure logic of the module "DDR/BCM" (votes of BCM SH4/SH0/MC0/ACV on the path CPU->EBI through APPS RSC DRV2, TCS1),
 * without the WDK. Included by pipapep_bcm.h (driver) and test/bcmsim.c (host): the SAME code is tested.
 * our own design note.
 *
 * !!! Writing votes (BcmMode 2 + BcmWriteOk 1) changes the memory clock. Until you have checked it on your tablet use only BcmMode 1. !!!
 *
 * Sources (L = Linux, pipa-mainline; DT = arch/arm64/boot/dts/qcom/sm8250.dtsi), values only:
 *   BCM/nodes     drivers/interconnect/qcom/sm8250.c: chm_apps :367 (ch 2, bw 32) -> bcm_sh4 :1476; qns_llcc :1119 (ch 4, bw 16)
 *                 -> bcm_sh0 :1413 (keepalive); ebi :1158 (ch 4, bw 4) -> bcm_mc0 :1406 (keepalive), bcm_acv :1398 (enable_mask BIT(3)).
 *   formula       drivers/interconnect/qcom/bcm-voter.c bcm_aggregate / bcm_aggregate_mask / tcs_cmd_gen / tcs_list_gen;
 *                 vote_scale 1000 (icc-rpmh.c:183-184); aux cmd-db = struct bcm_db { le32 unit; le16 width; u8 vcd; u8 rsv }
 *                 (icc-rpmh.h:49-54). Word: BCM_TCS_CMD (include/soc/qcom/tcs.h:66-77): commit b30, valid b29, x 27:14, y 13:0.
 *   RSC           apps_rsc drv-id 2, tcs-offset 0xd00, tcs-config ACTIVE 2 first (DT :6163-6176) => TCS0, TCS1 = ACTIVE;
 *                 TCS step 0x2A0, layout v2.7 as in pepadsp.h (WAITC +0x10, CTRL +0x14, STATUS +0x18, CMD_ENABLE +0x1C,
 *                 command j: MSGID +0x30, ADDR +0x34, DATA +0x38, CMD_STATUS +0x3C, step 0x14); IRQ_ENABLE/STATUS/CLEAR
 *                 +0x00/+0x04/+0x08 from tcs-offset -- registers of the DRV, bit n = TCSn.
 *
 * Rules (checked by test/bcmsim.c):
 *   - every access goes through BcmRd/BcmWr => BcmWlOk. A write is allowed ONLY to TCS1 (CTRL, CMD_ENABLE, MSGID/ADDR/DATA of commands 0..3)
 *     and to the DRV IRQ_CLEAR (0xD08) with exactly the value 0x2 (the bit of TCS1; Linux tcs_tx_done clears the IRQ of its TCS the same way). TCS0/2..8, RSC
 *     ID/CFG, cmd-db, PMIC/SPMI -- never (there are no windows for them at all, except reads of cmd-db and RSC).
 *   - Live = 0 (BcmMode 1, or 2 without BcmWriteOk) => BcmWr writes nothing, plan only (Plan).
 *   - before a transaction TCS1 must be idle (STATUS b0 = 1, CTRL = 0, CMD_ENABLE = 0, IRQ_STATUS b1 = 0), otherwise no writes.
 *   - votes go in a separate transaction per VCD (rising VCD, as cmp_vcd), commit on the last command of the VCD.
 *   - an error before the trigger (readback) => clean TCS1 and put the groups already changed BACK to their former words (Lkg); a time-out after
 *     the trigger => TCS1 counts as busy, no write ever again (no way back: TCS1 is not available). Any error => a latch.
 *   - TSENS cap (as TsCap): T1 = 75 C => ceiling normal (2092), T2 = 80 C => ceiling floor (1017); sensor invalid / stale for
 *     BadRun ticks in a row => ceiling floor; down (removing the cap) one level at a time after MinS good ticks with T <= threshold - Hyst.
 *
 * 3.0.0.36 (fixes V1-V7 to 3.0.0.33):
 *   V1 the words we write = max(formula of the level, vote of UEFI on DRV2) for x and y; ACV -- OR of the masks (BcmPlan -> X.MWord). Arming only
 *      if dry found valid votes of UEFI for MC0 and ACV (or BcmNoCurOk = 1 -- a decision of a person), the vote of UEFI is not above
 *      perf (else the cap has no effect) and no match has b31 set (BcmArmGate).
 *   V2 arming only with IRQ_ENABLE b1 = 1 (dry), and every transaction reads IRQ_ENABLE again: without b1 -- no write at all.
 *   V3 after 0x28 (resume) Hw = NONE => the vote is written again at the next tick; X.CurTcs/CurEn -- where the votes of UEFI are.
 *   V4 kill / Stop / FailSafe (not DEAD, not IO) => ONE attempt to lower the vote to floor (BcmRetreat), from the tick, not during sleep.
 *   V5 the way back before the first success goes to the merged floor = max(UEFI, floor), not below the vote of UEFI.
 *   V6 gate of a transaction: WAIT_FOR_CMPL of TCS1 = 0.
 *   V7 RESP_REQ on every command (as Linux ACTIVE: wait_for_compl = true).
 *   + limits of values in BcmWlOk: CTRL only 0 / EN / EN|TRIG, CMD_ENABLE <= 0xF, MSGID only BCM_MSGID_V, ADDR -- slave BCM (5),
 *     DATA without b31. The layout of BCM_P (Bcm_Dry / Bcm_St) did NOT change: the new fields are in BCM_X (REG_BINARY Bcm_V17D / Bcm_V17L).
 *
 * 3.0.0.37: BcmDbScan accepts aux Width = 0 ONLY for a BCM mask (gBcmMask != 0 -- that is ACV, by
 *   name; cmd-db of pipa: unit 1, width 0, vcd 11). Before, this zero width failed the whole scan. ErrVal at E_DB says which BCMs failed.
 *   Whitelist, transactions, gates and formulas did NOT change.
 *
 * 3.0.0.39 (decision of 19 Dec 2026):
 *   Y.By = 1 (driver: BcmBypass24 = 1) -- a bypass of gates 2 (NOIRQ) and 4 (NOCUR). Y.By = 0 -- every access and every decision as in 3.0.0.38.
 *   Gate 2, variant B: IRQ_ENABLE is not written at all. The end: IRQ_STATUS b1, or CMD_STATUS COMPL of ALL commands of the group + STATUS idle.
 *     COMPL of each of them must be 0 BEFORE the trigger, otherwise E_STALE without any write. Limit 100 ms (as pepadsp.h). No retry.
 *   Gate 4: the vote of UEFI may be invisible, so the level PERF of SH4/SH0/MC0 is a saturated word x = y = 0x3FFF (the 14-bit maximum: it cannot be
 *     below any vote of UEFI; Linux sends the same before sync_state: icc-rpmh init INT_MAX -> bcm-voter cuts to 0x3FFF).
 *     ACV -- our mask OR the bits of UEFI, but ONLY if the vote of UEFI is visible in an ACTIVE TCS; not visible -- ACV is not written (Y.AcvSkip), UEFI's stays.
 *   BcmArmGate did NOT change by a single line: BcmArmGateBy gives it a copy of the state with exactly these two facts filled in; the same code counts the other gates.
 */
#ifndef PEPBCM_H
#define PEPBCM_H
#include "rpmh_core.h"

#ifndef BCM_XCHG                         /* driver: InterlockedExchange (PPM callbacks at any IRQL) */
#define BCM_XCHG(p, v)   (*(p) = (v))
#endif

#define BCM_N            4u
#define BCM_I_SH4        0u
#define BCM_I_SH0        1u
#define BCM_I_MC0        2u
#define BCM_I_ACV        3u
#define BCM_LVL_N        3u
#define BCM_LVL_FLOOR    0u              /* DDR 1017 MHz */
#define BCM_LVL_NORMAL   1u              /* DDR 2092 MHz */
#define BCM_LVL_PERF     2u              /* DDR 2736 MHz (only BcmPerfTop = 1) */
#define BCM_HW_NONE      0xFFFFFFFFu     /* there was no vote of ours yet */

/* ---- windows ---- */
#define BCM_W_CMDDB      0u              /* 0x80860000 / 0x20000, read only */
#define BCM_W_RSC        1u              /* 0x18220000 (APPS RSC DRV2): reads ID/CFG/IRQ/TCS0..8, writes only TCS1 + IRQ_CLEAR b1 */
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
#define BCM_TCS_ID       1u              /* the ONLY TCS the module writes to */
#define BCM_TCS_RDMAX    9u              /* TCS0..8 are read (DT: 2+3+3+1) */
#define BCM_TCS_ACTM     0x3u  /* 3.0.0.38 H3: TCS0, TCS1 = ACTIVE (DT sm8250 apps_rsc: ACTIVE 2, SLEEP 3, WAKE 3, CONTROL 1) */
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
#define BCM_CMD_MAX      4u              /* commands in a transaction (BCM_N) */
#define BCM_MSGID        (8u | (1u << 16))            /* LEN 8 | WRITE */
#define BCM_MSGID_RESP   (1u << 8)                    /* RESP_REQ */
#define BCM_MSGID_V      (BCM_MSGID | BCM_MSGID_RESP) /* 3.0.0.36 V7: on EVERY command (Linux DEFINE_RPMH_MSG_ONSTACK wait_for_compl) */
#define BCM_CMDEN_MAX    ((1u << BCM_CMD_MAX) - 1u)   /* 0xF */
#define BCM_CTRL_EN      (1u << 16)
#define BCM_CTRL_TRIG    (1u << 24)
#define BCM_CMDST_COMPL  (1u << 16)
#define BCM_CMDST_ISSUED (1u << 8)
#define BCM_VOTE_SAT     0x3FFFu         /* 3.0.0.39: the largest that fits into x / y (BCM_TCS_CMD_VOTE_MASK) */
#define BCM_RB_TRIES     50u
#define BCM_RB_US        20u
#define BCM_POLL_US      20u
#define BCM_POLL_N       250u            /* 250 x 20 us = 5 ms limit of the wait */
#define BCM_POLL_N_BY    5000u           /* 3.0.0.39, only Y.By: 5000 x 20 us = 100 ms (as PA_T_TMO_MS; Linux waits 10 s) */
#define BCM_RING_N       8u
#define BCM_LATE_N       5u
#define BCM_SLV_BCM      5u

#define BCM_ACC_RD       1u
#define BCM_ACC_WR       2u

/* ---- errors (latches) ---- */
#define BCM_E_WL         1u    /* access outside the whitelist */
#define BCM_E_IO         2u    /* Rd/Wr refused (not mapped / exception) */
#define BCM_E_DB         3u    /* cmd-db: no name / aux / slave / unit 0 / width 0 (mask ACV: width not 0) / equal addresses */
#define BCM_E_RSC        4u    /* DRV_ID major != 2, TCS < 2, commands < 4 */
#define BCM_E_TBUSY      5u    /* TCS1 not idle before the write */
#define BCM_E_RB         6u    /* read-back differs (before the trigger) */
#define BCM_E_TMO        7u    /* no end after the trigger: TCS1 is not touched any more */
#define BCM_E_LVL        8u    /* level outside the table / plan not ready */
#define BCM_E_RBK        9u    /* the way back failed */
#define BCM_E_WAITC      10u   /* 3.0.0.36 V6: WAIT_FOR_CMPL of TCS1 != 0 before the write */
#define BCM_E_NOIRQ      11u   /* 3.0.0.36 V2: IRQ_ENABLE b1 = 0 before the write (the end could not be seen) */
#define BCM_E_DEAD       12u   /* 3.0.0.36: TCS1 is dead (X.Dead) -- no more transactions */
#define BCM_E_STALE      13u   /* 3.0.0.39, only Y.By: COMPL was set before the trigger (a new one could not be told apart) => 0 writes */

/* 3.0.0.36: arming gates (BcmArmGate), Bcm_Gate */
#define BCM_G_OK         0u
#define BCM_G_CURBAD     1u    /* V1: a match of a BCM address with a word whose b31 = 1 (not a BCM vote) */
#define BCM_G_NOIRQ      2u    /* V2: dry IRQ_ENABLE b1 = 0 */
#define BCM_G_WAITC      3u    /* V6: dry WAIT_FOR_CMPL TCS1 != 0 */
#define BCM_G_NOCUR      4u    /* V1; 3.0.0.38 H3: no enabled vote in an ACTIVE TCS for any of the four BCMs (BcmNoCurOk -- only MC0/ACV) */
#define BCM_G_HIGH       5u    /* V1: the vote of UEFI is above perf (the cap could not lower it) */
#define BCM_G_T1BUSY     6u    /* dry: TCS1 not idle */
#define BCM_G_NOTEVAL    0xFFu /* the gates were not counted yet (dry not clean / not done): Bcm_Gate = 0 only after a real OK */

#define BCM_DB_IRQ       1u
#define BCM_DB_COMPL     2u

typedef struct BCM_IO {
    void *Ctx;
    int  (*Rd)(void *Ctx, unsigned int Win, unsigned int Off, unsigned int *Val);
    int  (*Wr)(void *Ctx, unsigned int Win, unsigned int Off, unsigned int Val);   /* NULL => no writes */
    void (*Wait)(void *Ctx, unsigned int Us);
} BCM_IO;

#define BCM_PLAN_N       32u

/* REG_BINARY Bcm_St (dry and live). Only unsigned int: the same layout on the host and on ARM64. */
typedef struct BCM_P {
    unsigned int Live, DbRc, DbOk, RscOk;
    unsigned int Addr[BCM_N], Unit[BCM_N], Width[BCM_N], Vcd[BCM_N], AuxLen[BCM_N];
    unsigned int RscId, RscCfg, NTcs, Ncpt;
    unsigned int T1Pre[6];               /* TCS1 before any write: STATUS, CTRL, CMDEN, WAITC, IRQ_EN, IRQ_ST (DRV) */
    unsigned int T1Cmd[BCM_CMD_MAX][4];  /* TCS1 commands 0..3: MSGID, ADDR, DATA, CMD_STATUS (reads only) */
    unsigned int CurAt[BCM_N];           /* "current votes": where in TCS0..8 the ADDR of this BCM was found ((tcs << 8) | cmd), 0xFFFFFFFF -- nowhere */
    unsigned int CurData[BCM_N], CurHits[BCM_N];
    unsigned int TcsSt[BCM_TCS_RDMAX][3];/* STATUS, CTRL, CMDEN of every TCS (reads only) */
    unsigned int Order[BCM_N];           /* order of sending (rising VCD, then index) */
    unsigned int Commit[BCM_N];          /* 1 -- last command of its VCD (by Order) */
    unsigned int X[BCM_LVL_N][BCM_N], Y[BCM_LVL_N][BCM_N], Word[BCM_LVL_N][BCM_N];
    unsigned int PlanOk;
    unsigned int Hw;                     /* the level that is in the hardware (BCM_HW_NONE -- none of ours yet) */
    unsigned int Lkg[BCM_N], LkgKnown;   /* last SUCCESSFUL words of every BCM (way back); before the first -- floor */
    unsigned int TxN, TxFail, RbkN, RbkFail, ApplyN;
    unsigned int ErrAll, ErrT, ErrAt, ErrVal;
    unsigned int NRd, NWr, TPolls, TDoneBy, TIrq, TCmdSt, TSt;
    unsigned int PlanN;
    unsigned int Plan[BCM_PLAN_N][2];    /* dry: (Win << 28 | Off), Val */
} BCM_P;

/* 3.0.0.36: REG_BINARY Bcm_V17D (dry) / Bcm_V17L (live). Only unsigned int. The layout of BCM_P above did not change. */
typedef struct BCM_X {
    unsigned int CurMaxX[BCM_N], CurMaxY[BCM_N];  /* V1: maximum of x / y among the VALID (b29) votes for the address of the BCM in TCS0..8; ACV -- OR */
    unsigned int CurValid[BCM_N];                 /* V1: number of valid matches */
    unsigned int CurTcs[BCM_N];                   /* V3: bit t -- the address of the BCM was found in TCSt */
    unsigned int CurEn[BCM_N];                    /* V3: bit t -- and that command of TCSt is enabled (CMD_ENABLE) */
    unsigned int CurBad;                          /* V1: matches with b31 = 1 */
    unsigned int MWord[BCM_LVL_N][BCM_N];         /* V1: the words really written: max(formula, UEFI), the commit is ours */
    unsigned int Raise[BCM_LVL_N];                /* V1: bit k -- the word of the level was raised by the vote of UEFI */
    unsigned int MergeOk;                         /* V1: MWord was computed */
    unsigned int Dead;                            /* a trigger without an end / IO after the trigger: TCS1 is not touched any more */
    unsigned int RetreatN, RetreatOk, RetreatErr; /* V4 */
    unsigned int SysSeen, ResumeN;                /* V3 */
    unsigned int GateIrqEn, GateWaitc;            /* V2 / V6: last values read at the gate of a transaction */
    unsigned int NoIrqN, WaitcN;                  /* V2 / V6: refusals of the gate (no writes) */
    unsigned int CurAct[BCM_N];                   /* 3.0.0.38 H3: valid votes in ENABLED commands of the ACTIVE TCS (BCM_TCS_ACTM); at the end, so the offsets above stay the same */
} BCM_X;

/* 3.0.0.39: REG_BINARY Bcm_V39D (dry) / Bcm_V39L (live), written ONLY when By = 1. Only unsigned int. BCM_P / BCM_X did not change. */
typedef struct BCM_Y {
    unsigned int By;                              /* 1 -- the bypass of gates 2 and 4 is active */
    unsigned int GateRaw;                         /* BcmArmGate without the bypass (what 3.0.0.38 would say) */
    unsigned int SeenAct[BCM_N];                  /* valid votes in the ACTIVE TCS, DISABLED commands too (trace of a request that was carried out) */
    unsigned int AcvSkip;                         /* 1 -- the ACV vote of UEFI is not visible: ACV is never written */
    unsigned int StaleN, StaleSt;                 /* refusals E_STALE; CMD_STATUS (OR) at that moment */
    unsigned int TmoN, TmoSt, TmoIrq, TmoIrqEn, TmoCs[BCM_CMD_MAX];   /* state of TCS1 at the moment of the time-out */
    unsigned int LateOn, LateTick, LateN;         /* late READS after the time-out */
    unsigned int Late[BCM_LATE_N][4];             /* tick after the time-out, STATUS, CMD_STATUS of the last command, IRQ_STATUS */
    unsigned int RingN;                           /* transactions with a trigger; number i is Ring[i % BCM_RING_N] */
    unsigned int Ring[BCM_RING_N][8];             /* commands, DATA of the last one, DoneBy (0 -- time-out), polls, CMD_STATUS, STATUS, IRQ_STATUS, IRQ_ENABLE */
} BCM_Y;

/* 3.0.0.40: stop at once. Stop is asked BEFORE every transaction (and way back, retreat, rewrite after sleep, lowering by the cap). Driver only,
 * Live only; NULL => 3.0.0.39. Held = 1: the last transaction was not started because of Stop -- not an error (no ErrT, no AutoKill). */
typedef struct BCM_Z {
    int (*Stop)(void *Ctx);
    unsigned int Held, HeldN;
} BCM_Z;

typedef struct BCM_ST {
    BCM_IO Io;
    BCM_P  P;
    BCM_X  X;
    BCM_Y  Y;                            /* 3.0.0.39: at the end */
    BCM_Z  Z;                            /* 3.0.0.40: at the end */
} BCM_ST;

/* ---- switch and kernel notifications (outside the driver only through these functions) ---- */
typedef struct BCM_GLB {
    volatile int On;                     /* 1 only with BcmMode 1/2; 0 => no line of the module runs */
    volatile int Sys;                    /* 0x27 without 0x28: the TCS is not touched */
    volatile int Epoch;                  /* 0x18 low-power epoch (display off): the target is floor */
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

/* ---- levels (kBps, as the Linux OPP) ---- */
static const unsigned int gBcmIb[BCM_LVL_N] = { 4068000u, 8368000u, 10944000u };
static const unsigned int gBcmAb[BCM_LVL_N] = { 2400000u, 2400000u, 4236888u };
static const unsigned int gBcmBw[BCM_N]   = { 32u, 16u, 4u, 4u };      /* buswidth of the node */
static const unsigned int gBcmCh[BCM_N]   = { 2u, 4u, 4u, 4u };        /* channels */
static const unsigned int gBcmKeep[BCM_N] = { 0u, 1u, 1u, 0u };        /* keepalive */
static const unsigned int gBcmMask[BCM_N] = { 0u, 0u, 0u, 0x8u };      /* enable_mask (ACV) */
static const char gBcmName[BCM_N][4] = { "SH4", "SH0", "MC0", "ACV" };

/* ---------------- whitelist ---------------- */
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
        return 1;                                             /* MSGID/ADDR/DATA/CMD_STATUS of commands 0..15 */
    }
    if (Acc != BCM_ACC_WR) return 0;
    if (Off == BCM_R_IRQ_CLR) return Val == BCM_IRQ_BIT;      /* only the bit of TCS1 */
    /* 3.0.0.36: limits of values (not only of addresses) */
    if (Off == BCM_T1 + BCM_T_CTRL) return Val == 0u || Val == BCM_CTRL_EN || Val == (BCM_CTRL_EN | BCM_CTRL_TRIG);
    if (Off == BCM_T1 + BCM_T_CMDEN) return Val <= BCM_CMDEN_MAX;
    for (j = 0; j < BCM_CMD_MAX; j++) {
        if (Off == BCM_T1 + BCM_C_MSGID(j)) return Val == BCM_MSGID_V;
        if (Off == BCM_T1 + BCM_C_ADDR(j)) return Val != 0u && Val < 0x100000u && ((Val >> 16) & 0xFu) == BCM_SLV_BCM;
        if (Off == BCM_T1 + BCM_C_DATA(j)) return (Val >> 31) == 0u;
    }
    return 0;
}

/* ---------------- access ---------------- */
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
    if (s->P.Live == 0) {                                     /* dry: plan only */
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

/* ---------------- cmd-db: addresses and aux (unit, width, vcd) ---------------- */
/* Hdr -- 36 words, Rec -- RPDB_REC_MAX records (temporary, of the caller). 1 => all 4 usable (fail-closed).
 * 3.0.0.37: a BCM mask (ACV) votes one-hot (BcmVote does not read Unit/Width, as Linux bcm_aggregate_mask), so its Width in cmd-db is 0.
 * Width = 0 exactly when gBcmMask != 0; any other combination is refused. On refusal: ErrVal bits 3:0 -- the BCM did not pass the check,
 * 11:8 -- the record is unusable (RpDbUsable: missing / a duplicate with another address / broken flags). */
static int BcmDbScan(BCM_ST *s, unsigned int *Hdr, RPDB_REC *Rec)
{
    RPDB_WANT w[BCM_N];
    RPDB_STAT st;
    unsigned int i, j, bad = 0;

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
        if (!w[i].Usable) bad |= 0x100u << i;
        if (s->P.DbRc != RPDB_OK || !w[i].Usable || w[i].AuxLen < 8u || s->P.Unit[i] == 0 ||
            (s->P.Width[i] == 0) != (gBcmMask[i] != 0) || ((w[i].Addr >> 16) & 0xFu) != BCM_SLV_BCM) bad |= 1u << i;
        for (j = 0; j < i; j++) if (s->P.Addr[j] == s->P.Addr[i]) bad |= 1u << i;
    }
    if (bad != 0) {
        BcmErr(s, &s->P.ErrT, BCM_E_DB, BCM_W_CMDDB, 0);
        s->P.ErrVal = bad;
    }
    s->P.DbOk = (bad == 0) ? 1u : 0u;
    return bad == 0;
}

/* ---------------- RSC: layout v2.x, DRV2, TCS >= 2, commands >= 4 ---------------- */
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

/* 3.0.0.36 V1/V3: books one match of the address of BCM k in TCS t (En -- the command is enabled in CMD_ENABLE), word D. No hardware access.
 * A valid (b29) vote: x 27:14 / y 13:0 -> maximum; ACV (mask) -> OR. b31 = 1 => not a BCM word: only the counter CurBad (gate V1). */
static void BcmCurAdd(BCM_ST *s, unsigned int k, unsigned int t, unsigned int En, unsigned int D)
{
    unsigned int x = (D >> 14) & 0x3FFFu, y = D & 0x3FFFu;

    if (k >= BCM_N || t >= 32u) return;
    s->X.CurTcs[k] |= 1u << t;
    if (En != 0) s->X.CurEn[k] |= 1u << t;
    if ((D >> 31) != 0) { s->X.CurBad++; return; }
    if (((D >> 29) & 1u) == 0) return;                        /* valid = 0: there is no vote */
    s->X.CurValid[k]++;
    if (((BCM_TCS_ACTM >> t) & 1u) != 0) s->Y.SeenAct[k]++;                /* 3.0.0.39: only counted (a trace of UEFI, even if disabled) */
    if (En != 0 && ((BCM_TCS_ACTM >> t) & 1u) != 0) s->X.CurAct[k]++;      /* 3.0.0.38 H3 */
    if (gBcmMask[k] != 0) {
        s->X.CurMaxX[k] |= x;
        s->X.CurMaxY[k] |= y;
    } else {
        if (x > s->X.CurMaxX[k]) s->X.CurMaxX[k] = x;
        if (y > s->X.CurMaxY[k]) s->X.CurMaxY[k] = y;
    }
}

/* Reads only: state of TCS1 and a search for the addresses of our BCMs in TCS0..min(NTcs,9)-1 ("current votes" -- what is left in the commands). */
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
                if (s->P.CurAt[k] == 0xFFFFFFFFu) {          /* first match (TCS0/1 ACTIVE come first) */
                    s->P.CurAt[k] = (t << 8) | j;
                    s->P.CurData[k] = d;
                }
                BcmCurAdd(s, k, t, (s->P.TcsSt[t][2] >> j) & 1u, d);   /* 3.0.0.36 V1/V3 */
            }
        }
    }
    return 1;
}

/* ---------------- formula (bcm-voter.c) ---------------- */
static unsigned long long BcmDiv(unsigned long long Num, unsigned long long Base)
{
    if (Base == 0) return 0;
    if (Num != 0 && Num < Base) return 1;
    return Num / Base;
}

/* x/y of one BCM with one node of the path (ab/ib in kBps). Not cut to 0x3FFF (BcmWord does it). */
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

/* Order by VCD, words of all levels, Lkg = floor. Needs DbOk. */
static int BcmPlan(BCM_ST *s)
{
    unsigned int i, j, k, t, l;
    unsigned long long x, y;

    s->P.PlanOk = 0;
    s->Y.AcvSkip = 0;
    if (s->P.DbOk == 0) return 0;
    for (i = 0; i < BCM_N; i++) s->P.Order[i] = i;
    for (i = 1; i < BCM_N; i++) {                             /* insertion sort: stable by (Vcd, index) */
        t = s->P.Order[i];
        for (j = i; j > 0 && s->P.Vcd[s->P.Order[j - 1u]] > s->P.Vcd[t]; j--) s->P.Order[j] = s->P.Order[j - 1u];
        s->P.Order[j] = t;
    }
    for (i = 0; i < BCM_N; i++) {
        k = s->P.Order[i];
        s->P.Commit[k] = (i + 1u == BCM_N || s->P.Vcd[s->P.Order[i + 1u]] != s->P.Vcd[k]) ? 1u : 0u;
    }
    /* 3.0.0.39: "our mask OR the bits of UEFI" is impossible while the bits of UEFI are not visible => ACV is not written; it shares a VCD with another BCM => no plan */
    for (i = 0; s->Y.By != 0 && i < BCM_N; i++) {
        k = s->P.Order[i];
        if (gBcmMask[k] == 0 || s->Y.SeenAct[k] != 0) continue;
        if (s->P.Commit[k] == 0 || (i != 0 && s->P.Commit[s->P.Order[i - 1u]] == 0)) return 0;
        s->Y.AcvSkip = 1;
    }
    for (l = 0; l < BCM_LVL_N; l++) {
        s->X.Raise[l] = 0;
        for (k = 0; k < BCM_N; k++) {
            unsigned long long mx, my;
            BcmVote(k, gBcmAb[l], gBcmIb[l], s->P.Unit[k], s->P.Width[k], &x, &y);
            s->P.X[l][k] = (x > 0xFFFFFFFFull) ? 0xFFFFFFFFu : (unsigned int)x;
            s->P.Y[l][k] = (y > 0xFFFFFFFFull) ? 0xFFFFFFFFu : (unsigned int)y;
            s->P.Word[l][k] = BcmWord(s->P.Commit[k], x, y);           /* the formula (as 3.0.0.33; Bcm_Dry) */
            /* 3.0.0.36 V1: the AMC of DRV2 REPLACES the vote of UEFI on the same DRV => not below it (x and y separately); ACV -- OR of the masks */
            mx = (x > 0x3FFFull) ? 0x3FFFull : x;
            my = (y > 0x3FFFull) ? 0x3FFFull : y;
            if (gBcmMask[k] != 0) {
                mx |= s->X.CurMaxX[k];
                my |= s->X.CurMaxY[k];
            } else {
                if (s->X.CurMaxX[k] > mx) mx = s->X.CurMaxX[k];
                if (s->X.CurMaxY[k] > my) my = s->X.CurMaxY[k];
                if (s->Y.By != 0 && l == BCM_LVL_PERF) mx = my = BCM_VOTE_SAT;   /* 3.0.0.39: >= any vote of UEFI, even an invisible one */
            }
            s->X.MWord[l][k] = BcmWord(s->P.Commit[k], mx, my);
            if (s->X.MWord[l][k] != s->P.Word[l][k]) s->X.Raise[l] |= 1u << k;
        }
    }
    s->X.MergeOk = 1;
    /* 3.0.0.36 V5: the way back before the first success -- to the merged floor = max(UEFI, floor), that is not below the vote of UEFI */
    /* 3.0.0.39: with the bypass the vote of UEFI may be unknown => before the first success Lkg = saturated: the way back lowers nothing */
    for (k = 0; k < BCM_N; k++) s->P.Lkg[k] = s->X.MWord[(s->Y.By != 0) ? BCM_LVL_PERF : BCM_LVL_FLOOR][k];
    s->P.LkgKnown = 0;
    s->P.PlanOk = 1;
    return 1;
}

/* ---------------- TCS1: one transaction = one VCD group ---------------- */
/* Clean TCS1 after an error BEFORE the trigger (no read-back: no second error becomes a latch here). */
static void BcmTcsClean(BCM_ST *s)
{
    (void)BcmWr(s, BCM_W_RSC, BCM_T1 + BCM_T_CTRL, 0u);
    (void)BcmWr(s, BCM_W_RSC, BCM_T1 + BCM_T_CMDEN, 0u);
}

#define BCM_TX_OK        0
#define BCM_TX_NOWR      1     /* nothing was written (busy / a latch before the start) */
#define BCM_TX_ABORT     2     /* something was written, no trigger, TCS1 was cleaned */
#define BCM_TX_DEAD      3     /* there was a trigger and no end, or IO: TCS1 is not touched any more */

/* 3.0.0.39: CMD_STATUS of commands 0..N-1 of TCS1 (reads only): *And / *Or. 0 -- IO refused. */
static int BcmCmdSt(BCM_ST *s, unsigned int N, unsigned int *And, unsigned int *Or)
{
    unsigned int j, c;
    *And = 0xFFFFFFFFu;
    *Or = 0;
    for (j = 0; j < N; j++) {
        if (!BcmRd(s, BCM_W_RSC, BCM_T1 + BCM_C_CMDST(j), &c)) return 0;
        *And &= c;
        *Or |= c;
    }
    return 1;
}

/* 3.0.0.39: log of a transaction with a trigger (memory only; with Done = 0 also CMD_STATUS of every command -- reads) and permission for late reads. */
static void BcmNote(BCM_ST *s, unsigned int N, unsigned int Data, unsigned int Done, unsigned int Cs, unsigned int St, unsigned int Irq)
{
    unsigned int *r = s->Y.Ring[s->Y.RingN % BCM_RING_N], j;
    r[0] = N; r[1] = Data; r[2] = Done; r[3] = s->P.TPolls; r[4] = Cs; r[5] = St; r[6] = Irq; r[7] = s->X.GateIrqEn;
    s->Y.RingN++;
    if (Done != 0) return;
    s->Y.TmoN++;
    s->Y.TmoSt = St;
    s->Y.TmoIrq = Irq;
    s->Y.TmoIrqEn = s->X.GateIrqEn;
    for (j = 0; j < N && j < BCM_CMD_MAX; j++) (void)BcmRd(s, BCM_W_RSC, BCM_T1 + BCM_C_CMDST(j), &s->Y.TmoCs[j]);
    s->Y.LateOn = N;
}

/* 3.0.0.39: once per tick after a time-out: did it end late. ONLY reads; unlocks nothing (X.Dead is for good). 1 => recorded. */
static int BcmLate(BCM_ST *s)
{
    static const unsigned int at[BCM_LATE_N] = { 1u, 2u, 5u, 30u, 120u };
    unsigned int *r;
    if (s->Y.By == 0 || s->Y.LateOn == 0 || s->Y.LateOn > BCM_CMD_MAX || s->Y.LateN >= BCM_LATE_N || s->P.ErrAll != 0) return 0;
    if (++s->Y.LateTick < at[s->Y.LateN]) return 0;
    r = s->Y.Late[s->Y.LateN];
    if (!BcmRd(s, BCM_W_RSC, BCM_T1 + BCM_T_STATUS, &r[1]) || !BcmRd(s, BCM_W_RSC, BCM_T1 + BCM_C_CMDST(s->Y.LateOn - 1u), &r[2]) ||
        !BcmRd(s, BCM_W_RSC, BCM_R_IRQ_ST, &r[3])) return 0;
    r[0] = s->Y.LateTick;
    s->Y.LateN++;
    return 1;
}

/* Idx[0..N-1] -- indexes of BCMs, Data[] -- words (commit is already in the word). Call only through BcmTx (latch X.Dead). */
static int BcmTx0(BCM_ST *s, const unsigned int *Idx, const unsigned int *Data, unsigned int N)
{
    unsigned int v[7], j, irq = 0, cs = 0, st = 0, stale = 0, done = 0, en = 0, ok, ca = 0, co = 0;
    const unsigned int pn = (s->Y.By != 0) ? BCM_POLL_N_BY : BCM_POLL_N;

    if (s->P.ErrAll != 0 || s->P.RscOk == 0 || s->P.PlanOk == 0 || N == 0 || N > BCM_CMD_MAX) return BCM_TX_NOWR;
    if (s->X.Dead != 0) {                                     /* 3.0.0.36: a dead TCS1 is NEVER touched (by a way back or a retreat either) */
        BcmErr(s, &s->P.ErrT, BCM_E_DEAD, BCM_W_RSC, BCM_T1);
        return BCM_TX_NOWR;
    }
    if (!BcmRd(s, BCM_W_RSC, BCM_T1 + BCM_T_STATUS, &v[0]) || !BcmRd(s, BCM_W_RSC, BCM_T1 + BCM_T_CTRL, &v[1]) ||
        !BcmRd(s, BCM_W_RSC, BCM_T1 + BCM_T_CMDEN, &v[2]) || !BcmRd(s, BCM_W_RSC, BCM_R_IRQ_ST, &v[3]) ||
        !BcmRd(s, BCM_W_RSC, BCM_T1 + BCM_C_CMDST(N - 1u), &v[4]) || !BcmRd(s, BCM_W_RSC, BCM_T1 + BCM_T_WAITC, &v[5]) ||
        !BcmRd(s, BCM_W_RSC, BCM_R_IRQ_EN, &v[6])) return BCM_TX_DEAD;
    s->X.GateWaitc = v[5];
    s->X.GateIrqEn = v[6];
    if ((v[0] & 1u) == 0 || v[1] != 0 || v[2] != 0 || (v[3] & BCM_IRQ_BIT) != 0) {
        BcmErr(s, &s->P.ErrT, BCM_E_TBUSY, BCM_W_RSC, BCM_T1 + BCM_T_STATUS);
        s->P.ErrVal = v[0];
        return BCM_TX_NOWR;
    }
    /* V6/V2 -- Live only: in dry the plan goes on and BcmArmGate shows the reason (T1Pre[3], T1Pre[4]) */
    if (s->P.Live != 0 && v[5] != 0) {                        /* 3.0.0.36 V6: WAIT_FOR_CMPL is not ours and not 0 => the meaning of commit is unknown */
        s->X.WaitcN++;
        BcmErr(s, &s->P.ErrT, BCM_E_WAITC, BCM_W_RSC, BCM_T1 + BCM_T_WAITC);
        s->P.ErrVal = v[5];
        return BCM_TX_NOWR;
    }
    if (s->P.Live != 0 && s->Y.By != 0) {                     /* 3.0.0.39 B: COMPL of all commands of the group is not set yet => a new COMPL is unambiguous */
        if (!BcmCmdSt(s, N, &ca, &co)) return BCM_TX_DEAD;
        if ((co & BCM_CMDST_COMPL) != 0) {
            s->Y.StaleN++;
            s->Y.StaleSt = co;
            BcmErr(s, &s->P.ErrT, BCM_E_STALE, BCM_W_RSC, BCM_T1 + BCM_C_CMDST(0));
            s->P.ErrVal = co;
            return BCM_TX_NOWR;
        }
    }
    if (s->P.Live != 0 && s->Y.By == 0 && (v[6] & BCM_IRQ_BIT) == 0) {        /* 3.0.0.36 V2: without IRQ_ENABLE b1 the end of a 2nd transaction cannot be recognised */
        s->X.NoIrqN++;
        BcmErr(s, &s->P.ErrT, BCM_E_NOIRQ, BCM_W_RSC, BCM_R_IRQ_EN);
        s->P.ErrVal = v[6];
        return BCM_TX_NOWR;
    }
    stale = ((v[4] & BCM_CMDST_COMPL) != 0) ? 1u : 0u;
    s->P.TxN++;
    for (j = 0; j < N; j++) {
        unsigned int k = Idx[j];
        unsigned int last = (j + 1u == N) ? 1u : 0u;
        if (k >= BCM_N || ((Data[j] >> 30) & 1u) != last) {   /* commit -- exactly on the last command of the group */
            BcmErr(s, &s->P.ErrT, BCM_E_LVL, BCM_W_RSC, BCM_T1 + BCM_C_DATA(j));
            if (j != 0) BcmTcsClean(s);
            return (j == 0) ? BCM_TX_NOWR : BCM_TX_ABORT;
        }
        if (!BcmWrV(s, BCM_T1 + BCM_C_MSGID(j), BCM_MSGID_V) ||          /* 3.0.0.36 V7: RESP_REQ on every one */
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
        for (s->P.TPolls = 0; s->P.TPolls < pn; s->P.TPolls++) {
            if (s->Io.Wait != 0) s->Io.Wait(s->Io.Ctx, BCM_POLL_US);
            if (!BcmRd(s, BCM_W_RSC, BCM_R_IRQ_ST, &irq) || !BcmRd(s, BCM_W_RSC, BCM_T1 + BCM_C_CMDST(N - 1u), &cs) ||
                !BcmRd(s, BCM_W_RSC, BCM_T1 + BCM_T_STATUS, &st)) return BCM_TX_DEAD;
            if ((irq & BCM_IRQ_BIT) != 0) { done = BCM_DB_IRQ; break; }
            if (stale == 0 && (cs & BCM_CMDST_COMPL) != 0 && (st & 1u) != 0) {
                if (s->Y.By != 0) {                           /* 3.0.0.39 B: COMPL and ISSUED of every command, not only the last */
                    if (!BcmCmdSt(s, N, &ca, &co)) return BCM_TX_DEAD;
                    if ((ca & (BCM_CMDST_COMPL | BCM_CMDST_ISSUED)) != (BCM_CMDST_COMPL | BCM_CMDST_ISSUED)) continue;
                }
                done = BCM_DB_COMPL;
                break;
            }
        }
        if (s->Y.By != 0) BcmNote(s, N, Data[N - 1u], done, cs, st, irq);
        s->P.TIrq = irq;
        s->P.TCmdSt = cs;
        s->P.TSt = st;
        s->P.TDoneBy = done;
        if (done == 0) {                                      /* TCS1 is not touched: the command may still be running */
            BcmErr(s, &s->P.ErrT, BCM_E_TMO, BCM_W_RSC, BCM_T1 + BCM_C_CMDST(N - 1u));
            s->P.ErrVal = cs;
            return BCM_TX_DEAD;
        }
    }
    /* as tcs_tx_done: drop the trigger and the mode, CMD_ENABLE = 0, IRQ_CLEAR for the bit of TCS1 only if it is set */
    ok = BcmWrV(s, BCM_T1 + BCM_T_CTRL, BCM_CTRL_EN) && BcmWrV(s, BCM_T1 + BCM_T_CTRL, 0u) && BcmWrV(s, BCM_T1 + BCM_T_CMDEN, 0u);
    if (!ok) return BCM_TX_DEAD;
    if (s->P.Live != 0) {
        if (!BcmRd(s, BCM_W_RSC, BCM_R_IRQ_ST, &irq)) return BCM_TX_DEAD;
        /* 3.0.0.39: with the bypass the bit of TCS1 is always cleared (W1C; the same sequence after which CMD_STATUS of TCS0 read 0 in boot C) */
        if (((irq & BCM_IRQ_BIT) != 0 || s->Y.By != 0) && !BcmWr(s, BCM_W_RSC, BCM_R_IRQ_CLR, BCM_IRQ_BIT)) return BCM_TX_DEAD;
    }
    return BCM_TX_OK;
}

/* 3.0.0.36: DEAD (a trigger without an end, IO) => X.Dead = 1 for good: the latch ErrT may be lifted for a while (way back, retreat V4),
 * X.Dead may not. So a time-out during a way back no longer hides behind the old latch. */
static int BcmTx(BCM_ST *s, const unsigned int *Idx, const unsigned int *Data, unsigned int N)
{
    int r;
    s->Z.Held = 0;                                            /* 3.0.0.40: between votes -- a stop by a person; TCS1 is always clean here */
    if (s->P.Live != 0 && s->Z.Stop != 0 && s->Z.Stop(s->Io.Ctx) != 0) {
        s->Z.Held = 1;
        s->Z.HeldN++;
        return BCM_TX_NOWR;
    }
    r = BcmTx0(s, Idx, Data, N);
    if (r == BCM_TX_DEAD) s->X.Dead = 1;
    return r;
}

/* Level Lvl: the VCD groups one by one. An error in group g => groups 0..g-1 go back to Lkg (if TCS1 is alive), latch ErrT.
 * 1 => all groups were accepted. In dry (Live 0) -- plan only. */
static int BcmApply(BCM_ST *s, unsigned int Lvl)
{
    unsigned int idx[BCM_N] = { 0 }, dat[BCM_N] = { 0 }, gs[BCM_N] = { 0 }, gn[BCM_N] = { 0 }, ng = 0, i, g, n, k, r = BCM_TX_OK, done;

    if (s->P.ErrT != 0 || s->P.ErrAll != 0) return 0;
    if (s->P.PlanOk == 0 || s->X.MergeOk == 0 || Lvl >= BCM_LVL_N) {
        BcmErr(s, &s->P.ErrT, BCM_E_LVL, BCM_W_RSC, 0);
        return 0;
    }
    s->P.ApplyN++;
    for (i = 0; i < BCM_N; i++) {                             /* limits of the groups by Order/Commit */
        if (i == 0 || s->P.Commit[s->P.Order[i - 1u]] != 0) { gs[ng] = i; gn[ng] = 0; ng++; }
        gn[ng - 1u]++;
    }
    for (g = 0; g < ng; g++) {
        n = gn[g];
        if (s->Y.AcvSkip != 0 && gBcmMask[s->P.Order[gs[g]]] != 0) continue;      /* 3.0.0.39: ACV is alone in its group (BcmPlan) */
        for (i = 0; i < n; i++) {
            idx[i] = s->P.Order[gs[g] + i];
            dat[i] = s->X.MWord[Lvl][idx[i]];                 /* 3.0.0.36 V1: the merged word */
        }
        r = (unsigned int)BcmTx(s, idx, dat, n);
        if (r != BCM_TX_OK) break;
    }
    if (r == BCM_TX_OK) {
        if (s->P.Live != 0) {
            for (k = 0; k < BCM_N; k++) s->P.Lkg[k] = s->X.MWord[Lvl][k];
            s->P.LkgKnown = 1;
            s->P.Hw = Lvl;
        }
        return 1;
    }
    if (s->Z.Held != 0) return 0;                             /* 3.0.0.40: a stop: no way back, no error; the accepted votes stay */
    s->P.TxFail++;
    if (s->P.ErrT == 0) BcmErr(s, &s->P.ErrT, BCM_E_LVL, BCM_W_RSC, 0);
    if (r == BCM_TX_DEAD || s->P.ErrAll != 0) return 0;      /* TCS1 is not available: no way back */
    /* way back: groups 0..g-1 have already taken the new words => return to Lkg (the latch ErrT is bypassed only here) */
    done = g;
    for (g = 0; g < done; g++) {
        unsigned int keep = s->P.ErrT, same = 1;
        n = gn[g];
        for (i = 0; i < n; i++) {
            idx[i] = s->P.Order[gs[g] + i];
            dat[i] = s->P.Lkg[idx[i]];
            if (dat[i] != s->X.MWord[Lvl][idx[i]]) same = 0;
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

/* ---------------- 3.0.0.36: V4 retreat, V3 resume, V1/V2/V6 arming gates ---------------- */
/* V4: ONE attempt in the life of the state to lower the vote to the merged floor after kill / Stop / FailSafe. Does not write if: dry, X.Dead, ErrAll,
 * no transaction of ours yet (TxN = 0), already floor without errors. The latch ErrT is bypassed only for the attempt and then restored.
 * The transaction is the same BcmTx (gates idle/WAITC/IRQ_EN, readback of every write, way back to Lkg). 1 => floor is set. */
static int BcmRetreat(BCM_ST *s)
{
    unsigned int keep;
    int r;

    if (s->P.Live == 0 || s->X.RetreatN != 0 || s->P.ErrAll != 0 || s->X.Dead != 0 || s->P.PlanOk == 0) return 0;
    if (s->P.TxN == 0) return 1;                              /* nothing was written => the vote of UEFI is as it was */
    if (s->P.Hw == BCM_LVL_FLOOR && s->P.ErrT == 0) return 1;
    s->X.RetreatN = 1;
    keep = s->P.ErrT;
    s->P.ErrT = 0;
    r = BcmApply(s, BCM_LVL_FLOOR);
    if (r) s->X.RetreatOk = 1;
    else s->X.RetreatErr = (s->P.ErrT != 0) ? s->P.ErrT : 0xFFu;
    if (keep != 0) s->P.ErrT = keep;                          /* the reason of the kill stays in the log */
    return r;
}

/* V3: SysN (counter of 0x27/0x28 in BCM_GLB) changed and we are not in sleep now => after sleep the WAKE set may have rewritten the vote: Hw = NONE,
 * the next tick writes the level again (the same path BcmApply). No hardware access. 1 => marked. */
static int BcmResume(BCM_ST *s, unsigned int SysN, unsigned int Sys)
{
    if (Sys != 0 || SysN == s->X.SysSeen) return 0;
    s->X.SysSeen = SysN;
    if (s->P.Live == 0) return 0;
    s->X.ResumeN++;
    s->P.Hw = BCM_HW_NONE;
    return 1;
}

/* Arming gates from the data of dry (only reads the structure). NoCurOk = 1 -- a decision of a person (BcmNoCurOk):
 * there are no votes of UEFI for MC0/ACV in the ACTIVE TCS and floor is safe by itself; it does not bypass SH4/SH0. Returns BCM_G_*. */
static unsigned int BcmArmGate(const BCM_ST *d, unsigned int NoCurOk)
{
    unsigned int k;

    if (d->P.DbOk == 0 || d->P.RscOk == 0 || d->P.PlanOk == 0 || d->X.MergeOk == 0) return BCM_G_T1BUSY;
    if (d->X.CurBad != 0) return BCM_G_CURBAD;
    if ((d->P.T1Pre[0] & 1u) == 0 || d->P.T1Pre[1] != 0 || d->P.T1Pre[2] != 0 || (d->P.T1Pre[5] & BCM_IRQ_BIT) != 0) return BCM_G_T1BUSY;
    if ((d->P.T1Pre[4] & BCM_IRQ_BIT) == 0) return BCM_G_NOIRQ;
    if (d->P.T1Pre[3] != 0) return BCM_G_WAITC;
    for (k = 0; k < BCM_N; k++) {                             /* 3.0.0.38 H3: all four; disabled commands and SLEEP/WAKE do not count */
        if (d->X.CurAct[k] != 0) continue;
        if (NoCurOk != 1u || (k != BCM_I_MC0 && k != BCM_I_ACV)) return BCM_G_NOCUR;
    }
    for (k = 0; k < BCM_N; k++) {
        unsigned int py = (d->P.Y[BCM_LVL_PERF][k] > 0x3FFFu) ? 0x3FFFu : d->P.Y[BCM_LVL_PERF][k];
        unsigned int px = (d->P.X[BCM_LVL_PERF][k] > 0x3FFFu) ? 0x3FFFu : d->P.X[BCM_LVL_PERF][k];
        if (gBcmMask[k] != 0) continue;
        if (d->X.CurMaxY[k] > py || d->X.CurMaxX[k] > px) return BCM_G_HIGH;
    }
    return BCM_G_OK;
}

/* 3.0.0.39: bypass of gates 2 and 4. BcmArmGate did not change: it gets a COPY of the state (*t) with exactly two facts filled in --
 * IRQ_ENABLE b1 (variant B does not need it) and CurAct (a saturated vote / a skipped ACV does not need it). CURBAD, T1BUSY, WAITC, HIGH
 * and all the rest are counted by the same code. The bypass of NOCUR works only if the PERF words are really saturated and an invisible ACV is really skipped. */
static unsigned int BcmArmGateBy(const BCM_ST *d, unsigned int NoCurOk, BCM_ST *t)
{
    unsigned int r = BcmArmGate(d, NoCurOk), k;

    if (d->Y.By != 1u || (r != BCM_G_NOIRQ && r != BCM_G_NOCUR)) return r;
    *t = *d;
    t->P.T1Pre[4] |= BCM_IRQ_BIT;
    for (k = 0; k < BCM_N; k++) {
        if (gBcmMask[k] == 0 && (d->X.MWord[BCM_LVL_PERF][k] & 0x2FFFFFFFu) != 0x2FFFFFFFu) return r;
        if (gBcmMask[k] != 0 && d->Y.SeenAct[k] == 0 && d->Y.AcvSkip == 0) return r;
        if (t->X.CurAct[k] == 0) t->X.CurAct[k] = 1u;
    }
    return BcmArmGate(t, NoCurOk);
}

/* ---------------- thermal cap (as TsCap, peptscap.h) ---------------- */
typedef struct BCM_CAP {
    int          T1, T2, Hyst;           /* °C*10 */
    unsigned int MinS, BadRun;
    unsigned int Lvl;                    /* 0 no cap, 1 (>= T1), 2 (>= T2) */
    unsigned int Fault, Good, Bad, Ticks, FaultN;
    int          Tlast;
} BCM_CAP;

static unsigned int BcmCfgOne(unsigned int Have, unsigned int V, unsigned int Lo, unsigned int Hi, unsigned int Def)
{
    return (Have != 0 && V >= Lo && V <= Hi) ? V : Def;
}

/* Limits as TsCap: T1/T2 600..900, T2 >= T1 + 2 C, Hyst 20..150, MinS 5..300. Outside => the defaults 750/800/50/10. */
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

/* Once per tick. Valid = 0 => a bad tick. Returns the CEILING of the BCM level (BCM_LVL_*). */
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
        if (want > c->Lvl) c->Lvl = want;                     /* up -- at once (in Fault too) */
        if (c->Fault != 0) {
            if (++c->Good >= c->MinS) { c->Fault = 0; c->Lvl = 2u; c->Good = 0; }   /* leaving Fault -- always to level 2 */
        } else if (want < c->Lvl && T <= ((c->Lvl == 2u) ? c->T2 : c->T1) - c->Hyst) {
            if (++c->Good >= c->MinS) { c->Lvl--; c->Good = 0; }       /* down -- one at a time, after MinS in a row */
        } else {
            c->Good = 0;
        }
    }
    if (c->Fault != 0 || c->Lvl >= 2u) return BCM_LVL_FLOOR;
    if (c->Lvl == 1u) return BCM_LVL_NORMAL;
    return BCM_LVL_PERF;
}

/* Wanted level of mode 2: fixed (0/1; 2 only with PerfTop), display off => floor, ceiling of the cap. */
static unsigned int BcmTarget(unsigned int FixLvl, unsigned int PerfTop, unsigned int Epoch, unsigned int Ceil)
{
    unsigned int l = (FixLvl >= BCM_LVL_N) ? BCM_LVL_NORMAL : FixLvl;
    if (l == BCM_LVL_PERF && PerfTop != 1u) l = BCM_LVL_NORMAL;
    if (Epoch != 0) l = BCM_LVL_FLOOR;
    if (l > Ceil) l = Ceil;
    return l;
}

#endif /* PEPBCM_H */
