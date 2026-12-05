/*
 * chgcore.h -- pipachg decision core (pure C, no WDK; built by the KMDF driver and by the host tests).
 *
 * pipachg = upper filter on PEXT (ACPI\QCOM25CE, qcpmicext8250) of the Xiaomi Pad 6 (SM8250, PM8150B SID 2).
 * Spec: the A3 design notes (A3, rev own 04.12.2026). The filter never writes PMIC registers itself:
 *   - it rewrites fields of the requests qcbattmngr sends to qcpmicext (0x801B0FA0 p[3], 0x801B0FD0 p[3]);
 *   - own requests in the LOWERING direction (any time after arming), ChgOwnIoctlAllowed():
 *       FD0 {1,1,1,0}            (USB 900 mode, HC off)
 *       FE4 {1, b4=1, b5=1}      (USBIN + DCIN suspend; emergency, after 2 failed FD0)
 *   - owner variant A: ONE raise per boot after arming, ChgOwnRaiseAllowed() + budget 2:
 *       FA0 {1, FCC, FV, 9, DcIcl} (FCC/FV/DcIcl = last qcbattmngr FA0, FV must encode to 0x48) -> 0x1370 = 0x28
 *       FD0 {1,1,1,1}            (HC) only after readback 0x1370 <= 0x28 and every gate
 *   - it reads PMIC registers only through 0x80110FAC (\\.\QCOMPMIC, index 2), whitelist ChgReadAllowed().
 * The PMIC write IOCTL of qcpmic is not named anywhere in this driver (CI scans the .sys for it).
 */
#ifndef PIPACHG_CHGCORE_H
#define PIPACHG_CHGCORE_H

/* km/crt has no stdint.h: own fixed-size types (unsigned int is 32 bit on LLP64 and LP64) */
typedef unsigned char  chg_u8;
typedef unsigned short chg_u16;
typedef unsigned int   chg_u32;

#define CHG_STATIC_ASSERT(c, name) typedef char chg_sa_##name[(c) ? 1 : -1]

/* ---- IOCTL codes (all METHOD_BUFFERED) ---- */
#define CHG_IOCTL_FA0        0x801B0FA0u  /* qcbattmngr -> qcpmicext: {1, FCC, FV, ICL, DcIcl}, 20 B */
#define CHG_IOCTL_FD0        0x801B0FD0u  /* {1, override, usb51, hc}, 16 B */
#define CHG_IOCTL_FE4        0x801B0FE4u  /* {1, b4 usbin suspend, b5 dcin suspend} */
#define CHG_IOCTL_FB4        0x801B0FB4u  /* plugin status: out ULONG[0]=0x1310 b4, [2]=0/0x6D */
#define CHG_IOCTL_PMIC_READ  0x80110FACu  /* \\.\QCOMPMIC read byte: in {2, addr}, out {byte, status} */
#define CHG_PMIC_INDEX       2u

#define CHG_FA0_MIN_LEN 20u
#define CHG_FD0_MIN_LEN 16u
#define CHG_OWN_FD0_LEN 16u
#define CHG_OWN_FE4_LEN 8u
#define CHG_QCPMICEXT_ERR 0x6Du        /* out[0] of qcpmicext on a failed PMIC write */

/* qcpmicext encodes every FA0 field as (UINT8)(v * 1000) = (UINT8)(v * 232) (A1 1.3) */
#define CHG_ENCODE(v) ((chg_u8)(((chg_u32)(v)) * 232u))
#define CHG_ICL_CAP_CODE 0x28u         /* 0x1370 code 0x28 = 40 x 50 mA = 2000 mA */
#define CHG_ICL_PREIMAGE 9u            /* (9 * 232) & 0xFF = 0x28 */
#define CHG_FV_CODE      0x48u         /* 0x1070 = 3600 + 10 * 0x48 = 4320 mV (F1) */
#define CHG_ICL_USB900_CODE 0x12u      /* 0x1107 = 0x12 = 900 mA */

CHG_STATIC_ASSERT(CHG_ENCODE(CHG_ICL_PREIMAGE) == CHG_ICL_CAP_CODE, icl_preimage);
CHG_STATIC_ASSERT(3600 + 10 * CHG_FV_CODE <= 4350, float_cap_4350);
CHG_STATIC_ASSERT(CHG_ICL_CAP_CODE * 50 <= 2000, icl_cap_2000);

