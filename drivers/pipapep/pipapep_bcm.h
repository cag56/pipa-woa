// SPDX-License-Identifier: MIT
/*
 * pipapep_bcm.h -- 3.0.0.33, module "DDR/BCM". Included ONCE in pipapep.c
 * after pipapep_adsp.h. The pure logic is pepbcm.h (host tests test/bcmsim.c). No new threads/timers/DDI: everything runs in the timer
 * of pipapep (1 s, PASSIVE). Kernel notifications (0x18, 0x27, 0x28) only set flags in gBcm (Interlocked), no MMIO.
 *
 *   Services\pipapep\Parameters (read ONLY in DriverEntry; the INF sets none of them):
 *     BcmMode     absent / 0 / anything but 1 and 2 => gBcm.On = 0: no line of the module runs (=> behaviour of 3.0.0.32).
 *                 1 -- once per boot (not before BCM_DELAY_MS): cmd-db (SH4/SH0/MC0/ACV: addresses, unit/width/vcd), RSC DRV_ID/CFG,
 *                      state of TCS1, "current votes" (addresses of the BCMs in the commands of TCS0..8), plan of the words of three levels. ONLY READS.
 *                 2 -- as 1, then writes the votes to TCS1, but ONLY if BcmWriteOk = 1 too (double lock);
 *                      without BcmWriteOk = 1 -- only 1 (Bcm_Why = NOWR).
 *     BcmWriteOk  1 -- permission to write (together with BcmMode 2). Anything else => no writes.
 *     BcmFixLvl   0 floor 1017 / 1 normal 2092 (default) / 2 perf 2736 (only with BcmPerfTop = 1).
 *     BcmPerfTop  1 -- allow the level 2736 MHz (LPDDR5 on pipa is not confirmed: default 0).
 *     BcmT1 / BcmT2 / BcmHyst / BcmMinS  -- TSENS cap (C*10; default 750 / 800 / 50 / 10 ticks).
 *     Bcm_AutoKill (written by the driver) -- 1 => the module does nothing until a person sets 0.
 *     BcmNoCurOk  3.0.0.36: 1 -- allow arming when dry did NOT find votes of UEFI for MC0/ACV (a decision of a person).
 *                 3.0.0.38: enabled votes of all four BCMs in the ACTIVE TCS are needed; this value does not bypass SH4/SH0.
 *                 Anything else => without those votes Bcm_Why = GATE (Bcm_Gate = 4). BcmMode 0 turns everything off.
 *     BcmBypass24 3.0.0.39: exactly 1 -- bypass of gates 2 (NOIRQ) and 4 (NOCUR), see pepbcm.h. Absent / 0 / anything
 *                 else => 3.0.0.38. Turns nothing on by itself: BcmMode 2, BcmWriteOk 1 and the other gates are needed as before. With the bypass the level is only
 *                 saturated (BcmFixLvl / BcmPerfTop / 0x18 have no effect), the first vote only when the TSENS cap allows perf; the cap 75/80 C is the same.
 *   3.0.0.40: BcmMode 2 + BcmWriteOk 1 alone write NOTHING any more. After a clean dry and the gates the driver makes a volatile key
 *     Parameters\BcmBoot with a random number Ask (REG_QWORD) and waits (Why 20). It writes only after Confirm = Ask in the same key: exactly once per boot,
 *     fresh (5 s), tablet cold (BcmColdT, default 430 = 43 C, at most 600; 3.0.0.42: and the median of the last three ticks <= 70 C). The key does not live to the next start; there is no permission on the disk.
 *     BcmStopNow  anything but "absent" / 0 => from the next vote (<= 1 s) no write until the end of the boot; read at every tick and before every transaction.
 *                 It does not take back votes the AOP has accepted and it also stops the thermal lowering => then shutdown /s /t 0.
 *   3.0.0.36 (V1-V7): Bcm_Gate (BCM_G_*), Bcm_V17D (BCM_X dry), Bcm_V17L (BCM_X live). V4: after kill / Stop / FailSafe --
 *   one attempt at floor from the tick (BcmRetreatTick), only outside sleep and without gClean/gNoMmio; D0Exit and 0x27 are only a latch, as before.
 *   Bcm_Pend=1 (with ZwFlushKey) BEFORE the first MMIO (dry) and BEFORE the first write; mode 1 (3.0.0.38): removed right after the reads
 *   (failed -- again after BCM_CONFIRM_MS); mode 2: BCM_CONFIRM_MS after dry if not armed, /
 *   BCM_PEND_WR_MS after arming without errors. A start with Bcm_Pend != 0 => Bcm_AutoKill=1 (the boot with the module crashed).
 *   3.0.0.43: a clean shutdown removes the marker too (IRP_MJ_SHUTDOWN, BcmShutdown), even before 600 s; a crash, hang or power loss does not.
 *   3.0.0.45: before the first write after sleep the marker is set again and removed after an accepted floor (BcmPendDone, BcmSleepTick).
 *   3.0.0.43, all off by default; without these values the hardware writes and the log = 3.0.0.42:
 *     BcmDaily    exactly 1 -- mode without the question at every start. Works ONLY together with BcmMode 2, BcmWriteOk 1, BcmBypass24 1, BcmCableOk 1 and BcmDailyOk =
 *                 byte for byte the Bcm_DaySig of this start (version, limits of the cap, the whole dry). A previous daily start without a clean shutdown (Bcm_Day) =>
 *                 this start asks, as .42; BCM_DAY_BADMAX of them => always asks until a person sets Bcm_DayBad 0. Bcm_AutoKill -- as before.
 *     BcmCableOk  exactly 1 -- the user allowed DDR with a cable. The driver does NOT see the cable. In the daily
 *                 mode nobody watches it, so there is no daily mode without this permission.
 *     Sleep (3.0.0.44, mode 2, always): any sign of sleep with a live vote (display off 0x18; 0x27/0x28; the tick was silent longer than BCM_GAP_MS)
 *                 => the vote goes to floor at once and does not rise again in this start. Without it the module would be silent for good after 0x27
 *                 (gNoMmio is not cleared until shutdown) and the level would stay without thermal lowering.
 *     BcmOffLvl   3.0.0.44, for measurements only, no effect in the daily mode: display off does not count as sleep: 1 -- not above 2092 MHz, 2 -- 1017 MHz,
 *                 display on => 2736 at the next tick. 0x27 and a silent tick -- as above. Other or absent => 0. Read once at start.
 *     BcmWakeUp   3.0.0.45, exactly 1 (default absent => .44 unchanged), mode 2, read once at start: after sleep the vote returns in the SAME start by itself from floor
 *                 to the approved level (cap, BcmLvlMax, BcmOffLvl apply). Conditions -- BcmUpTick.
 *     BcmFloorStop 3.0.0.45, exactly 1 (default absent => unchanged), mode 2, read at every tick together with BcmStopNow: with a live vote -- ONE attempt to lower it
 *                 to floor (1017 MHz), after sleep too, then the same latch as BcmStopNow. Whether it worked -- Bcm_FlrRc. Failed or not 1 => exactly
 *                 BcmStopNow. Cannot be undone. BcmStopNow is stronger: then there are no writes at all. BcmFlrTick.
 *     BcmLvlMax   exactly 1 -- not above 2092 MHz; 2 (3.0.0.46) -- not above 1017 MHz (floor); read at every tick (with BcmStopNow). The first vote is
 *                 saturated all the same. Only downwards. Removed or any other number => no limit, 2736 again (the cap works). Could not be read => as it was.
 *
 * !!! WRITING (BcmMode 2 + BcmWriteOk 1) changes the memory clock: check it on your own tablet first. It is locked twice. !!!
 *
 * To turn it off: reg add HKLM\SYSTEM\CurrentControlSet\Services\pipapep\Parameters /v BcmMode /t REG_DWORD /d 0 /f (and BcmWriteOk 0).
 * Writes go ONLY to TCS1 of APPS RSC DRV2 (0x18220FA0..) and to the DRV IRQ_CLEAR with the value 0x2 (bit of TCS1); TCS0/2..8, PMIC, SPMI -- never.
 */
#ifndef PIPAPEP_BCM_H
#define PIPAPEP_BCM_H

#define BCM_DELAY_MS     120000UL        /* dry -- not earlier than this, from DriverEntry */
#define BCM_CONFIRM_MS   60000UL         /* after dry => Bcm_Pend = 0 (mode 2 without arming; mode 1 -- repeats a failed removal) */
#define BCM_PEND_WR_MS   600000UL        /* after arming without errors (mode 2) => Bcm_Pend = 0 */
#define BCM_DOWN_TICKS   3UL             /* down (not thermal) -- only after 3 ticks in a row with a lower target */
#define BCM_STALE_100NS  (3LL * 10000000LL)   /* TSENS older than 3 s => a bad tick */
#define BCM_TAG          'mcBP'
#define BCM_FS_POWER     (FS_D0EXIT | FS_SYSSTATE | FS_UNLOAD | FS_SPIN)
#define BCM_MEM_TS       1u              /* mem-thermal: tsens1 #3 (sm8250.dtsi:6929-6932) */
#define BCM_MEM_SENSOR   3u

