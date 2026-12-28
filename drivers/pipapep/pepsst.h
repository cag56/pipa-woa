// SPDX-License-Identifier: MIT
/*
 * pepsst.h -- the pure logic of the sleep modules M1 "SlpStats" and M2 "SlpQuiet" of pipapep 3.0.0.34;
 * our own notes).
 *
 * No dependency on the kernel or the WDK (like pepslp0.h): only fields of the structures passed in. The hardware is reached ONLY through
 * the read callback SST_RD, and only at offsets of the whitelist SstWlOk (checked here, before the callback). There is no write at all:
 * this file has no type or callback for writing.
 *
 * M1 SlpStats (Parameters\SlpStats = 1): rpmh sleep stats of the AOP (reads only):
 *   base     0x0C3F0000, size 0x400     -- Linux sm8250.dtsi:5081-5083  sram@c3f0000 { compatible = "qcom,rpmh-stats";
 *                                          reg = <0 0x0c3f0000 0 0x400>; }
 *   records  +0x48, 3 of 0x20 each      -- Linux drivers/soc/qcom/qcom_stats.c:255-261 (rpmh_data: stats_offset 0x48,
 *                                          num_records 3, appended_stats_avail false) and :62-68 (struct sleep_stats:
 *                                          u32 stat_type, u32 count, u64 last_entered_at, u64 last_exited_at, u64 accumulated)
 *   names    "aosd", "cxsd", "ddr"      -- qcom_stats.c:155-158 (type = 4 ASCII bytes, little-endian)
 *   +0x04    offset_addr rpm-stats      -- Android pipa DT (Mu-Silicium pipa.dts:31618-31622): qcom,rpm-stats
 *                                          reg = <0xc300000 0x1000 0xc3f0004 0x04>, num-records 3
 *   +0x1C    offset_addr ddr-stats      -- pipa.dts:31625-31628: qcom,ddr-stats reg = <0xc300000 0x1000 0xc3f001c 0x04>
 *   Agreement of the two sources: 0x0C300000 + [+0x04] must be = 0x0C3F0048, that is [+0x04] == 0x000F0048 (Sst_Agree = 1).
 *   We do NOT follow the offsets +0x04/+0x1C (msgram 0x0C300000 is not mapped) -- log only.
 *   The time in the records is in ticks of the arch timer, 19.2 MHz (qcom_stats.c:83 arch_timer_read_counter).
 *
 * M2 SlpQuiet (Parameters\SlpQuiet = 1): in a low-power epoch (0x18 TRUE) and only while no control module is active
 *   (SlqBusy == 0) -- the tick of pipapep is 30 s instead of 1 s and without PepFlush (no periodic write to the registry).
 *
 * Both switches: only the value 1 turns them on; absent / 0 / other => the module is off and in pipapep.c no new line runs except
 * the reading of the two values in PepReadParameters (every call is under "if (gSlg.On"). The INF does not set them.
 */
#ifndef PEPSST_H
#define PEPSST_H

#define SST_PHYS        0x0C3F0000u      /* sm8250.dtsi:5083 */
#define SST_MAP_BYTES   0x400u           /* sm8250.dtsi:5083 (size of reg) */
#define SST_REC_OFF     0x48u            /* qcom_stats.c:256 */
#define SST_REC_N       3u               /* qcom_stats.c:257 */
#define SST_REC_BYTES   0x20u            /* sizeof(struct sleep_stats), qcom_stats.c:62-68 */
#define SST_REC_END     (SST_REC_OFF + SST_REC_N * SST_REC_BYTES)   /* 0xA8 */
#define SST_OFF_RPM     0x04u            /* pipa.dts:31620 */
#define SST_OFF_DDR     0x1Cu            /* pipa.dts:31627 */
#define SST_MSGRAM      0x0C300000u      /* pipa.dts:31620 phys_addr_base (NOT mapped) */
#define SST_AGREE_VAL   (SST_PHYS + SST_REC_OFF - SST_MSGRAM)       /* 0x000F0048 */
#define SST_HZ          19200000u        /* arch timer SM8250 */

#define SLQ_TICK_MS     30000u           /* M2: tick in standby */

/* SstWhat: what to read at this tick */
#define SST_A_NONE      0u
#define SST_A_BASE      1u               /* first snapshot of the boot (after a delay) */
#define SST_A_IN        2u               /* first tick after 0x18 TRUE */
#define SST_A_OUT       3u               /* first tick after 0x18 FALSE */
#define SST_A_LAST      4u               /* from time to time outside an epoch */