/*
 * 1.0.0.6: "3 A" mode, opt-in via Parameters\IclMa = 3000 (default 2000).
 * qcpmicext can only produce codes (p * 232) & 0xFF = multiples of 8 (232 = 8 * 29), and 0x1370 / 0x1061 are
 * 50 mA/step (smb5 usb_icl / fcc step_u 50000). So 3000 mA (0x3C) and 2500 mA (0x32) are NOT reachable via FA0:
 * the mode uses the largest reachable values under the hard caps: ICL 0x38 = 2800 mA (p = 19), FCC <= 0x30 =
 * 2400 mA (FccMa rounded down to a multiple of 400 mA). FV 0x48 is never changed.
 */
#define CHG_ICL_MAX_MA       3000u
#define CHG_FCC_MAX_MA       2500u
#define CHG_FCC_MIN_MA       400u
#define CHG_ICL_2A_MA        2000u
#define CHG_ICL3_PREIMAGE    19u           /* (19 * 232) & 0xFF = 0x38 = 2800 mA */
#define CHG_ICL3_CODE        0x38u
#define CHG_FCC_MAX_CODE     (CHG_FCC_MAX_MA / 50u)   /* 0x32: readback limit of 0x1061 */
#define CHG_ICL3_MA          (CHG_ICL3_CODE * 50u)    /* 2800: what IclMa = 3000 really programs */
#define CHG_MODE_UPS_MAX     3u            /* 2 -> 3 A switches per plug session */
#define CHG_MODE_SENDS_MAX   6u            /* own mode FA0 per plug session (ups + downs) */
CHG_STATIC_ASSERT(CHG_ENCODE(CHG_ICL3_PREIMAGE) == CHG_ICL3_CODE, icl3_preimage);
CHG_STATIC_ASSERT(CHG_ICL3_CODE * 50 <= CHG_ICL_MAX_MA, icl3_cap_3000);
CHG_STATIC_ASSERT(CHG_FCC_MAX_CODE * 50 <= CHG_FCC_MAX_MA, fcc_cap_2500);
CHG_STATIC_ASSERT(CHG_ICL3_CODE > CHG_ICL_CAP_CODE, icl3_above_2a);

/* ---- temperature (battery class IOCTL, 0.1 K) ---- */
/*
 * Battery temperature levels, "as in Android"; T from the Battery class IOCTL):
 *   <= 40.0 C "3 A" allowed (IclMa = 3000) | 40..43 C 2 A only | 43..45 C stock (HC off, back after cooling)
 *   > 45.0 C emergency stock (trip until replug) + hardware JEITA | < 10.0 C stock | no fresh T > 60 s stock.
 * Hysteresis: a level goes UP only when T <= threshold - 2 C (cold side: >= 10 + 2 C) has held >= 60 s;
 * a level goes DOWN at once.
 */
#define CHG_T_L3_MAX_DC      400       /* <= 40.0 C: 3 A */
#define CHG_T_L2_MAX_DC      430       /* <= 43.0 C: 2 A */
#define CHG_T_EMERG_DC       450       /* > 45.0 C: emergency (unchanged watchdog limit) */
#define CHG_T_RAISE_MIN_DC   100       /* < 10.0 C: stock */
#define CHG_T_HYST_DC        20        /* 2.0 C */
#define CHG_T_HOLD_S         60u       /* the up condition must hold this long */
CHG_STATIC_ASSERT(CHG_T_L3_MAX_DC < CHG_T_L2_MAX_DC, t_40_below_43);
CHG_STATIC_ASSERT(CHG_T_L2_MAX_DC < CHG_T_EMERG_DC, t_43_below_45);
CHG_STATIC_ASSERT(CHG_T_EMERG_DC == 450, t_emerg_45);
CHG_STATIC_ASSERT(CHG_T_HYST_DC == 20, t_hyst_2);
CHG_STATIC_ASSERT(CHG_T_RAISE_MIN_DC + CHG_T_HYST_DC < CHG_T_L3_MAX_DC - CHG_T_HYST_DC, t_bands_open);
#define CHG_T_MAX_AGE_S      60u       /* T missing > 60 s while HC = violation */
#define CHG_T_RAISE_AGE_S    30u       /* T used for a raise must be fresher than this */
#define CHG_T_POLL_S         10u