#define BCM_W_OFF        1UL
#define BCM_W_KILL       2UL
#define BCM_W_WAIT       3UL
#define BCM_W_PEND       5UL             /* Bcm_Pend was not written */
#define BCM_W_DRY        6UL             /* dry done and CLEAN (BcmDryClean; the final state of mode 1); 3.0.0.37: not clean => DIRTY */
#define BCM_W_ONE        7UL             /* RpmhMode / EpssMode is active */
#define BCM_W_NOWR       8UL             /* mode 2 without BcmWriteOk = 1 */
#define BCM_W_DIRTY      9UL             /* dry not clean: no writes (3.0.0.37: in mode 1 too; the reason -- Bcm_Dry.ErrT/ErrAt/ErrVal) */
#define BCM_W_MAP        11UL
#define BCM_W_LIVE       12UL            /* armed, votes are being written */
#define BCM_W_SYS        13UL            /* 0x27 without 0x28: waiting (3.0.0.38: before dry too) */
#define BCM_W_ERR        15UL            /* error latch => AutoKill */
#define BCM_W_STOP       17UL            /* D0Exit / FailSafe */
#define BCM_W_GATE       18UL            /* 3.0.0.36: arming gates from dry (Bcm_Gate = BCM_G_*): no writes */
#define BCM_W_HOT        19UL            /* 3.0.0.39, bypass only: the TSENS cap does not allow perf yet => waiting, the vote of UEFI was not touched */
#define BCM_W_ASK        20UL            /* 3.0.0.40: mode 2 is ready to write and waits for the confirmation of THIS boot (Parameters\BcmBoot) */
#define BCM_W_STOPNOW    21UL            /* 3.0.0.40: BcmStopNow: no write until the end of the boot */
#define BCM_W_DAYWAIT    23UL            /* 3.0.0.43: daily mode approved, waiting for: window of the sensors, ceiling of the cap, sleep, another RSC module */
#define BCM_W_SLEPT      24UL            /* 3.0.0.44: there was a sign of sleep: the vote was lowered to floor (Bcm_Slept) and does not rise in this start */
#define BCM_W_NOCONF     22UL            /* 3.0.0.40: the question was not asked or the confirmation was refused (Bcm_AskRc): no writes in this boot */

/* 3.0.0.40: confirmation for one boot */
#define BCM_GAP_MS       10000UL         /* 3.0.0.44: more than this between two ticks (usually 1 s) => we take it for sleep */
#define BCM_MISS_TICKS   10UL            /* 3.0.0.44: this many ticks in a row after 0x27 => the system runs, 0x28 was missed */
#define BCM_MISS_MS      2000UL          /* ... with this largest gap between them */
#define BCM_UP_TICKS     10UL            /* 3.0.0.45: this many valid ticks in a row without signs of sleep before the return */
#define BCM_UP_MS        30000UL         /* ... and not more often than this */
/* Bcm_UpRc: 0 -- may return; other -- only floor until a restart */
#define BCM_UP_GAP       1UL             /* the tick was silent longer than BCM_GAP_MS */
#define BCM_UP_MISS      2UL             /* 0x28 was missed */
#define BCM_UP_ERR       3UL             /* error of the module, or the RSC could not be read */
#define BCM_UP_DIFF      4UL             /* RSC or plan are not those of the arming */
/* 3.0.0.45: BcmFloorStop ("lower, then stop"). Bcm_FlrRc: 0 -- not asked, or still running */
#define BCM_FLR_MS       5000UL          /* no retries after this: the last attempt, then stop */
#define BCM_FR_OK        1UL             /* floor accepted, no write any more */
#define BCM_FR_ERR       2UL             /* the vote was not lowered (registry, TCS gate, error): the level is in Bcm_Hw */
#define BCM_FR_LATE      3UL             /* as 2, but after BCM_FLR_MS (sleep) */
#define BCM_FR_NOLIVE    4UL             /* there was no vote: simply stop */
#define BCM_FRESH_MS     5000UL          /* the confirmation must appear between two looks not more than 5 s apart */
#define BCM_COLD_N       10u             /* window of "cold": the lowest Bcm_Tmax of 10 ticks */
#define BCM_COLD_T       430u            /* C*10, default; BcmColdT 300..600 (3.0.0.45; was 300..500), outside => default */
#define BCM_COLD_NOW     700             /* C*10: and not above it now; 3.0.0.42: median of the 3 last valid ticks (was 600 on one tick) */
#define BCM_A_NONE       0UL
#define BCM_A_WAIT       1UL             /* the question is published */
#define BCM_A_USED       2UL             /* confirmation accepted (once per boot) */
#define BCM_A_REFUSED    3UL
#define BCM_A_DAILY      4UL             /* 3.0.0.43: without a question: BcmDayTick, once per boot */
#define BCM_AR_OK        0UL
#define BCM_AR_KEY       1UL             /* the key was not made */
#define BCM_AR_OLDKEY    2UL             /* the key already existed => not from this start of the driver */
#define BCM_AR_NONCE     3UL
#define BCM_AR_PUT       4UL             /* the question was not written */
#define BCM_AR_VALUE     5UL             /* not a REG_QWORD, not that number, or a read error */
#define BCM_AR_STALE     6UL             /* > BCM_FRESH_MS between looks (sleep, a stuck timer) */
#define BCM_AR_SLEPT     7UL             /* 0x27 / 0x28 came after the question */
#define BCM_AR_TEMP      8UL             /* sensors invalid or the window is not full yet */
#define BCM_AR_WARM      9UL             /* not cold */

/* 3.0.0.43: daily mode (BcmDaily = 1). Bcm_DayRc */
#define BCM_DAY_BADMAX   3UL             /* this many daily starts without a clean shutdown => from then on only with a question */
#define BCM_DR_NONE      0UL             /* not there yet */
#define BCM_DR_WAIT      1UL             /* approved, waiting for the conditions */
#define BCM_DR_OK        2UL             /* accepted */
#define BCM_DR_PREV      3UL             /* below -- refusals: a question, as in .42. 3: the previous daily start was not closed cleanly */
#define BCM_DR_BAD       4UL             /* there were already BCM_DAY_BADMAX of them */
#define BCM_DR_CONF      5UL             /* BcmBypass24 is not 1 */
#define BCM_DR_CABLE     6UL             /* BcmCableOk is not 1 */
#define BCM_DR_NOAPPR    7UL             /* BcmDailyOk is absent, not REG_BINARY or not of the right size */
#define BCM_DR_DIFF      8UL             /* BcmDailyOk != Bcm_DaySig */
#define BCM_DR_DISK      9UL             /* Bcm_Day was not written */
#define BCM_DR_SLEPT     10UL            /* 3.0.0.44: there was a sign of sleep since the start of dry (BcmSlpN): the data of dry may be stale => only a question */
#define BCM_SIG_MAGIC    0x33344344UL

/* 3.0.0.43: clean shutdown. Bcm_ShutRc = code | (seconds since the start of Windows << 8), in Parameters;
 * 3.0.0.44: REG_QWORD, the upper 32 bits = Pep_BootSeq of the start that was shut down. One value => code and number cannot differ after an interruption. */
#define BCM_SD_OK        1UL             /* markers removed */
#define BCM_SD_NOTHING   2UL             /* nothing to remove */
#define BCM_SD_BUSY      3UL             /* below -- the markers stay. 3: the tick did not end in 0.5 s */
#define BCM_SD_KILL      4UL
#define BCM_SD_FAIL      5UL             /* FailSafe, not because of the power */
#define BCM_SD_ERR       6UL             /* error of the module */
#define BCM_SD_SLEEP     7UL             /* 0x27 without 0x28 */
#define BCM_SD_PUT       8UL             /* the registry was not written */

/* What a person approves: everything the writes are derived from. Only ULONG, no gaps. */
typedef struct _BCM_SIG {
    ULONG Magic, Build, Size;
    LONG  T1, T2, Hyst;
    ULONG MinS;
    BCM_P P;
    BCM_X X;
    BCM_Y Y;
} BCM_SIG;

typedef struct _BCM_SCR {
    unsigned int Hdr[RPDB_HDR_BYTES / 4];
    RPDB_REC     Rec[RPDB_REC_MAX];
} BCM_SCR;