/* bits of SlqBusy (M2: any of them => the ordinary tick of 1 s and flush) */
#define SLQ_B_E2        0x0001u
#define SLQ_B_FAILSAFE  0x0002u          /* fail-safe is still rewriting safe indexes (gRestoreRetry) */
#define SLQ_B_EPSS      0x0004u
#define SLQ_B_TSCAP     0x0008u
#define SLQ_B_RPMH      0x0010u
#define SLQ_B_ADSP      0x0020u
#define SLQ_B_BCMWR     0x0040u
#define SLQ_B_SE6KEEP   0x0080u
#define SLQ_B_HWWAIT    0x0100u
#define SLQ_B_EARLYFL   0x0200u
#define SLQ_B_SE6DUR    0x0400u
#define SLQ_B_SYS       0x1000u
#define SLQ_B_CLEAN     0x2000u
#define SLQ_B_NOEPOCH   0x4000u
#define SLQ_B_FLUSHNOW  0x8000u          /* the event waits for a flush (gFlushNow) */

typedef unsigned int       sst_u;
typedef unsigned long long sst_q;
typedef long               sst_l;        /* LONG in the driver (Interlocked) */

#ifndef SST_XCHG
#define SST_XCHG(p, v)     ((*(p)) = (v))
#define SST_INC(p)         (++(*(p)))
#endif

typedef int (*SST_RD)(void *Ctx, sst_u Off, sst_u *Val);

typedef struct _SST_REC {                /* = struct sleep_stats (qcom_stats.c:62-68) */
    sst_u Type;
    sst_u Count;
    sst_q LastEn;
    sst_q LastEx;
    sst_q Acc;
} SST_REC;

typedef struct _SST_SNAP {               /* REG_BINARY Sst_Base/Sst_In/Sst_Out/Sst_Last: 128 bytes */
    sst_u   Ok;                          /* 1 -- all reads succeeded */
    sst_u   Valid;                       /* 1 -- the three types are printable ASCII (aosd/cxsd/ddr) */
    sst_u   Off04;                       /* [+0x04] */
    sst_u   Off1C;                       /* [+0x1C] */
    sst_q   Qpc;                         /* KeQueryPerformanceCounter at the moment of the snapshot */
    sst_q   QpcHz;
    SST_REC Rec[SST_REC_N];
} SST_SNAP;

typedef struct _SST_DELTA {              /* REG_BINARY Sst_D (last epoch) and Sst_Sum (sum over all epochs) */
    sst_u Count[SST_REC_N];
    sst_u Bad;                           /* number of records whose counter/time went back */
    sst_q Acc[SST_REC_N];                /* ticks of 19.2 MHz */
} SST_DELTA;

/* State shared with the kernel notifications (0x18, 0x27, 0x28): only Interlocked, no MMIO and no registry. */
typedef struct _SLG {
    sst_u          On;                   /* SstOn || SlqOn; only PepReadParameters */
    sst_u          SstOn, SlqOn;
    sst_u          SstRaw, SlqRaw;       /* as read (0xFFFFFFFF -- absent) */
    volatile sst_l Epoch, EpochN, Sys, SysN;
    volatile sst_l WantIn, WantOut;
} SLG;

static void SlgInit(SLG *G, sst_u SstRaw, sst_u SlqRaw)
{
    G->SstRaw = SstRaw;
    G->SlqRaw = SlqRaw;
    G->SstOn = (SstRaw == 1u) ? 1u : 0u;
    G->SlqOn = (SlqRaw == 1u) ? 1u : 0u;
    G->On = (G->SstOn || G->SlqOn) ? 1u : 0u;
}

/* 0x18 LOW_POWER_EPOCH: Raw -- the first byte of Data. */
static void SlgEpoch(SLG *G, sst_u Raw)
{
    if (!G->On) return;
    SST_INC(&G->EpochN);
    if (Raw != 0) {
        SST_XCHG(&G->Epoch, 1);
        SST_XCHG(&G->WantIn, 1);
    } else {
        SST_XCHG(&G->Epoch, 0);
        SST_XCHG(&G->WantOut, 1);
    }
}

/* 0x27 (Enter != 0) / 0x28 (Enter == 0) */
static void SlgSys(SLG *G, sst_u Enter)
{
    if (!G->On) return;
    SST_INC(&G->SysN);
    SST_XCHG(&G->Sys, Enter ? 1 : 0);
}

/* Whitelist of offsets (from SST_PHYS): +0x04, +0x1C and [+0x48, +0xA8), aligned to 4. Nothing else. */
static int SstWlOk(sst_u Off)
{
    if ((Off & 3u) != 0) return 0;
    if (Off == SST_OFF_RPM || Off == SST_OFF_DDR) return 1;
    return (Off >= SST_REC_OFF && Off < SST_REC_END) ? 1 : 0;
}