/* ---- watchdog / boot ---- */
#define CHG_BOOT_ATTEMPTS_MAX   3u     /* BootAttempts >= 3 before the increment -> not attached */
#define CHG_STABLE_RESET_S      600u   /* 10 min stable -> BootAttempts = 0 */
#define CHG_LOWER_RETRY_GAP_S   5u     /* no more than one lowering sequence per 5 s */
#define CHG_ARM_DELAY_S         120u   /* arming not before 120 s after boot (hive writable, SMSS done) */
#define CHG_RAISE_BUDGET        2u     /* own raise requests per plug session: one FA0 + one FD0 HC */
#define CHG_RAISE_MAX_PER_BOOT  10u    /* raise attempts per boot (all device instances, ThisBoot), then passive */
#define CHG_PLUG_DEBOUNCE_S     5u     /* cable stable >= 5 s before a raise */
#define CHG_RAISE_GAP_S         30u    /* >= 30 s between two raise attempts (flapping) */

/* boot decision (AddDevice reads only; BootAttempts++ happens at arming, see ChgArmDecide) */
#define CHG_BOOT_ATTACH 1
#define CHG_BOOT_SKIP   0              /* passive: filter is not attached, pure pass-through */

/* trip / log reasons (also written to the registry as LastTripReason) */
enum {
    CHG_R_NONE = 0,
    CHG_R_READ_1366 = 1, CHG_R_ICL = 2, CHG_R_ICL_STATUS = 3, CHG_R_FV = 4, CHG_R_PLUG = 5,
    CHG_R_RP = 6, CHG_R_APSD = 7, CHG_R_QC5V = 8, CHG_R_QCBIT = 9, CHG_R_JEITA = 10,
    CHG_R_THERM_MISSING = 11, CHG_R_HVDCP = 12, CHG_R_T_HOT = 13, CHG_R_T_COLD = 14,
    CHG_R_T_NONE = 15, CHG_R_UNPLUG_EVT = 16, CHG_R_DISABLED = 17, CHG_R_TRIPPED = 18,
    CHG_R_READ = 19, CHG_R_EXIT = 20, CHG_R_SEND = 21, CHG_R_NO_FA0 = 22, CHG_R_REPEAT_BOOT = 23, CHG_R_LIMIT = 24, CHG_R_DEBOUNCE = 25, CHG_R_RATE = 26,
    CHG_R_CFG = 27, CHG_R_MODE_DOWN = 28, CHG_R_FCC = 29, CHG_R_HC_OFF = 30, CHG_R_T_WARM = 31,
    CHG_R_T_EMERG = 34, CHG_R_QCB_FA0 = 35, CHG_R_T_HOLD = 36,
    CHG_R_NOHC_ICL_STATUS = 32, CHG_R_NOHC_FV = 33        /* log only: nothing to lower */
};

/* lowering results */
#define CHG_LOWER_OK        0          /* FD0 {1,1,1,0} sent and 0x1366 b0 == 0 read back */
#define CHG_LOWER_SUSPENDED 1          /* 2 failed FD0 -> FE4 suspend sent (status in LastFe4) */
#define CHG_LOWER_SKIPPED   2          /* rate limit */
#define CHG_LOWER_NOREAD    3          /* exit only: FD0 ok, 0x1366 unreadable -> LastExit1366 0xFFFF, no FE4 */

/* LastExitState codes */
#define CHG_EXIT_D3      3
#define CHG_EXIT_S4      4
#define CHG_EXIT_S5      5
#define CHG_EXIT_SHUTDOWN_IRP 0x10
#define CHG_EXIT_QUERY_S4 0x14
#define CHG_EXIT_QUERY_S5 0x15
#define CHG_EXIT_NO_READ 0xFFFFu      /* LastExit1366 when the readback is unavailable */
#define CHG_EXIT_NO_PMIC 0xFFFEu      /* LastExit1366: QCOMPMIC never opened, nothing sent on exit (R3) */

/* platform callbacks (KMDF: pipachg.c, host: test/chgtest.c). All return 0 on success. */
typedef struct CHG_OPS {
    void *Ctx;
    /* raw PMIC read through 0x80110FAC; called by the core only after ChgReadAllowed(addr) */
    int (*Read)(void *ctx, chg_u32 addr, chg_u8 *val);
    /* own request to the lower stack (qcpmicext); called only after ChgOwnIoctlAllowed();
       *out0 = first ULONG of the output (0 = ok, 0x6D = PMIC write failed) */
    int (*Send)(void *ctx, chg_u32 code, const chg_u8 *in, chg_u32 inLen, chg_u32 *out0);
    void (*Log)(void *ctx, chg_u32 ev, chg_u32 a, chg_u32 b);
} CHG_OPS;