static ULONG    gBcmMode = 0, gBcmWriteOk = 0, gBcmFixLvl = 1, gBcmPerfTop = 0, gBcmKillPar = 0, gBcmPendPrev = 0, gBcmFails = 0;
static ULONG    gBcmWhy = BCM_W_OFF, gBcmSeh = 0, gBcmMapRc = 0, gBcmDryMs = 0, gBcmArmMs = 0, gBcmCeil = BCM_LVL_FLOOR;
static ULONG    gBcmTarget = BCM_LVL_FLOOR, gBcmDownN = 0, gBcmTmemRaw = 0, gBcmCapRaw = 0;
static LONG     gBcmTmax = 0;
static ULONG    gBcmBy = 0;                                /* 3.0.0.39: BcmBypass24 == 1 */
static ULONG    gBcmNoCurOk = 0, gBcmGate = BCM_G_NOTEVAL;     /* 3.0.0.36: 0 (OK) only after BcmArmGate */
static BOOLEAN  gBcmKillNow = FALSE, gBcmDryDone = FALSE, gBcmLive = FALSE, gBcmPend = FALSE, gBcmStop = FALSE;
static NTSTATUS gBcmPendSt = PEP_NOT_TRIED, gBcmClrSt = PEP_NOT_TRIED, gBcmKillSt = PEP_NOT_TRIED;
static volatile LONG gBcmDirty = 0;
static volatile ULONG *gBcmMap[BCM_W_N];
static ULONG    gBcmMapLen[BCM_W_N];
static BCM_ST   gBcmDry, gBcmSt, gBcmTmp;                /* gBcmTmp -- a copy for BcmArmGateBy */
static BCM_CAP  gBcmCap;
static WDFKEY   gBcmAskKey = NULL;                         /* 3.0.0.40 */
static ULONG64  gBcmNonce = 0;
static ULONG    gBcmAsk = BCM_A_NONE, gBcmAskRc = BCM_AR_OK, gBcmAskMs = 0, gBcmAskSlp = 0, gBcmColdT = BCM_COLD_T, gBcmColdN = 0;
static LONG     gBcmColdR[BCM_COLD_N], gBcmColdMin = 0x7FFFFFFF;
static LONG     gBcmAskTmax = 0x7FFFFFFF, gBcmAskTmed = 0x7FFFFFFF, gBcmAskTmin = 0x7FFFFFFF;    /* 3.0.0.42: the temperatures by which the answer was judged */
static BOOLEAN  gBcmStopNow = FALSE;
static ULONG    gBcmStopErr = 0;
/* 3.0.0.43 */
static volatile LONG gBcmShut = 0, gBcmBusy = 0;           /* BcmShutdown has begun / a tick is running */
static ULONG    gBcmDaily = 0, gBcmCableOk = 0, gBcmDayPrev = 0, gBcmDayBad = 0, gBcmDayRc = BCM_DR_NONE, gBcmLvlMax = 0, gBcmLvlSeen = 0;
static ULONG    gBcmOffLvl = 0, gBcmDrySlp = 0;            /* 3.0.0.44 */
static ULONG    gBcmTickMs = 0, gBcmGapN = 0, gBcmGapMax = 0, gBcmSlpSeen = 0, gBcmSlept = 0, gBcmSlpMs = 0, gBcmSlpTook = 0, gBcmMissRun = 0, gBcmMissAt = 0, gBcmMissN = 0;     /* Slept: 0 / 1 noticed / 2 floor accepted / 3 not accepted */
static ULONG    gBcmWakeUp = 0, gBcmUpRc = 0, gBcmUpN = 0, gBcmUpRun = 0, gBcmUpMs = 0, gBcmUpSlp = 0, gBcmUpGap = 0, gBcmTickD = 0;     /* 3.0.0.45 */
static ULONG    gBcmFlr = 0, gBcmFlrMs = 0, gBcmFlrRc = 0, gBcmFlrTook = 0;     /* 3.0.0.45: BcmFloorStop */
static BOOLEAN  gBcmDayOpen = FALSE;                       /* Bcm_Day = 1 on the disk from this start */
static BCM_SIG  gBcmSig, gBcmSigOk;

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

/* 3.0.0.44: counter of the signs of sleep. All three only grow => "it changed" = "something happened". The display is not counted only with BcmOffLvl (measurements). */
static ULONG BcmSlpN(VOID)
{
    return (ULONG)gBcm.SysN + gBcmGapN + ((gBcmOffLvl == 0) ? (ULONG)gBcm.EpochN : 0UL);
}

/* 3.0.0.44: whether we are in sleep. 0x27 without 0x28 -- yes, until BcmTickBody has counted BCM_MISS_TICKS (gBcmMissAt = SysN of that 0x27; a new 0x27 has another SysN).
 * The shared flag gBcm.Sys is not touched: that would race with a real 0x27. */
static BOOLEAN BcmSysOn(VOID)
{
    return (BOOLEAN)(gBcm.Sys != 0 && (ULONG)gBcm.SysN != gBcmMissAt);
}

/* 3.0.0.44: nobody clears FS_SYSSTATE in gNoMmio until shutdown. For THIS module with a live vote it is no ban after 0x28: else we could neither lower the vote
 * nor read BcmStopNow. Before 0x28, at D0Exit and without a vote -- as before. */
static ULONG BcmNoMmio(VOID)
{
    return (gBcmLive && !BcmSysOn()) ? ((ULONG)gNoMmio & ~(ULONG)FS_SYSSTATE) : (ULONG)gNoMmio;
}

/* 3.0.0.43: value absent => Def; another error (type, memory) => Err */
static ULONG BcmParU(_In_ WDFKEY Key, _In_ PCUNICODE_STRING Name, _In_ ULONG Def, _In_ ULONG Err)
{
    ULONG v = 0;
    NTSTATUS st = WdfRegistryQueryULong(Key, Name, &v);

    return NT_SUCCESS(st) ? v : (st == STATUS_OBJECT_NAME_NOT_FOUND) ? Def : Err;
}

/* ---------------- parameters (DriverEntry, PepReadParameters) ---------------- */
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
    DECLARE_CONST_UNICODE_STRING(nNoCur, L"BcmNoCurOk");
    DECLARE_CONST_UNICODE_STRING(nBy, L"BcmBypass24");
    DECLARE_CONST_UNICODE_STRING(nCold, L"BcmColdT");
    DECLARE_CONST_UNICODE_STRING(nDaily, L"BcmDaily");
    DECLARE_CONST_UNICODE_STRING(nOff, L"BcmOffLvl");
    DECLARE_CONST_UNICODE_STRING(nUp, L"BcmWakeUp");
    DECLARE_CONST_UNICODE_STRING(nCab, L"BcmCableOk");
    DECLARE_CONST_UNICODE_STRING(nDay, L"Bcm_Day");
    DECLARE_CONST_UNICODE_STRING(nBad, L"Bcm_DayBad");
    ULONG v = 0, t1 = 0, t2 = 0, hy = 0, ms = 0;
    BOOLEAN h1, h2, hh, hm, hc;

    gBcmMode = NT_SUCCESS(WdfRegistryQueryULong(Key, &nMode, &v)) ? v : 0UL;
    if (!BcmModeOn(gBcmMode)) {                              /* off: NOTHING more is read or done */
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
    gBcmNoCurOk = (NT_SUCCESS(WdfRegistryQueryULong(Key, &nNoCur, &v)) && v == 1) ? 1UL : 0UL;
    v = 0;
    gBcmBy = (NT_SUCCESS(WdfRegistryQueryULong(Key, &nBy, &v)) && v == 1) ? 1UL : 0UL;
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
    v = 0;
    hc = NT_SUCCESS(WdfRegistryQueryULong(Key, &nCold, &v));     /* 3.0.0.40; on a separate line: C does not define the order in which arguments are evaluated */
    gBcmColdT = BcmCfgOne(hc, v, 300u, 600u, BCM_COLD_T);
    BcmCapInit(&gBcmCap, h1, t1, h2, t2, hh, hy, hm, ms);
    gBcmOffLvl = (gBcmMode == 2) ? BcmParU(Key, &nOff, 0, 0) : 0UL;         /* 3.0.0.44 */
    if (gBcmOffLvl > 2) gBcmOffLvl = 0;
    gBcmWakeUp = (gBcmMode == 2 && BcmParU(Key, &nUp, 0, 0) == 1) ? 1UL : 0UL;     /* 3.0.0.45 */
    gBcmDaily = (gBcmMode == 2 && gBcmWriteOk == 1 && BcmParU(Key, &nDaily, 0, 0) == 1) ? 1UL : 0UL;     /* 3.0.0.43 */
    if (gBcmDaily != 0) gBcmOffLvl = 0;                      /* 3.0.0.44: daily mode -- only the strict rule of sleep */
    if (gBcmDaily != 0) {
        gBcmCableOk = (BcmParU(Key, &nCab, 0, 0) == 1) ? 1UL : 0UL;
        gBcmDayPrev = BcmParU(Key, &nDay, 0, 1);             /* could not be read => we assume that the previous start crashed */
        gBcmDayBad = BcmParU(Key, &nBad, 0, BCM_DAY_BADMAX);
    }
    gBcm.On = 1;
}

/* Bcm_Pend is removed LAST and only once Bcm_AutoKill was written. Does not touch the hardware. */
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

/* 3.0.0.43, DriverEntry: Bcm_Day is left from the previous daily start => it was not closed cleanly: this start only with a question. The counter goes BEFORE the removal
 * of the marker: an interruption between the writes is counted once more and not lost. No MMIO. */
static VOID BcmDayEntry(VOID)
{
    ULONG z = 0;

    if (gBcmDaily == 0) return;
    if (gBcmDayPrev != 0) {
        gBcmDayRc = BCM_DR_PREV;
        if (gBcmDayBad < BCM_DAY_BADMAX) gBcmDayBad++;
        if (NT_SUCCESS(PepParamPutEx(L"Bcm_DayBad", REG_DWORD, &gBcmDayBad, sizeof(gBcmDayBad), TRUE))) {
            (VOID)PepParamPutEx(L"Bcm_Day", REG_DWORD, &z, sizeof(z), TRUE);
        }
    }
    if (gBcmDayBad >= BCM_DAY_BADMAX) gBcmDayRc = BCM_DR_BAD;
}

/* DriverEntry after AdEntry: no MMIO. */
static VOID BcmEntry(VOID)
{
    if (!gBcm.On) return;
    if (gBcmPendPrev != 0) BcmKill(TRUE);
    BcmDayEntry();                                           /* 3.0.0.43 */
}