static int SstRd32(SST_RD Rd, void *Ctx, sst_u Off, sst_u *Val)
{
    *Val = 0;
    if (Rd == 0 || !SstWlOk(Off) || Off >= SST_MAP_BYTES) return 0;
    return Rd(Ctx, Off, Val);
}

static int SstPrint(sst_u T)
{
    sst_u i, c, z = 0;
    for (i = 0; i < 4; i++) {
        c = (T >> (8 * i)) & 0xFFu;
        if (c == 0 || c == ' ') { z = 1; continue; }        /* tail "ddr\0" / "ddr " */
        if (z || c < 0x21 || c > 0x7E) return 0;            /* a character after the zero / not printable */
    }
    return (T & 0xFFu) != 0;
}

/* Snapshot: 2 + 24 reads of 32 bits, only through SstRd32 (whitelist). Returns S->Ok. */
static sst_u SstRead(SST_SNAP *S, SST_RD Rd, void *Ctx, sst_q Qpc, sst_q QpcHz)
{
    sst_u i, k, w[SST_REC_BYTES / 4], ok = 1, valid = 1;

    S->Qpc = Qpc;
    S->QpcHz = QpcHz;
    if (!SstRd32(Rd, Ctx, SST_OFF_RPM, &S->Off04)) ok = 0;
    if (!SstRd32(Rd, Ctx, SST_OFF_DDR, &S->Off1C)) ok = 0;
    for (i = 0; i < SST_REC_N; i++) {
        for (k = 0; k < SST_REC_BYTES / 4; k++) {
            if (!SstRd32(Rd, Ctx, SST_REC_OFF + i * SST_REC_BYTES + 4u * k, &w[k])) ok = 0;
        }
        S->Rec[i].Type = w[0];
        S->Rec[i].Count = w[1];
        S->Rec[i].LastEn = ((sst_q)w[3] << 32) | w[2];
        S->Rec[i].LastEx = ((sst_q)w[5] << 32) | w[4];
        S->Rec[i].Acc = ((sst_q)w[7] << 32) | w[6];
        if (!SstPrint(w[0])) valid = 0;
    }
    S->Ok = ok;
    S->Valid = ok ? valid : 0;
    return ok;
}

/* Out - In for every record; the result is added to Sum (if Sum != 0). */
static void SstDelta(const SST_SNAP *In, const SST_SNAP *Out, SST_DELTA *D, SST_DELTA *Sum)
{
    sst_u i;

    D->Bad = 0;
    for (i = 0; i < SST_REC_N; i++) {
        D->Count[i] = Out->Rec[i].Count - In->Rec[i].Count;          /* u32 with overflow */
        if (Out->Rec[i].Acc >= In->Rec[i].Acc && Out->Rec[i].Type == In->Rec[i].Type) {
            D->Acc[i] = Out->Rec[i].Acc - In->Rec[i].Acc;
        } else {
            D->Acc[i] = 0;
            D->Bad++;
        }
        if (Sum != 0) {
            Sum->Count[i] += D->Count[i];
            Sum->Acc[i] += D->Acc[i];
        }
    }
    if (Sum != 0) Sum->Bad += D->Bad;
}

/* Decision of the M1 tick (reads only; the caller has already checked kill/clean/NoMmio/Sys). */
static sst_u SstWhat(sst_u BaseDone, sst_u DelayOk, sst_u Epoch, sst_u WantIn, sst_u WantOut, sst_u TicksSinceLast,
                     sst_u LastEvery)
{
    if (!BaseDone) return DelayOk ? SST_A_BASE : SST_A_NONE;
    if (WantOut && !Epoch) return SST_A_OUT;                        /* first close the previous epoch */
    if (WantIn && Epoch) return SST_A_IN;
    if (!Epoch && LastEvery != 0 && TicksSinceLast >= LastEvery) return SST_A_LAST;
    return SST_A_NONE;
}

/* 3.0.0.35: Sst_Pend is removed ONLY after the first good pair IN/OUT (so the read inside the epoch passed without a crash too).
 * Act -- the action of this tick, InOk -- the IN snapshot of this epoch succeeded, OutOk -- the OUT snapshot has just succeeded. Otherwise the marker stays. */
static int SstPendClearOk(sst_u PendNow, sst_u Act, sst_u InOk, sst_u OutOk)
{
    return (PendNow && Act == SST_A_OUT && InOk && OutOk) ? 1 : 0;
}

/* M2: a quiet page only when the module is on, in an epoch and without any "busy" bit. Returns the period of the next tick, ms. */
static sst_u SlqPeriod(sst_u SlqOn, sst_u Busy, sst_u NormalMs)
{
    return (SlqOn && Busy == 0) ? SLQ_TICK_MS : NormalMs;
}

#endif /* PEPSST_H */