typedef struct CHG_STATE {
    int Enabled;              /* Parameters\Enabled (INF default 0) */
    int Tripped;              /* no HC until the end of the boot */
    int OurHc;                /* filter set FD0 p[3]=1 (not yet lowered with a confirmed readback) */
    int LastHcSeen;           /* 0x1366 b0 at the last successful read */
    int Fa0Capped;            /* last FA0 had p[3] = preimage and completed with out[0] == 0 */
    int FvOk;                 /* last FA0 p[2] encodes to 0x48 */
    int Suspended;            /* own FE4 sent */
    int UnplugEvent;          /* from 0x801B0FB4 completion */
    int QcpmicStarted;        /* D0Entry done */
    int TempValid;
    int TempDeciC;
    chg_u32 TempTime;
    chg_u32 Now;              /* seconds, monotonic */
    chg_u32 StartTime;
    chg_u32 LastLowerTime;
    int HaveLowered;
    chg_u32 Errors;           /* own IOCTL / PMIC read / forwarded FA0,FD0 failures */
    chg_u32 Trips;            /* lowerings for a violation (blocks the BootAttempts reset) */
    chg_u32 Unplugs;          /* lowerings because the cable went away (not a trip) */
    chg_u32 TripReason;
    chg_u32 Raises;
    chg_u32 LowerFd0Fails;
    int LastFe4;              /* Send() result of the emergency FE4, -1 none */
    int LastFd0;              /* result of the last own FD0 (0 ok), 1 = none sent */
    int ResetDone;            /* BootAttempts reset after 10 min */
    chg_u32 NoHcAlarms;
    /* arming (P1): until Armed the filter is a pure pass-through (no rewrite, no reads, no own requests) */
    int Armed;
    int ArmRefused;           /* BootAttempts >= 3 at arming time */
    chg_u32 ArmTime;
    chg_u32 ErrorsAtArm;
    /* raise per plug session, (1.0.0.4): one attempt per cable connection, own FA0 then own FD0 HC */
    int Plugged;              /* 0x1310 b4 as tracked by the watchdog (session open) */
    chg_u32 PlugSince;        /* session start (cable seen plugged) */
    int OneShotDone;          /* the raise attempt of THIS plug session is spent */
    chg_u32 OneShotReason;    /* CHG_R_* why the last attempt did not raise, 0 = raised */
    chg_u32 RaiseSends;       /* own raise requests in this session (<= CHG_RAISE_BUDGET) */
    chg_u32 RaiseAttempts;    /* attempts this boot (carried over a repeat AddDevice via ThisBoot) */
    chg_u32 LastAttemptTime;
    int HaveAttempted;
    int LimitLogged;
    /* 3 A mode (1.0.0.6) */
    int Cfg3A;                /* Parameters\IclMa == 3000 */
    chg_u32 CfgFccPre;        /* FA0 p[1] preimage for FccMa in 3 A, 0 = qcbattmngr's FCC */
    chg_u32 CfgIclMa, CfgFccMa, CfgRejects;
    int Mode3;                /* own 3 A FA0 applied and read back in this session */
    int Icl3Dirty;            /* 0x1370 may be 0x38 (3 A FA0 sent, not yet back to 0x28): restore on any exit from 3 A */
    int PendFa0From3;         /* qcbattmngr FA0 in flight while in 3 A: Mode3 drops in ChgOnFa0Done */
    chg_u32 Restores, RestoreFails;
    chg_u32 ModeUps;          /* 2 -> 3 A switches in this session */
    chg_u32 ModeSends;        /* own mode FA0 in this session */
    chg_u32 ModeDowns;
    /* temperature levels: 0 stock, 2, 3 */
    chg_u32 Level, LevelChanges, LastLevelFrom, LastLevelTo, LastLevelReason;
    int LastLevelT;
    int Cool2Ok, Cool3Ok;     /* up condition for 2 A / 3 A currently true (per sample) ... */
    chg_u32 Cool2Since, Cool3Since;   /* ... since */
    chg_u32 ThermalStocks;    /* thermal lowerings (not trips) */
    int Fa0Seen;              /* qcbattmngr FA0 observed (also before arming, read-only) */
    chg_u32 Fa0Fcc, Fa0Fv, Fa0Dc;
    /* request bookkeeping between OnFa0/OnFd0 and their *Done */
    int PendFa0Rewritten;
    int PendFd0Hc;
} CHG_STATE;