static VOID BcmPendSet(VOID)
{
    ULONG one = 1;

    gBcmPend = TRUE;                                         /* even if the flush failed: the value may already be in the hive */
    gBcmPendSt = PepParamPut(L"Bcm_Pend", REG_DWORD, &one, sizeof(one));
}

static VOID BcmPendClear(VOID)
{
    ULONG z = 0;

    gBcmClrSt = PepParamPut(L"Bcm_Pend", REG_DWORD, &z, sizeof(z));
    if (NT_SUCCESS(gBcmClrSt)) gBcmPend = FALSE;
}

/* ---------------- hardware access ---------------- */
/* __try catches only a translation fault; an SError / external abort on ARM64 is a bugcheck, against it only the marker Bcm_Pend. */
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

/* The ONLY place of a hardware write in the module. Barriers after BcmWr/BcmWlOk: BcmWlOk again (only TCS1 + IRQ_CLEAR 0x2), the RSC window
 * mapped RW (only BcmArm), gBcmLive, mode 2, BcmWriteOk 1. */
static int BcmIoWr(void *Ctx, unsigned int Win, unsigned int Off, unsigned int Val)
{
    volatile ULONG *b = (Win == BCM_W_RSC) ? gBcmMap[BCM_W_RSC] : NULL;

    UNREFERENCED_PARAMETER(Ctx);
    if (!gBcm.On || !gBcmLive || gBcmMode != 2 || gBcmWriteOk != 1 || (gBcmAsk != BCM_A_USED && gBcmAsk != BCM_A_DAILY)) return 0;      /* 3.0.0.40: never without the confirmation of this boot */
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

static const BCM_IO gBcmIoRo = { NULL, BcmIoRd, NULL, BcmIoWait };      /* dry: there is no write function at all */
static const BCM_IO gBcmIoRw = { NULL, BcmIoRd, BcmIoWr, BcmIoWait };

static VOID BcmUnmap(_In_ ULONG Win)
{
    if (gBcmMap[Win] != NULL) MmUnmapIoSpace((PVOID)gBcmMap[Win], gBcmMapLen[Win]);
    gBcmMap[Win] = NULL;
    gBcmMapLen[Win] = 0;
}

static BOOLEAN BcmDryClean(VOID);                           /* 3.0.0.36: defined below */
/* ---------------- dry (modes 1 and 2): marker, READONLY mapping, reads, plan ---------------- */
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
    gBcmDryDone = TRUE;                                      /* once per boot, however it ends */
    gBcmDryMs = PepNowMs();
    BcmInit(&gBcmDry, &gBcmIoRo, 0);
    gBcmDry.Y.By = gBcmBy;
    gBcmMapRc = RpRamCheck();                                /* cmd-db is not in the RAM of Windows (pipapep_rpmh.h) */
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
        (VOID)BcmApply(&gBcmDry, (gBcmBy != 0) ? BCM_LVL_PERF : BCM_LVL_NORMAL);           /* Live 0: only the plan of the writes (Bcm_Dry.Plan) */
    }
    BcmUnmap(BCM_W_CMDDB);
    BcmUnmap(BCM_W_RSC);
    ExFreePool(scr);
    if (gBcmSeh != 0) {                                      /* an exception while reading => auto kill at once */
        gBcmWhy = BCM_W_ERR;
        BcmKill(FALSE);
        return;
    }
    if (gBcmBy != 0) gBcmDry.Y.GateRaw = BcmDryClean() ? BcmArmGate(&gBcmDry, gBcmNoCurOk) : BCM_G_NOTEVAL;      /* 3.0.0.39: what .38 would say */
    if (BcmDryClean()) gBcmGate = BcmArmGateBy(&gBcmDry, gBcmNoCurOk, &gBcmTmp);   /* 3.0.0.36: the gates in mode 1 too (structure only) -- for the data */
    BcmSetWhy(BcmDryClean() ? BCM_W_DRY : BCM_W_DIRTY);      /* 3.0.0.37: before it was always DRY, even when the scan of cmd-db had failed (boot 8) */
    BcmTouch();
}

static BOOLEAN BcmDryClean(VOID)
{
    const BCM_P *p = &gBcmDry.P;
    return (BOOLEAN)(p->DbOk != 0 && p->RscOk != 0 && p->PlanOk != 0 && p->ErrAll == 0 && p->ErrT == 0 && p->PlanN != 0);
}

/* ---------------- 3.0.0.40: stop at once and confirmation for one boot (mode 2 only) ---------------- */
/* Parameters\BcmStopNow: absent or DWORD 0 => no. Anything else => a latch until the end of the boot. A read error => "stop" for this time, no latch
 * (else one lack of memory would take the thermal lowering away). PASSIVE. Does not touch the hardware. */
/* 3.0.0.45: Parameters\BcmFloorStop. Only remembers the request; BcmFlrTick lowers the vote at the same tick. TRUE => "stop", as from BcmStopNow */
static BOOLEAN BcmFlrRead(_In_ NTSTATUS St, _In_ ULONG V)
{
    if (gBcmFlr != 0 || St == STATUS_OBJECT_NAME_NOT_FOUND || (NT_SUCCESS(St) && V == 0)) return FALSE;
    if (!NT_SUCCESS(St) && St != STATUS_OBJECT_TYPE_MISMATCH) {
        gBcmStopErr++;
        return TRUE;
    }
    BcmTouch();
    if (NT_SUCCESS(St) && V == 1 && gBcmLive) {
        gBcmFlr = 1;
        gBcmFlrMs = PepNowMs();
        return FALSE;
    }
    if (!gBcmLive) gBcmFlrRc = BCM_FR_NOLIVE;
    gBcmStopNow = TRUE;
    return TRUE;
}

static BOOLEAN BcmStopRead(VOID)
{
    DECLARE_CONST_UNICODE_STRING(nStop, L"BcmStopNow");
    DECLARE_CONST_UNICODE_STRING(nLvl, L"BcmLvlMax");
    DECLARE_CONST_UNICODE_STRING(nFlr, L"BcmFloorStop");
    WDFKEY key;
    NTSTATUS st, sf;
    ULONG v = 0, f = 0;

    if (gBcmStopNow) return TRUE;
    st = WdfDriverOpenParametersRegistryKey(WdfGetDriver(), KEY_READ, WDF_NO_OBJECT_ATTRIBUTES, &key);
    if (!NT_SUCCESS(st)) {
        gBcmStopErr++;
        return TRUE;
    }
    st = WdfRegistryQueryULong(key, &nStop, &v);
    gBcmLvlMax = BcmParU(key, &nLvl, 0, gBcmLvlMax);         /* 3.0.0.43 */
    if (gBcmLvlMax > 2) gBcmLvlMax = 0;                      /* 3.0.0.46: 1 or 2, all others -- no limit */
    if (gBcmLvlMax != 0) gBcmLvlSeen = 1;
    sf = WdfRegistryQueryULong(key, &nFlr, &f);              /* 3.0.0.45 */
    WdfRegistryClose(key);
    if (st == STATUS_OBJECT_NAME_NOT_FOUND || (NT_SUCCESS(st) && v == 0)) return BcmFlrRead(sf, f);
    if (!NT_SUCCESS(st) && st != STATUS_OBJECT_TYPE_MISMATCH) {
        gBcmStopErr++;
        return TRUE;
    }
    gBcmStopNow = TRUE;
    BcmTouch();
    return TRUE;
}

static int BcmIoStop(void *Ctx)
{
    UNREFERENCED_PARAMETER(Ctx);
    return BcmStopRead() ? 1 : 0;
}

/* Once per tick after BcmCapTick: window of temperatures. An invalid tick => the window starts again. */
static VOID BcmColdTick(VOID)
{
    ULONG i;

    if (gBcmCap.Bad != 0 || gBcmCap.Fault != 0) {
        gBcmColdN = 0;
        gBcmColdMin = 0x7FFFFFFF;
        return;
    }
    gBcmColdR[gBcmColdN++ % BCM_COLD_N] = gBcmTmax;
    gBcmColdMin = 0x7FFFFFFF;
    for (i = 0; i < BCM_COLD_N && i < gBcmColdN; i++) if (gBcmColdR[i] < gBcmColdMin) gBcmColdMin = gBcmColdR[i];
}

/* 3.0.0.42: the middle one of three */
static LONG BcmMed3(_In_ LONG A, _In_ LONG B, _In_ LONG C)
{
    LONG lo = (A < B) ? A : B, hi = (A < B) ? B : A;

    return (C < lo) ? lo : (C > hi) ? hi : C;
}

/* Exactly once per boot, at the tick of the answer (BcmAskTick), after BcmColdTick of the same tick. A full window => the last three ticks are valid and in a row. One hot tick does
 * not refuse, two of three do. A tick >= BcmT1 (75 C) still does not allow a saturated vote: BcmTick, BCM_W_HOT. */
static ULONG BcmColdRc(VOID)
{
    gBcmAskTmax = gBcmTmax;
    gBcmAskTmin = gBcmColdMin;
    if (gBcmColdN < BCM_COLD_N) return BCM_AR_TEMP;
    gBcmAskTmed = BcmMed3(gBcmColdR[(gBcmColdN - 1) % BCM_COLD_N], gBcmColdR[(gBcmColdN - 2) % BCM_COLD_N], gBcmColdR[(gBcmColdN - 3) % BCM_COLD_N]);
    return (gBcmColdMin > (LONG)gBcmColdT || gBcmAskTmed > BCM_COLD_NOW) ? BCM_AR_WARM : BCM_AR_OK;
}

/* The question: a NEW volatile key Parameters\BcmBoot (never gets to the disk) and a random number Ask. The key exists already (whoever made it) => refusal. */
static ULONG BcmAskOpen(VOID)
{
    DECLARE_CONST_UNICODE_STRING(nKey, L"BcmBoot");
    DECLARE_CONST_UNICODE_STRING(nAsk, L"Ask");
    WDFKEY par;
    NTSTATUS st;
    ULONG disp = 0;
    UUID u;
    ULONG64 w[2];

    st = WdfDriverOpenParametersRegistryKey(WdfGetDriver(), KEY_READ | KEY_WRITE, WDF_NO_OBJECT_ATTRIBUTES, &par);
    if (!NT_SUCCESS(st)) return BCM_AR_KEY;
    st = WdfRegistryCreateKey(par, &nKey, KEY_READ | KEY_WRITE, REG_OPTION_VOLATILE, &disp, WDF_NO_OBJECT_ATTRIBUTES, &gBcmAskKey);
    WdfRegistryClose(par);
    if (!NT_SUCCESS(st)) {
        gBcmAskKey = NULL;
        return BCM_AR_KEY;
    }
    if (disp != REG_CREATED_NEW_KEY) return BCM_AR_OLDKEY;
    if (!NT_SUCCESS(ExUuidCreate(&u))) return BCM_AR_NONCE;
    RtlCopyMemory(w, &u, sizeof(w));
    gBcmNonce = w[0] ^ w[1];
    if (gBcmNonce == 0) return BCM_AR_NONCE;
    st = WdfRegistryAssignValue(gBcmAskKey, &nAsk, REG_QWORD, sizeof(gBcmNonce), &gBcmNonce);
    return NT_SUCCESS(st) ? BCM_AR_OK : BCM_AR_PUT;
}

/* ---------------- 3.0.0.43: daily mode (BcmDaily 1): permission without a question ---------------- */
/* Only after a clean dry and gates OK, before the question. Returns BCM_DR_OK (permission, exactly once per boot), BCM_DR_WAIT (nothing was used up, asked again at
 * the next tick) or a refusal (a question, as in .42). Does not touch the hardware. */
static ULONG BcmDayTick(VOID)
{
    DECLARE_CONST_UNICODE_STRING(nOk, L"BcmDailyOk");
    WDFKEY key;
    NTSTATUS st;
    ULONG len = 0, type = 0, one = 1;

    if (gBcmSig.Magic == 0) {                                /* once per boot, also when refused: it is Bcm_DaySig that a person approves */
        gBcmSig.Build = PEP_BUILD;
        gBcmSig.Size = (ULONG)sizeof(gBcmSig);
        gBcmSig.T1 = gBcmCap.T1;
        gBcmSig.T2 = gBcmCap.T2;
        gBcmSig.Hyst = gBcmCap.Hyst;
        gBcmSig.MinS = gBcmCap.MinS;
        gBcmSig.P = gBcmDry.P;
        gBcmSig.X = gBcmDry.X;
        gBcmSig.Y = gBcmDry.Y;
        gBcmSig.Magic = BCM_SIG_MAGIC;
        BcmTouch();
    }
    if (gBcmDayRc == BCM_DR_NONE) {
        if (gBcmBy != 1) return gBcmDayRc = BCM_DR_CONF;
        if (gBcmCableOk != 1) return gBcmDayRc = BCM_DR_CABLE;
        st = WdfDriverOpenParametersRegistryKey(WdfGetDriver(), KEY_READ, WDF_NO_OBJECT_ATTRIBUTES, &key);
        if (!NT_SUCCESS(st)) return gBcmDayRc = BCM_DR_NOAPPR;
        st = WdfRegistryQueryValue(key, &nOk, sizeof(gBcmSigOk), &gBcmSigOk, &len, &type);
        WdfRegistryClose(key);
        if (!NT_SUCCESS(st) || type != REG_BINARY || len != sizeof(gBcmSigOk)) return gBcmDayRc = BCM_DR_NOAPPR;
        if (RtlCompareMemory(&gBcmSigOk, &gBcmSig, sizeof(gBcmSig)) != sizeof(gBcmSig)) return gBcmDayRc = BCM_DR_DIFF;
        gBcmDayRc = BCM_DR_WAIT;
    }
    if (gBcmDayRc != BCM_DR_WAIT) return gBcmDayRc;
    if (gBcm.Sys == 0 && BcmSlpN() != gBcmDrySlp) return gBcmDayRc = BCM_DR_SLEPT;     /* 3.0.0.44; in sleep (0x27 without 0x28) -- we wait below */
    /* the same conditions as later in BcmTick, but here they only postpone; + 10 valid ticks in a row, as for the answer of a person */
    if (gRpMode != 0 || gEpsMode != 0 || gBcm.Sys != 0 || gBcm.Epoch != 0 || gBcmColdN < BCM_COLD_N || gBcmCeil != BCM_LVL_PERF) {
        BcmSetWhy(BCM_W_DAYWAIT);
        return BCM_DR_WAIT;
    }
    if (!NT_SUCCESS(PepParamPut(L"Bcm_Day", REG_DWORD, &one, sizeof(one)))) return gBcmDayRc = BCM_DR_DISK;
    gBcmDayOpen = TRUE;
    return gBcmDayRc = BCM_DR_OK;
}

/* TRUE -- exactly once per boot: at THIS tick a right and fresh confirmation was read and the tablet is cold. The other conditions (RpmhMode/EpssMode, sleep, cap,
 * BcmArm) are checked further on at the same tick; not passed => the permission is burnt. No second question in this boot. Without a confirmation -- nothing. */
static BOOLEAN BcmAskTick(VOID)
{
    DECLARE_CONST_UNICODE_STRING(nAsk, L"Ask");
    DECLARE_CONST_UNICODE_STRING(nConf, L"Confirm");
    ULONG64 c = 0, z = 0;
    ULONG len = 0, type = 0, gap, day;
    NTSTATUS st;

    if (gBcmAsk == BCM_A_NONE) {
        if (!BcmDryClean() || gBcmGate != BCM_G_OK) {        /* the same answers BcmArm would give: there is nothing to ask about */
            BcmSetWhy(BcmDryClean() ? BCM_W_GATE : BCM_W_DIRTY);
            return FALSE;
        }
        if (gBcmDaily != 0) {                                /* 3.0.0.43 */
            day = BcmDayTick();
            if (day == BCM_DR_WAIT) return FALSE;
            if (day == BCM_DR_OK) {
                gBcmAsk = BCM_A_DAILY;
                BcmTouch();
                return TRUE;
            }
        }
        gBcmAskRc = BcmAskOpen();
        gBcmAsk = (gBcmAskRc == BCM_AR_OK) ? BCM_A_WAIT : BCM_A_REFUSED;
        gBcmAskMs = PepNowMs();
        gBcmAskSlp = BcmSlpN();
        BcmSetWhy((gBcmAsk == BCM_A_WAIT) ? BCM_W_ASK : BCM_W_NOCONF);
        return FALSE;
    }
    if (gBcmAsk != BCM_A_WAIT) return FALSE;
    gap = PepNowMs() - gBcmAskMs;
    gBcmAskMs = PepNowMs();
    st = WdfRegistryQueryValue(gBcmAskKey, &nConf, sizeof(c), &c, &len, &type);
    if (st == STATUS_OBJECT_NAME_NOT_FOUND) return FALSE;
    gBcmAsk = BCM_A_REFUSED;                                 /* something is there => used up, however it ends */
    (VOID)WdfRegistryAssignValue(gBcmAskKey, &nAsk, REG_QWORD, sizeof(z), &z);
    (VOID)WdfRegistryRemoveValue(gBcmAskKey, &nConf);
    if (!NT_SUCCESS(st) || type != REG_QWORD || len != sizeof(c) || gBcmNonce == 0 || c != gBcmNonce) gBcmAskRc = BCM_AR_VALUE;
    else if (gap > BCM_FRESH_MS) gBcmAskRc = BCM_AR_STALE;
    else if (BcmSlpN() != gBcmAskSlp) gBcmAskRc = BCM_AR_SLEPT;
    else gBcmAskRc = BcmColdRc();
    gBcmNonce = 0;
    if (gBcmAskRc != BCM_AR_OK) {
        BcmSetWhy(BCM_W_NOCONF);
        return FALSE;
    }
    gBcmAsk = BCM_A_USED;
    BcmTouch();
    return TRUE;
}