typedef struct CHG_EXIT_RESULT {
    int Fd0Status;            /* Send() result of the own FD0 (0 ok), or 1 = not sent */
    chg_u32 Reg1366;          /* final readback, CHG_EXIT_NO_READ if unavailable */
    int Lower;                /* CHG_LOWER_* or -1 = not needed */
} CHG_EXIT_RESULT;

#ifdef __cplusplus
extern "C" {
#endif

void   ChgInit(CHG_STATE *st, int enabled, chg_u32 now);

/* policy gates (pure) */
int    ChgReadAllowed(chg_u32 addr);
int    ChgOwnIoctlAllowed(chg_u32 code, const chg_u8 *in, chg_u32 inLen);
int    ChgOwnRaiseAllowed(chg_u32 code, const chg_u8 *in, chg_u32 inLen);
int    ChgBootDecide(chg_u32 bootAttempts, chg_u32 noAttach);      /* AddDevice: read only, no increment */
int    ChgArmDue(const CHG_STATE *st, chg_u32 now, int batteryPresent);
/* repeatBoot = Parameters\\ThisBoot (volatile) already existed: a second device instance in the same boot
   (pnputil update, disable/enable, rebalance) -> no increment; RaiseAttempts continues from priorAttempts */
int    ChgArmDecide(chg_u32 bootAttempts, int repeatBoot, chg_u32 *newAttempts);   /* 1 = arm (persist newAttempts first) */
void   ChgSetArmed(CHG_STATE *st, int armed, int repeatBoot, chg_u32 priorAttempts, chg_u32 now);
/* Enabled (INF 1, overwritten on install) and UserOff (owner's switch, never touched by the INF): both live */
int    ChgEffectiveEnabled(chg_u32 enabled, chg_u32 userOff);
int    ChgFb4IsUnplug(int ok, const chg_u8 *out, chg_u32 outLen);

/* requests from qcbattmngr / PTCC, called under the serialisation lock; buffers are rewritten in place */
void   ChgOnFa0(CHG_STATE *st, chg_u8 *buf, chg_u32 len);
void   ChgOnFa0Done(CHG_STATE *st, int ok, chg_u32 out0);
void   ChgOnFd0(CHG_STATE *st, const CHG_OPS *ops, chg_u8 *buf, chg_u32 len);
void   ChgOnFd0Done(CHG_STATE *st, int ok, chg_u32 out0);

/* raise gates (reads only); 1 = HC may be enabled now */
int    ChgRaiseGates(CHG_STATE *st, const CHG_OPS *ops, chg_u32 *why);
/* IclMa / FccMa read live (like Enabled). IclMa not in {2000, 3000} -> 2000 + log; FccMa 0 = qcbattmngr's FCC,
   outside [400, 2500] -> p[1] unchanged + log. Returns 1 if something was rejected. */
int    ChgSetConfig(CHG_STATE *st, const CHG_OPS *ops, chg_u32 iclMa, chg_u32 fccMa);
chg_u32 ChgFccPreimage(chg_u32 fccMa);
/* effective values of the configuration (reported in the registry): IclMa 3000 -> 2800, FccMa 2500 -> 2400, 0 = stock */
void   ChgCfgEffective(const CHG_STATE *st, chg_u32 *iclMa, chg_u32 *fccMa);

/* temperature from the battery class (ok=0 -> nothing new) */
void   ChgTempUpdate(CHG_STATE *st, int ok, chg_u32 deciK, chg_u32 now);

/* watchdog tick (1 s); returns 1 if BootAttempts must be reset now (10 min stable) */
int    ChgWatchdogTick(CHG_STATE *st, const CHG_OPS *ops, chg_u32 now);
void   ChgSetEnabled(CHG_STATE *st, const CHG_OPS *ops, int enabled);
void   ChgNoteUnplug(CHG_STATE *st);

/* lowering: FD0 {1,1,1,0} + readback, twice, then FE4 suspend */
int    ChgLower(CHG_STATE *st, const CHG_OPS *ops, chg_u32 reason, int force);

/* D0Exit / shutdown / query S4-S5 */
void   ChgOnExit(CHG_STATE *st, const CHG_OPS *ops, CHG_EXIT_RESULT *res);

#ifdef __cplusplus
}
#endif
#endif /* PIPACHG_CHGCORE_H */