/* ---------------- arming of the write (only mode 2 + BcmWriteOk 1) ---------------- */
/* Changes the memory clock from here on. */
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
    gBcmGate = BcmArmGateBy(&gBcmDry, gBcmNoCurOk, &gBcmTmp);   /* 3.0.0.39: without the bypass = BcmArmGate; 3.0.0.36 V1/V2/V6: only reads the structure of dry, before the marker and RW */
    if (gBcmGate != BCM_G_OK) {
        BcmSetWhy(BCM_W_GATE);
        return FALSE;
    }
    if (!gBcmPend) BcmPendSet();                             /* no write without the marker on the disk */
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
    gBcmSt.Z.Stop = BcmIoStop;                               /* 3.0.0.40 */
    gBcmSt.P.DbRc = gBcmDry.P.DbRc;
    gBcmSt.P.DbOk = gBcmDry.P.DbOk;
    for (k = 0; k < BCM_N; k++) {
        gBcmSt.P.Addr[k] = gBcmDry.P.Addr[k];
        gBcmSt.P.Unit[k] = gBcmDry.P.Unit[k];
        gBcmSt.P.Width[k] = gBcmDry.P.Width[k];
        gBcmSt.P.Vcd[k] = gBcmDry.P.Vcd[k];
        gBcmSt.P.AuxLen[k] = gBcmDry.P.AuxLen[k];
        gBcmSt.X.CurMaxX[k] = gBcmDry.X.CurMaxX[k];          /* 3.0.0.36 V1: votes of UEFI from dry => BcmPlan merges them */
        gBcmSt.X.CurMaxY[k] = gBcmDry.X.CurMaxY[k];
        gBcmSt.X.CurValid[k] = gBcmDry.X.CurValid[k];
        gBcmSt.X.CurTcs[k] = gBcmDry.X.CurTcs[k];
        gBcmSt.X.CurEn[k] = gBcmDry.X.CurEn[k];
        gBcmSt.Y.SeenAct[k] = gBcmDry.Y.SeenAct[k];          /* 3.0.0.39 */
    }
    gBcmSt.X.CurBad = gBcmDry.X.CurBad;
    gBcmSt.Y.By = gBcmDry.Y.By;                             /* 3.0.0.39: before BcmPlan */
    gBcmSt.Y.GateRaw = gBcmDry.Y.GateRaw;
    gBcmSt.X.SysSeen = (ULONG)gBcm.SysN;                    /* V3: sleep cycles BEFORE arming do not count */
    gBcmSlpSeen = BcmSlpN();                                /* 3.0.0.44 */
    gBcmUpGap = gBcmGapN;                                   /* 3.0.0.45 */
    gBcmLive = TRUE;
    gBcmArmMs = PepNowMs();
    if (!BcmRscCheck(&gBcmSt) || !BcmPlan(&gBcmSt)) {        /* the RSC once more (now through the RW mapping), the same plan */
        gBcmWhy = BCM_W_ERR;
        BcmKill(FALSE);
        return FALSE;
    }
    BcmSetWhy(BCM_W_LIVE);
    return TRUE;
}

/* ---------------- TSENS => ceiling (only reads the globals of PepThermal; no MMIO of its own) ---------------- */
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
    raw = gTsRaw[BCM_MEM_TS][BCM_MEM_SENSOR];                /* mem-thermal: STATUS as Sn_STATUS (11:0 C*10, b21 valid) */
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

/* ---------------- stop ---------------- */
/* D0Exit (PASSIVE): only a latch (no new writes until the reboot). Does not touch the hardware. */
static VOID BcmD0Exit(VOID)
{
    if (!gBcm.On) return;
    gBcmStop = TRUE;
    BcmTouch();
}

/* 3.0.0.36 V4: one attempt at floor after kill / Stop / FailSafe. Only from the tick (PASSIVE), outside sleep / shutdown. */
static VOID BcmRetreatTick(VOID)
{
    if (!gBcmLive || gBcmSt.X.RetreatN != 0) return;
    if (gClean != 0 || BcmNoMmio() != 0 || BcmSysOn()) return;     /* we try at the next tick, if there is one */
    (VOID)BcmRetreat(&gBcmSt);
    BcmTouch();
}

/* 3.0.0.39: after a time-out with the bypass -- a few late READS of TCS1 for the log. No writes, unlocks nothing. */
static VOID BcmLateTick(VOID)
{
    if (gBcmBy == 0 || !gBcmLive) return;
    if (gClean != 0 || gNoMmio != 0 || gBcm.Sys != 0) return;
    if (BcmLate(&gBcmSt)) BcmTouch();
}

static VOID BcmAfter(VOID)
{
    if (gBcmLive && (gBcmSt.P.ErrAll != 0 || gBcmSt.P.ErrT != 0) && !gBcmKillNow) {
        gBcmWhy = BCM_W_ERR;
        BcmKill(FALSE);
    }
    BcmTouch();
}

/* 3.0.0.45: 600 s have passed, but the marker is removed only if no write after sleep is AHEAD: every sign of sleep was closed by an accepted
 * floor, 0x28 does not wait for a repeat. BcmStopNow => there will be no writes at all. */
static BOOLEAN BcmPendDone(VOID)
{
    if (gBcmStopNow) return TRUE;
    if ((ULONG)gBcm.SysN != gBcmSt.X.SysSeen) return FALSE;
    return (BOOLEAN)(gBcmSlept == 2 || (gBcmSlept == 0 && BcmSlpN() == gBcmSlpSeen));
}

/* 3.0.0.45 (BcmWakeUp 1): whether we may leave floor after sleep. No new permission and no new arming: the same start, the same answer; the level is then
 * chosen by the ordinary code of the tick. TRUE => the state of sleep is cleared. Does not write to the hardware; reads only ID and CFG of the RSC. A mismatch => gBcmUpRc until a restart. */
static BOOLEAN BcmUpTick(VOID)
{
    ULONG n = BcmSlpN(), i, l, now = PepNowMs();             /* n -- BEFORE the checks: a sign that comes during them is not lost */

    if (gBcmWakeUp != 1 || gBcmUpRc != 0 || gBcmSlept != 2 || gBcmFlr != 0) return FALSE;
    if (gBcmGapN != gBcmUpGap) gBcmUpRc = BCM_UP_GAP;
    else if (gBcmMissN != 0) gBcmUpRc = BCM_UP_MISS;
    else if (gBcmSeh != 0 || gBcmSt.P.ErrAll != 0 || gBcmSt.P.ErrT != 0 || gBcmSt.X.Dead != 0) gBcmUpRc = BCM_UP_ERR;
    if (gBcmUpRc != 0) {
        BcmTouch();
        return FALSE;
    }
    if (n != gBcmUpSlp || gBcm.Sys != 0 || gBcm.Epoch != 0 || gBcmTickD > BCM_MISS_MS || gBcmCap.Bad != 0 || gBcmCeil != BCM_LVL_PERF ||
        gRpMode != 0 || gEpsMode != 0) {
        gBcmUpSlp = n;
        gBcmUpRun = 0;
        return FALSE;
    }
    if (gBcmUpRun < BCM_UP_TICKS) gBcmUpRun++;
    if (gBcmUpRun < BCM_UP_TICKS || (gBcmUpN != 0 && now - gBcmUpMs < BCM_UP_MS)) return FALSE;
    gBcmTmp = gBcmSt;                                        /* RSC and plan once more, in a copy: the working state does not change */
    if (!BcmRscCheck(&gBcmTmp) || !BcmPlan(&gBcmTmp) || gBcmSeh != 0) gBcmUpRc = BCM_UP_ERR;
    else if (gBcmTmp.P.RscId != gBcmSt.P.RscId || gBcmTmp.P.RscCfg != gBcmSt.P.RscCfg || gBcmTmp.Y.AcvSkip != gBcmSt.Y.AcvSkip) gBcmUpRc = BCM_UP_DIFF;
    for (i = 0; i < BCM_N && gBcmUpRc == 0; i++) {
        if (gBcmTmp.P.Order[i] != gBcmSt.P.Order[i] || gBcmTmp.P.Commit[i] != gBcmSt.P.Commit[i]) gBcmUpRc = BCM_UP_DIFF;
        for (l = 0; l < BCM_LVL_N; l++) if (gBcmTmp.X.MWord[l][i] != gBcmSt.X.MWord[l][i]) gBcmUpRc = BCM_UP_DIFF;
    }
    if (gBcmUpRc == 0) {                                     /* the first write upwards after sleep -- also only with the marker on the disk, and for 600 s again */
        if (!gBcmPend) BcmPendSet();
        if (!NT_SUCCESS(gBcmPendSt)) gBcmUpRc = BCM_UP_ERR;
    }
    BcmTouch();
    if (gBcmUpRc != 0) return FALSE;
    gBcmSlpSeen = n;
    gBcmSlept = 0;
    gBcmSt.X.RetreatN = 0;                                   /* the next sleep has the right to floor again */
    gBcmUpRun = 0;
    gBcmUpMs = now;
    gBcmUpN++;
    BcmSetWhy(BCM_W_LIVE);
    return TRUE;
}

/* 3.0.0.44: a sign of sleep with a live vote => floor (the same BcmRetreat: gates, readback, latches), then only floor until shutdown. After every
 * 0x28 floor is written once more: the WAKE set may have rewritten it (V3 of 3.0.0.36). FALSE -- there were no signs. */
static BOOLEAN BcmSleepTick(VOID)
{
    if (gBcmSlept == 0) {
        if (BcmSlpN() == gBcmSlpSeen) return FALSE;
        gBcmSlept = 1;
        gBcmSlpMs = PepNowMs();
        BcmTouch();
    }
    if (BcmSysOn()) {                                        /* 0x27 without 0x28: the TCS is not touched */
        BcmSetWhy(BCM_W_SYS);
        return TRUE;
    }
    BcmSetWhy(BCM_W_SLEPT);
    if (BcmResume(&gBcmSt, (unsigned int)gBcm.SysN, (unsigned int)BcmSysOn())) {
        gBcmSt.X.RetreatN = 0;
        gBcmSlept = 1;
    }
    if (gBcmSlept != 1) return (BOOLEAN)!BcmUpTick();        /* 3.0.0.45: FALSE => the ordinary tick then chooses the level */
    if (!gBcmPend) BcmPendSet();                             /* 3.0.0.45: the first write after sleep -- with the marker, even if the 600 s passed long ago. Not written => floor all the same */
    gBcmSt.Z.Held = 0;
    if (BcmRetreat(&gBcmSt)) {
        gBcmSlept = 2;
        gBcmSlpTook = PepNowMs() - gBcmSlpMs;
    } else if (gBcmSt.Z.Held != 0 && !gBcmStopNow) {
        gBcmSt.X.RetreatN = 0;                               /* only the registry could not be read: once more at the next tick */
    } else {
        gBcmSlept = 3;
    }
    gBcmTarget = BCM_LVL_FLOOR;
    BcmAfter();                                              /* a write error => kill, as for any vote */
    return TRUE;
}

/* 3.0.0.45: BcmFloorStop 1 with a live vote. One attempt of BcmRetreat (the same gates, readback, latches), then the latch BcmStopNow, however it ended.
 * There is a sign of sleep => BcmSleepTick lowers it, as always. In sleep itself (0x27 without 0x28) the TCS is not touched and no latch is set: else 2736 would stay without the cap. After sleep --
 * one attempt, however much time passed; the registry could not be read => again until BCM_FLR_MS after the request. Does not touch AutoKill or the cap. */
static VOID BcmFlrTick(VOID)
{
    BOOLEAN late = (BOOLEAN)(PepNowMs() - gBcmFlrMs >= BCM_FLR_MS);

    if (BcmSleepTick()) {
        if (gBcmSlept == 1 && (BcmSysOn() || !late)) return;
    } else {
        gBcmTarget = BCM_LVL_FLOOR;
        if (!gBcmPend) BcmPendSet();                         /* not written => down all the same */
        (VOID)BcmRetreat(&gBcmSt);
        BcmAfter();                                          /* a write error => kill, as for any vote */
    }
    gBcmFlrRc = (gBcmSt.P.Hw == BCM_LVL_FLOOR && !gBcmKillNow) ? BCM_FR_OK : late ? BCM_FR_LATE : BCM_FR_ERR;
    gBcmFlrTook = PepNowMs() - gBcmFlrMs;
    gBcmStopNow = TRUE;
    if (!gBcmKillNow) BcmSetWhy(BCM_W_STOPNOW);
    BcmTouch();
}

/* ---------------- tick (PepEvtTimer, PASSIVE, after EpsTick) ---------------- */
static VOID BcmTickBody(VOID)
{
    ULONG one = 1, now, tgt, off;
    BOOLEAN stop = FALSE;

    if (!gBcm.On) return;
    now = PepNowMs();                                        /* 3.0.0.44: whether we ticked all the time */
    if (gBcmTickMs != 0 && now - gBcmTickMs > gBcmGapMax) gBcmGapMax = now - gBcmTickMs;
    if (gBcmTickMs != 0 && now - gBcmTickMs > BCM_GAP_MS) {
        gBcmGapN++;
        BcmTouch();
    }
    /* 0x27 without 0x28, but the ticks come evenly (PASSIVE, timer) => 0x28 was missed: BcmSleepTick will lower the vote to floor */
    if (gBcmLive && BcmSysOn() && gClean == 0 && ((ULONG)gNoMmio & ~(ULONG)FS_SYSSTATE) == 0 && now - gBcmTickMs <= BCM_MISS_MS) {
        if (++gBcmMissRun >= BCM_MISS_TICKS) {
            gBcmMissAt = (ULONG)gBcm.SysN;
            gBcmMissRun = 0;
            gBcmMissN++;
            BcmTouch();
        }
    } else {
        gBcmMissRun = 0;
    }
    gBcmTickD = now - gBcmTickMs;                            /* 3.0.0.45 */
    gBcmTickMs = now;
    if (gBcmMode == 2 && gClean == 0 && BcmNoMmio() == 0) stop = BcmStopRead();      /* 3.0.0.40: at every tick; and once more before every transaction (BcmTx) */
    if (gBcmKillNow) {                                       /* kill is not on the disk => try again */
        if (!NT_SUCCESS(gBcmKillSt)) {
            gBcmKillSt = PepParamPut(L"Bcm_AutoKill", REG_DWORD, &one, sizeof(one));
            if (NT_SUCCESS(gBcmKillSt)) {
                BcmPendClear();
                BcmTouch();
            }
        }
        BcmRetreatTick();                                    /* 3.0.0.36 V4 */
        BcmLateTick();                                       /* 3.0.0.39 */
        return;
    }
    if (gBcmKillPar != 0) {
        BcmSetWhy(BCM_W_KILL);
        return;
    }
    if (gBcmStop) {
        BcmSetWhy(BCM_W_STOP);
        BcmRetreatTick();                                    /* 3.0.0.36 V4 (after D0Exit gClean = 1 => nothing) */
        return;
    }
    if (((ULONG)gFailSafe & ~BCM_FS_POWER) != 0) {
        gBcmStop = TRUE;
        BcmSetWhy(BCM_W_STOP);
        BcmRetreatTick();                                    /* 3.0.0.36 V4 */
        return;
    }
    if (gClean != 0 || BcmNoMmio() != 0) {                   /* sleep / shutdown: no MMIO from the tick */
        if (gBcmLive && gClean == 0 && BcmSysOn()) BcmSetWhy(BCM_W_SYS);     /* 3.0.0.44: and it shows that the vote is not watched */
        return;
    }
    BcmCapTick();                                            /* in mode 1 too: the ceiling goes to the log */
    BcmColdTick();                                           /* 3.0.0.40: memory only */
    now = PepNowMs();
    if (gBcmPend && gBcmDryDone && !gBcmLive && now - gBcmDryMs >= BCM_CONFIRM_MS) BcmPendClear();
    if (gBcmPend && gBcmLive && gBcmSt.P.ErrAll == 0 && gBcmSt.P.ErrT == 0 && now - (gBcmUpN != 0 ? gBcmUpMs : gBcmArmMs) >= BCM_PEND_WR_MS && BcmPendDone()) BcmPendClear();
    if (!gBcmDryDone) {
        if ((LONG64)KeQueryInterruptTime() - gDrvStart < (LONG64)BCM_DELAY_MS * 10000) {
            BcmSetWhy(BCM_W_WAIT);
            return;
        }
        if (gBcm.Sys != 0) {                                 /* 3.0.0.38 H9: 0x27 without 0x28 => cmd-db/RSC are not read, next attempt at the next tick */
            BcmSetWhy(BCM_W_SYS);
            return;
        }
        gBcmDrySlp = BcmSlpN();                              /* 3.0.0.44: BEFORE the reads */
        BcmDry();
        /* 3.0.0.38 H2: mode 1 writes nothing => the marker guards only the reads themselves; a shutdown or a foreign BSOD later is not our fault. Mode 2 -- as before */
        if (gBcmMode == 1 && gBcmDryDone && gBcmPend && !gBcmKillNow) BcmPendClear();
        return;
    }
    if (gBcmMode != 2) return;
    if (gBcmWriteOk != 1) {
        BcmSetWhy(BCM_W_NOWR);
        return;
    }
    if (stop) {                                              /* 3.0.0.40 */
        if (gBcmStopNow) BcmSetWhy(BCM_W_STOPNOW);
        return;
    }
    if (gBcmLive && gBcmFlr != 0) {                          /* 3.0.0.45: "lower, then stop" */
        BcmFlrTick();
        return;
    }
    if (gBcmLive && BcmSleepTick()) return;                  /* 3.0.0.44: after the "stop" of a person, before any new level */
    if (!gBcmLive && !BcmAskTick()) return;                  /* 3.0.0.40: from here on only at the tick of the confirmation or already armed */
    if (gRpMode != 0 || gEpsMode != 0) {                     /* one risky RSC/EPSS module at a time */
        BcmSetWhy(BCM_W_ONE);
        return;
    }
    if (gBcm.Sys != 0) {
        BcmSetWhy(BCM_W_SYS);
        return;
    }
    if (!gBcmLive && gBcm.Epoch != 0 && gBcmOffLvl == 0) {   /* 3.0.0.44: display off: the first vote would have to be lowered at once */
        BcmSetWhy(BCM_W_SLEPT);
        return;
    }
    if (gBcmBy != 0 && !gBcmLive && gBcmCeil != BCM_LVL_PERF) {     /* 3.0.0.39: the first vote -- only saturated, else it could lower that of UEFI */
        BcmSetWhy(BCM_W_HOT);
        return;
    }
    if (!gBcmLive && !BcmArm()) return;
    tgt = (gBcmBy != 0) ? BcmTarget(BCM_LVL_PERF, 1, 0, gBcmCeil)          /* 3.0.0.39: saturated; lower only by the TSENS cap */
                        : BcmTarget(gBcmFixLvl, gBcmPerfTop, (ULONG)gBcm.Epoch, gBcmCeil);
    if (gBcmLvlMax == 1 && gBcmSt.P.Hw != BCM_HW_NONE && tgt > BCM_LVL_NORMAL) tgt = BCM_LVL_NORMAL;    /* 3.0.0.43: only downwards and not as the first vote */
    if (gBcmLvlMax == 2 && gBcmSt.P.Hw != BCM_HW_NONE) tgt = BCM_LVL_FLOOR;     /* 3.0.0.46: likewise, to floor; there is no latch */
    if (gBcmOffLvl != 0 && gBcm.Epoch != 0 && gBcmSt.P.Hw != BCM_HW_NONE) {      /* 3.0.0.44: display off; likewise only downwards */
        off = (gBcmOffLvl == 2) ? BCM_LVL_FLOOR : BCM_LVL_NORMAL;
        if (tgt > off) tgt = off;
    }
    gBcmTarget = tgt;
    if (tgt == gBcmSt.P.Hw) {
        gBcmDownN = 0;
        return;
    }
    /* a step down not by the cap (the ceiling is not below the current level) -- only after BCM_DOWN_TICKS ticks in a row; a thermal one -- at once */
    if (gBcmSt.P.Hw != BCM_HW_NONE && tgt < gBcmSt.P.Hw && gBcmSt.P.Hw <= gBcmCeil && ++gBcmDownN < BCM_DOWN_TICKS) return;
    gBcmDownN = 0;
    if (!gBcmPend) BcmPendSet();                             /* 3.0.0.45: also 600 s after a vote every change of the level goes with the marker; the next tick removes it */
    if ((gBcmSt.P.Hw == BCM_HW_NONE || tgt > gBcmSt.P.Hw) && (!gBcmPend || !NT_SUCCESS(gBcmPendSt))) return;     /* up -- only with the marker on the disk, again at the next tick; down -- without it too */
    (VOID)BcmApply(&gBcmSt, tgt);
    BcmAfter();
}

/* 3.0.0.43: first Busy, then the check of Shut; in BcmShutdown the other way round => after the latch a new tick does nothing and a running one is visible. */
static VOID BcmTick(VOID)
{
    InterlockedExchange(&gBcmBusy, 1);
    if (InterlockedCompareExchange(&gBcmShut, 0, 0) == 0) BcmTickBody();
    InterlockedExchange(&gBcmBusy, 0);
}

/* ---------------- 3.0.0.43: clean shutdown ---------------- */
/* Whether the markers may be removed: only if no access of the module hangs and there was no error. Any doubt => the marker stays (one AutoKill too many). */
static ULONG BcmShutJudge(VOID)
{
    if (InterlockedCompareExchange(&gBcmBusy, 0, 0) != 0) return BCM_SD_BUSY;
    if (gBcmKillNow) return BCM_SD_KILL;
    if (((ULONG)gFailSafe & ~BCM_FS_POWER) != 0) return BCM_SD_FAIL;
    if (gBcmSeh != 0 || (gBcmLive && (gBcmSt.P.ErrAll != 0 || gBcmSt.P.ErrT != 0 || gBcmSt.X.Dead != 0))) return BCM_SD_ERR;
    if (gBcm.Sys != 0) return BCM_SD_SLEEP;
    return (gBcmPend || gBcmDayOpen) ? BCM_SD_OK : BCM_SD_NOTHING;
}

/* IRP_MJ_SHUTDOWN (PASSIVE), LAST in PepEvtShutdown: the kernel sends it only in a real shutdown or restart, when the programs are closed and
 * the registry can still be written. A BSOD, a hang, the long button or a power loss do not give this IRP => Bcm_Pend stays => AutoKill, as before.
 * The limit: a crash AFTER this point (the tail of the shutdown) is not recognised. Does not touch the hardware. */
static VOID BcmShutdown(VOID)
{
    LARGE_INTEGER d;
    ULONG64 log;
    ULONG i, rc, z = 0;

    if (!gBcm.On) return;
    InterlockedExchange(&gBcmShut, 1);
    d.QuadPart = -100000;                                    /* 10 ms */
    for (i = 0; i < 50 && InterlockedCompareExchange(&gBcmBusy, 0, 0) != 0; i++) KeDelayExecutionThread(KernelMode, FALSE, &d);
    rc = BcmShutJudge();
    if (rc == BCM_SD_OK) {
        if (gBcmDayOpen) {
            if (NT_SUCCESS(PepParamPut(L"Bcm_Day", REG_DWORD, &z, sizeof(z)))) gBcmDayOpen = FALSE;
            else rc = BCM_SD_PUT;
        }
        if (gBcmPend) {
            BcmPendClear();
            if (gBcmPend) rc = BCM_SD_PUT;
        }
    }
    rc |= (PepNowMs() / 1000UL) << 8;
    log = ((ULONG64)gBootSeq << 32) | rc;                    /* 3.0.0.44 */
    (VOID)PepParamPut(L"Bcm_ShutRc", REG_QWORD, &log, sizeof(log));
}

/* ---------------- log (PepFlushLocked, PASSIVE) ---------------- */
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
    PutU(Key, L"Bcm_Gate", gBcmGate);                        /* 3.0.0.36 */
    PutU(Key, L"Bcm_NoCurOk", gBcmNoCurOk);
    if (gBcmMode == 2) {                                     /* 3.0.0.40 */
        PutU(Key, L"Bcm_Ask", gBcmAsk);
        PutU(Key, L"Bcm_AskRc", gBcmAskRc);
        PutU(Key, L"Bcm_AskTmax", (ULONG)gBcmAskTmax);       /* 3.0.0.42, C*10: tick of the answer; 0x7FFFFFFF -- the answer was not judged yet / no median */
        PutU(Key, L"Bcm_AskTmed", (ULONG)gBcmAskTmed);       /* median of the last three ticks */
        PutU(Key, L"Bcm_AskTmin", (ULONG)gBcmAskTmin);       /* Bcm_ColdMin at the same moment */
        PutU(Key, L"Bcm_ColdMin", (ULONG)gBcmColdMin);       /* C*10; 0x7FFFFFFF -- no data */
        PutU(Key, L"Bcm_ColdT", gBcmColdT);
        PutU(Key, L"Bcm_StopNow", (ULONG)gBcmStopNow);
        PutU(Key, L"Bcm_StopErr", gBcmStopErr);
        PutU(Key, L"Bcm_HeldN", gBcmSt.Z.HeldN);
    }
    if (gBcmDaily != 0) {                                    /* 3.0.0.43 */
        PutU(Key, L"Bcm_Daily", gBcmDaily);
        PutU(Key, L"Bcm_CableOk", gBcmCableOk);
        PutU(Key, L"Bcm_DayRc", gBcmDayRc);
        PutU(Key, L"Bcm_DayPrev", gBcmDayPrev);
        PutU(Key, L"Bcm_DayBadN", gBcmDayBad);
        if (gBcmSig.Magic != 0) PutB(Key, L"Bcm_DaySig", &gBcmSig, sizeof(gBcmSig));
    }
    if (gBcmLvlSeen != 0) PutU(Key, L"Bcm_LvlMax", gBcmLvlMax);
    if (gBcmGapN != 0 || gBcmSlept != 0) {                   /* 3.0.0.44, modes 1 and 2 */
        PutU(Key, L"Bcm_GapN", gBcmGapN);
        PutU(Key, L"Bcm_GapMax", gBcmGapMax);                /* ms */
    }
    if (gBcmSlept != 0) {
        PutU(Key, L"Bcm_Slept", gBcmSlept);
        PutU(Key, L"Bcm_MissN", gBcmMissN);                  /* how often 0x28 was taken as missed */
        PutU(Key, L"Bcm_SlpTook", gBcmSlpTook);              /* ms from the tick that noticed the sign to the accepted floor */
    }
    if (gBcmWakeUp != 0) {                                   /* 3.0.0.45 */
        PutU(Key, L"Bcm_WakeUp", gBcmWakeUp);
        PutU(Key, L"Bcm_UpN", gBcmUpN);
        PutU(Key, L"Bcm_UpRc", gBcmUpRc);
    }
    if (gBcmFlr != 0 || gBcmFlrRc != 0) {                    /* 3.0.0.45 */
        PutU(Key, L"Bcm_FlrRc", gBcmFlrRc);
        PutU(Key, L"Bcm_FlrTook", gBcmFlrTook);              /* ms from the request to the latch */
    }
    if (gBcmOffLvl != 0) PutU(Key, L"Bcm_OffLvl", gBcmOffLvl);           /* 3.0.0.44 */
    if (gBcmBy != 0) {                                       /* 3.0.0.39: without the bypass the set of values is as in 3.0.0.38 */
        PutU(Key, L"Bcm_Bypass", gBcmBy);
        if (gBcmDryDone) PutB(Key, L"Bcm_V39D", &gBcmDry.Y, sizeof(gBcmDry.Y));
        if (gBcmLive) PutB(Key, L"Bcm_V39L", &gBcmSt.Y, sizeof(gBcmSt.Y));
    }
    if (gBcmDryDone) {
        PutB(Key, L"Bcm_Dry", &gBcmDry.P, sizeof(gBcmDry.P));
        PutB(Key, L"Bcm_V17D", &gBcmDry.X, sizeof(gBcmDry.X));
    }
    if (gBcmLive) {
        PutU(Key, L"Bcm_Hw", gBcmSt.P.Hw);
        PutB(Key, L"Bcm_St", &gBcmSt.P, sizeof(gBcmSt.P));
        PutB(Key, L"Bcm_V17L", &gBcmSt.X, sizeof(gBcmSt.X));
    }
}

#endif /* PIPAPEP_BCM_H */
