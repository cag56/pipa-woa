/*
 * chgcore.c -- pipachg decision core (pure C, see chgcore.h). No WDK, no CRT calls.
 * Every PMIC access goes through ChgRd (whitelist), every own request through ChgSendOwn (lowering only).
 */
#include "chgcore.h"

/* ---------------------------------------------------------------- helpers */
static chg_u32 Get32(const chg_u8 *b, chg_u32 off)
{
    return (chg_u32)b[off] | ((chg_u32)b[off + 1] << 8) | ((chg_u32)b[off + 2] << 16) | ((chg_u32)b[off + 3] << 24);
}

static void Put32(chg_u8 *b, chg_u32 off, chg_u32 v)
{
    b[off] = (chg_u8)v; b[off + 1] = (chg_u8)(v >> 8); b[off + 2] = (chg_u8)(v >> 16); b[off + 3] = (chg_u8)(v >> 24);
}

static void Log(const CHG_OPS *ops, chg_u32 ev, chg_u32 a, chg_u32 b)
{
    if (ops && ops->Log) ops->Log(ops->Ctx, ev, a, b);
}

/* registers the filter may read (0x80110FAC only). Nothing in 0x17xx (PDPHY) or 0x44xx (FG MEM_IF). */
static const chg_u16 kReadWhitelist[] = {
    0x1061, 0x1070, 0x1090, 0x1098, 0x1099, 0x109A, 0x109B, 0x1107, 0x1108, 0x1210,
    0x1307, 0x1308, 0x1309, 0x1310, 0x1362, 0x1366, 0x1370, 0x150B, 0x1506
};

int ChgReadAllowed(chg_u32 addr)
{
    chg_u32 i;
    for (i = 0; i < sizeof(kReadWhitelist) / sizeof(kReadWhitelist[0]); i++)
        if (kReadWhitelist[i] == addr) return 1;
    return 0;
}

static int ChgRd(CHG_STATE *st, const CHG_OPS *ops, chg_u32 addr, chg_u8 *v)
{
    *v = 0xFF;
    if (!ChgReadAllowed(addr) || !ops || !ops->Read) { st->Errors++; return -1; }
    if (ops->Read(ops->Ctx, addr, v) != 0) { st->Errors++; *v = 0xFF; return -1; }
    return 0;
}

/*
 * The only own requests: FD0 {1,1,1,0} (USB mode, HC off) and FE4 {1, b4=1, b5=1} (suspend ON).
 * FE4 with b4 == 0 or b5 == 0 would lift a suspend -> never allowed (only qcbattmngr does that).
 */
int ChgOwnIoctlAllowed(chg_u32 code, const chg_u8 *in, chg_u32 inLen)
{
    if (!in) return 0;
    if (code == CHG_IOCTL_FD0)
        return inLen == CHG_OWN_FD0_LEN && Get32(in, 0) == 1 && Get32(in, 4) == 1 && Get32(in, 8) == 1 && Get32(in, 12) == 0;
    if (code == CHG_IOCTL_FE4)
        return inLen == CHG_OWN_FE4_LEN && Get32(in, 0) == 1 && in[4] == 1 && in[5] == 1 && in[6] == 0 && in[7] == 0;
    return 0;
}

/* owner variant A: the one-shot raise requests. FA0 only with the 2000 mA preimage and FV 0x48, FD0 only {1,1,1,1}. */
int ChgOwnRaiseAllowed(chg_u32 code, const chg_u8 *in, chg_u32 inLen)
{
    if (!in) return 0;
    if (code == CHG_IOCTL_FA0)
        return inLen == CHG_FA0_MIN_LEN && Get32(in, 0) == 1 &&
               (Get32(in, 12) == CHG_ICL_PREIMAGE || Get32(in, 12) == CHG_ICL3_PREIMAGE) &&
               CHG_ENCODE(Get32(in, 8)) == CHG_FV_CODE && CHG_ENCODE(Get32(in, 4)) <= CHG_FCC_MAX_CODE;
    if (code == CHG_IOCTL_FD0)
        return inLen == CHG_OWN_FD0_LEN && Get32(in, 0) == 1 && Get32(in, 4) == 1 && Get32(in, 8) == 1 && Get32(in, 12) == 1;
    return 0;
}

static int ChgSendOwn(CHG_STATE *st, const CHG_OPS *ops, chg_u32 code, const chg_u8 *in, chg_u32 inLen)
{
    chg_u32 out0 = 0xFFFFFFFFu;
    int r;
    if (!st->Armed) return -1;                                  /* pass-through until armed */
    if (!ChgOwnIoctlAllowed(code, in, inLen) || !ops || !ops->Send) { st->Errors++; return -1; }
    r = ops->Send(ops->Ctx, code, in, inLen, &out0);
    if (r != 0 || out0 != 0) { st->Errors++; return r != 0 ? r : (int)out0; }
    return 0;
}

/* own mode FA0 (2 <-> 3 A) within a plug session: separate per-session budget */
static int ChgSendMode(CHG_STATE *st, const CHG_OPS *ops, const chg_u8 *in, chg_u32 inLen)
{
    chg_u32 out0 = 0xFFFFFFFFu;
    int r;
    if (!st->Armed || st->Tripped || st->Suspended || !st->OurHc || st->ModeSends >= CHG_MODE_SENDS_MAX) return -1;
    if (!ChgOwnRaiseAllowed(CHG_IOCTL_FA0, in, inLen) || !ops || !ops->Send) { st->Errors++; return -1; }
    st->ModeSends++;
    r = ops->Send(ops->Ctx, CHG_IOCTL_FA0, in, inLen, &out0);
    if (r != 0 || out0 != 0) { st->Errors++; return r != 0 ? r : (int)out0; }
    return 0;
}

static int ChgSendRaise(CHG_STATE *st, const CHG_OPS *ops, chg_u32 code, const chg_u8 *in, chg_u32 inLen)
{
    chg_u32 out0 = 0xFFFFFFFFu;
    int r;
    if (!st->Armed || !st->Enabled || st->Tripped || st->Suspended || st->RaiseSends >= CHG_RAISE_BUDGET ||
        st->RaiseAttempts > CHG_RAISE_MAX_PER_BOOT) return -1;
    if (!ChgOwnRaiseAllowed(code, in, inLen) || !ops || !ops->Send) { st->Errors++; return -1; }
    st->RaiseSends++;
    r = ops->Send(ops->Ctx, code, in, inLen, &out0);
    if (r != 0 || out0 != 0) { st->Errors++; return r != 0 ? r : (int)out0; }
    return 0;
}

static void BuildFd0Lower(chg_u8 b[CHG_OWN_FD0_LEN])
{
    Put32(b, 0, 1); Put32(b, 4, 1); Put32(b, 8, 1); Put32(b, 12, 0);
}

static void BuildFe4Suspend(chg_u8 b[CHG_OWN_FE4_LEN])
{
    Put32(b, 0, 1); b[4] = 1; b[5] = 1; b[6] = 0; b[7] = 0;
}

/* ---------------------------------------------------------------- init / boot */
void ChgInit(CHG_STATE *st, int enabled, chg_u32 now)
{
    chg_u8 *p = (chg_u8 *)st;
    chg_u32 i;
    for (i = 0; i < sizeof(*st); i++) p[i] = 0;
    st->Enabled = enabled ? 1 : 0;
    st->Now = now;
    st->StartTime = now;
    st->LastFe4 = -1;
    st->LastFd0 = 1;
}

/* AddDevice (boot-start, hive not writable before SMSS): only read and decide, never increment here */
int ChgBootDecide(chg_u32 bootAttempts, chg_u32 noAttach)
{
    if (noAttach == 1 || bootAttempts >= CHG_BOOT_ATTEMPTS_MAX) return CHG_BOOT_SKIP;
    return CHG_BOOT_ATTACH;
}

int ChgArmDue(const CHG_STATE *st, chg_u32 now, int batteryPresent)
{
    return !st->Armed && !st->ArmRefused && now >= CHG_ARM_DELAY_S && batteryPresent;
}

/* at arming: BootAttempts++ (caller persists + ZwFlushKey BEFORE ChgSetArmed); >= 3 before the increment -> refuse */
int ChgArmDecide(chg_u32 bootAttempts, int repeatBoot, chg_u32 *newAttempts)
{
    if (bootAttempts >= CHG_BOOT_ATTEMPTS_MAX) { *newAttempts = bootAttempts; return 0; }
    *newAttempts = repeatBoot ? bootAttempts : bootAttempts + 1;     /* one increment per boot, not per device */
    return 1;
}

void ChgSetArmed(CHG_STATE *st, int armed, int repeatBoot, chg_u32 priorAttempts, chg_u32 now)
{
    if (!armed) { st->ArmRefused = 1; return; }
    /* the per-boot limit counts every device instance of this boot */
    st->RaiseAttempts = repeatBoot ? priorAttempts : 0;
    if (repeatBoot) st->OneShotReason = CHG_R_REPEAT_BOOT;
    st->Armed = 1;
    st->ArmTime = now;
    st->ErrorsAtArm = st->Errors;
}

chg_u32 ChgFccPreimage(chg_u32 fccMa)
{
    chg_u32 code, p;
    if (fccMa < CHG_FCC_MIN_MA || fccMa > CHG_FCC_MAX_MA) return 0;
    code = (fccMa / 50u) & ~7u;                       /* reachable codes are multiples of 8 */
    for (p = 1; p < 32; p++)
        if (CHG_ENCODE(p) == code) return p;
    return 0;
}

int ChgSetConfig(CHG_STATE *st, const CHG_OPS *ops, chg_u32 iclMa, chg_u32 fccMa)
{
    int bad = 0;
    chg_u32 pre = 0;
    if (iclMa != CHG_ICL_2A_MA && iclMa != CHG_ICL_MAX_MA) bad = 1;
    if (fccMa != 0) { pre = ChgFccPreimage(fccMa); if (!pre) bad = 1; }
    if (bad && (iclMa != st->CfgIclMa || fccMa != st->CfgFccMa)) { st->CfgRejects++; Log(ops, 8, CHG_R_CFG, iclMa); }
    st->CfgIclMa = iclMa;
    st->CfgFccMa = fccMa;
    st->Cfg3A = iclMa == CHG_ICL_MAX_MA;
    st->CfgFccPre = pre;
    return bad;
}

void ChgCfgEffective(const CHG_STATE *st, chg_u32 *iclMa, chg_u32 *fccMa)
{
    *iclMa = st->Cfg3A ? CHG_ICL3_MA : CHG_ICL_2A_MA;
    *fccMa = st->CfgFccPre ? (chg_u32)CHG_ENCODE(st->CfgFccPre) * 50u : 0;
}

int ChgEffectiveEnabled(chg_u32 enabled, chg_u32 userOff)
{
    return enabled == 1 && userOff != 1;
}

/* 0x801B0FB4 output: ULONG[0] = 0x1310 b4 (USBIN plugin), ULONG[2] = 0 or 0x6D. Unknown -> unplugged. */
int ChgFb4IsUnplug(int ok, const chg_u8 *out, chg_u32 outLen)
{
    if (!ok || !out || outLen < 12) return 1;
    if (Get32(out, 8) == CHG_QCPMICEXT_ERR) return 1;
    return Get32(out, 0) == 0;
}

/* ---------------------------------------------------------------- temperature */
void ChgTempUpdate(CHG_STATE *st, int ok, chg_u32 deciK, chg_u32 now)
{
    st->Now = now;
    if (!ok) return;                                  /* age decides */
    if (deciK < 2231 || deciK > 3731) return;         /* -50..+100 C plausibility */
    {
        int t = (int)deciK - 2731, c2, c3;
        /* hysteresis hold: restarts after a gap of samples > 60 s or when the condition breaks */
        if (st->TempValid && now - st->TempTime > CHG_T_MAX_AGE_S) { st->Cool2Ok = 0; st->Cool3Ok = 0; }
        c2 = t >= CHG_T_RAISE_MIN_DC + CHG_T_HYST_DC && t <= CHG_T_L2_MAX_DC - CHG_T_HYST_DC;
        c3 = t >= CHG_T_RAISE_MIN_DC + CHG_T_HYST_DC && t <= CHG_T_L3_MAX_DC - CHG_T_HYST_DC;
        if (!c2) st->Cool2Ok = 0; else if (!st->Cool2Ok) { st->Cool2Ok = 1; st->Cool2Since = now; }
        if (!c3) st->Cool3Ok = 0; else if (!st->Cool3Ok) { st->Cool3Ok = 1; st->Cool3Since = now; }
        st->TempValid = 1;
        st->TempDeciC = t;
        st->TempTime = now;
    }
}

static int TempFresh(const CHG_STATE *st, chg_u32 maxAge)
{
    return st->TempValid && (st->Now - st->TempTime) <= maxAge;
}

/* up condition (2 A: 12..41 C, 3 A: 12..38 C) held >= 60 s on fresh samples */
static int TempHeld(const CHG_STATE *st, int ok, chg_u32 since)
{
    return ok && TempFresh(st, CHG_T_RAISE_AGE_S) && (st->TempTime - since) >= CHG_T_HOLD_S;   /* first..last sample */
}

static void NoteLevel(CHG_STATE *st, chg_u32 to, chg_u32 reason)
{
    if (st->Level == to) return;
    st->LastLevelFrom = st->Level;
    st->LastLevelTo = to;
    st->Level = to;
    st->LastLevelT = st->TempValid ? st->TempDeciC : 0x7FFF;
    st->LastLevelReason = reason;
    st->LevelChanges++;
}

/* ---------------------------------------------------------------- raise gates */
static chg_u8 IclLimit(const CHG_STATE *st) { return st->Mode3 ? CHG_ICL3_CODE : CHG_ICL_CAP_CODE; }

int ChgRaiseGates(CHG_STATE *st, const CHG_OPS *ops, chg_u32 *why)
{
    chg_u8 v, h, l;
    *why = CHG_R_NONE;
    if (!st->Enabled)  { *why = CHG_R_DISABLED; return 0; }
    if (st->Tripped || st->Suspended) { *why = CHG_R_TRIPPED; return 0; }
    if (!st->Fa0Capped) { *why = CHG_R_ICL; return 0; }
    if (!st->FvOk)      { *why = CHG_R_FV; return 0; }
    if (!TempFresh(st, CHG_T_RAISE_AGE_S)) { *why = CHG_R_T_NONE; return 0; }
    if (st->TempDeciC > (st->Mode3 ? CHG_T_L3_MAX_DC : CHG_T_L2_MAX_DC)) { *why = CHG_R_T_HOT; return 0; }
    if (st->TempDeciC < CHG_T_RAISE_MIN_DC) { *why = CHG_R_T_COLD; return 0; }

    /* ICL ceiling first: 0 < 0x1370 <= 0x28 */
    if (ChgRd(st, ops, 0x1370, &v) || v == 0 || v > IclLimit(st)) { *why = CHG_R_ICL; return 0; }
    if (ChgRd(st, ops, 0x1070, &v) || v != CHG_FV_CODE) { *why = CHG_R_FV; return 0; }
    if (ChgRd(st, ops, 0x1061, &v) || v > CHG_FCC_MAX_CODE) { *why = CHG_R_FCC; return 0; }
    /* cable: USBIN plugin, CC attached, sink */
    if (ChgRd(st, ops, 0x1310, &v) || !(v & 0x10)) { *why = CHG_R_PLUG; return 0; }
    if (ChgRd(st, ops, 0x150B, &v) || !(v & 0x01) || (v & 0x40)) { *why = CHG_R_PLUG; return 0; }
    /* source: Rp-3.0A only, APSD = DCP only (no QC2/QC3/float/CDP/SDP), 5 V */
    if (ChgRd(st, ops, 0x1506, &v) || (v & 0x7F) != 0x02) { *why = CHG_R_RP; return 0; }
    if (ChgRd(st, ops, 0x1308, &v) || (v & 0x7F) != 0x08) { *why = CHG_R_APSD; return 0; }
    if (ChgRd(st, ops, 0x1307, &v) || (v & 0x02)) { *why = CHG_R_QCBIT; return 0; }
    if (ChgRd(st, ops, 0x1309, &v) || v != 0x01) { *why = CHG_R_QC5V; return 0; }
    if (ChgRd(st, ops, 0x1362, &v) || (v & 0x04)) { *why = CHG_R_HVDCP; return 0; }
    /* hardware JEITA on, thermistor present, hard thresholds programmed */
    if (ChgRd(st, ops, 0x1090, &v) || !(v & 0x10)) { *why = CHG_R_JEITA; return 0; }
    if (ChgRd(st, ops, 0x1210, &v) || (v & 0x10)) { *why = CHG_R_THERM_MISSING; return 0; }
    if (ChgRd(st, ops, 0x1098, &h) || ChgRd(st, ops, 0x1099, &l) ||
        ((h << 8) | l) == 0 || ((h << 8) | l) == 0xFFFF) { *why = CHG_R_JEITA; return 0; }
    if (ChgRd(st, ops, 0x109A, &h) || ChgRd(st, ops, 0x109B, &l) ||
        ((h << 8) | l) == 0 || ((h << 8) | l) == 0xFFFF) { *why = CHG_R_JEITA; return 0; }
    return 1;
}

/* ---------------------------------------------------------------- FA0 / FD0 rewrite */
void ChgOnFa0(CHG_STATE *st, chg_u8 *buf, chg_u32 len)
{
    st->PendFa0Rewritten = 0;
    if (!buf || len < CHG_FA0_MIN_LEN) { if (st->Armed && st->Enabled) st->Fa0Capped = 0; return; }
    /* observation only (also before arming): the one-shot FA0 repeats qcbattmngr's FCC/FV/DcIcl */
    st->Fa0Seen = 1;
    st->Fa0Fcc = Get32(buf, 4); st->Fa0Fv = Get32(buf, 8); st->Fa0Dc = Get32(buf, 16);
    if (!st->Armed) return;                           /* not armed: pure pass-through */
    if (!st->Enabled) return;                         /* Enabled=0: stock, pass-through */
    /* p[1] FCC, p[2] FV, p[4] DcIcl: unchanged. p[3] ICL: always the 2000 mA preimage. */
    st->FvOk = CHG_ENCODE(Get32(buf, 8)) == CHG_FV_CODE;
    Put32(buf, 12, CHG_ICL_PREIMAGE);
    st->PendFa0Rewritten = 1;
    /* qcbattmngr's FA0 never gets 3 A: back to 2 A once it has completed (until then 0x1370 may still read 0x38) */
    st->PendFa0From3 = st->Mode3;
}

void ChgOnFa0Done(CHG_STATE *st, int ok, chg_u32 out0)
{
    if (!ok || out0 != 0) st->Errors++;
    if (st->PendFa0Rewritten) st->Fa0Capped = (ok && out0 == 0);
    if (st->PendFa0Rewritten && st->PendFa0From3 && ok && out0 == 0) {
        st->Mode3 = 0;
        st->Icl3Dirty = 0;
        NoteLevel(st, 2, CHG_R_QCB_FA0);
    }
    st->PendFa0From3 = 0;
    st->PendFa0Rewritten = 0;
}

void ChgOnFd0(CHG_STATE *st, const CHG_OPS *ops, chg_u8 *buf, chg_u32 len)
{
    chg_u32 why = 0;
    st->PendFd0Hc = 0;
    if (!st->Armed) return;                                       /* not armed: pure pass-through */
    if (!st->Enabled || !buf || len < CHG_FD0_MIN_LEN) return;   /* stock / malformed: unchanged */
    if (Get32(buf, 4) == 0) {
        /* PTCC protection request {1,0,1,0}: never raised. An HC bit from p[1]==0 is only lowered. */
        if (Get32(buf, 12) != 0 && !ChgRaiseGates(st, ops, &why)) Put32(buf, 12, 0);
        st->PendFd0Hc = Get32(buf, 12) != 0;
        return;
    }
    /*
     * qcbattmngr {1,1,1,hc}: never a NEW raise (HC is switched on only by the filter's own per-session path).
     * If OUR HC of the current plug session is on and every gate still passes, HC is kept (p[3]=1) so that a
     * qcbattmngr parameter change does not silently drop it; otherwise HC off.
     */
    if (st->OurHc && st->Plugged && st->OneShotDone && ChgRaiseGates(st, ops, &why)) {
        Put32(buf, 12, 1);
        st->PendFd0Hc = 1;
        Log(ops, 7, 0, 0);
    } else {
        Put32(buf, 12, 0);
        Log(ops, 2, why, 0);
    }
}

void ChgOnFd0Done(CHG_STATE *st, int ok, chg_u32 out0)
{
    if (!ok || out0 != 0) st->Errors++;
    if (st->PendFd0Hc) st->OurHc = 1;     /* even on failure: state unknown, the watchdog verifies */
    st->PendFd0Hc = 0;
}

/* ---------------------------------------------------------------- lowering */
/*
 * Z2: leaving 3 A by any path (lowering, Enabled=0/UserOff, HC dropped by others, exit) leaves 0x1370 = 0x38, which
 * a later stock FD0 HC=1 would use (2800 mA). Restore 2 A: own FA0 {1, qcbattmngr FCC, FV, 9, DcIcl} + readback.
 * Only lowers 0x1370, so it is allowed also with Enabled=0 / UserOff; one attempt per 3 A episode.
 */
static int ChgSendRestore(CHG_STATE *st, const CHG_OPS *ops, const chg_u8 *in, chg_u32 inLen)
{
    chg_u32 out0 = 0xFFFFFFFFu;
    int r;
    if (!st->Armed || Get32(in, 12) != CHG_ICL_PREIMAGE) return -1;
    if (!ChgOwnRaiseAllowed(CHG_IOCTL_FA0, in, inLen) || !ops || !ops->Send) { st->Errors++; return -1; }
    r = ops->Send(ops->Ctx, CHG_IOCTL_FA0, in, inLen, &out0);
    if (r != 0 || out0 != 0) { st->Errors++; return r != 0 ? r : (int)out0; }
    return 0;
}

static void ChgRestore2A(CHG_STATE *st, const CHG_OPS *ops)
{
    chg_u8 fa0[CHG_FA0_MIN_LEN], v;
    if (!st->Icl3Dirty && !st->Mode3) return;
    st->Icl3Dirty = 0;
    st->Mode3 = 0;
    st->Restores++;
    Put32(fa0, 0, 1); Put32(fa0, 4, st->Fa0Fcc); Put32(fa0, 8, st->Fa0Fv); Put32(fa0, 12, CHG_ICL_PREIMAGE); Put32(fa0, 16, st->Fa0Dc);
    if (ChgSendRestore(st, ops, fa0, sizeof(fa0)) != 0 || ChgRd(st, ops, 0x1370, &v) != 0 || v > CHG_ICL_CAP_CODE) {
        st->RestoreFails++;
        Log(ops, 9, CHG_R_ICL, 0x38);
    }
}

/*
 * thermal = 1: 43..45 C, < 10 C, no T): HC off like any lowering, but NOT a trip: the session may raise
 * again (2 A) after cooling, with hysteresis, the 30 s gap and the per-boot limit of 10 attempts.
 */
static int ChgLowerImpl(CHG_STATE *st, const CHG_OPS *ops, chg_u32 reason, int force, int thermal)
{
    chg_u8 fd0[CHG_OWN_FD0_LEN], fe4[CHG_OWN_FE4_LEN], v = 0xFF;
    int attempt;

    if (!st->Armed) return CHG_LOWER_SKIPPED;           /* pass-through until armed */
    if (!force && st->HaveLowered && (st->Now - st->LastLowerTime) < CHG_LOWER_RETRY_GAP_S)
        return CHG_LOWER_SKIPPED;
    st->HaveLowered = 1;
    st->LastLowerTime = st->Now;
    st->Mode3 = 0;
    NoteLevel(st, 0, reason);
    if (thermal) {
        st->OneShotDone = 0;                            /* the session may raise again after cooling */
        st->RaiseSends = 0;
    } else {
        st->Tripped = 1;                                /* no HC until the next plug session */
    }
    if (thermal) {
        st->ThermalStocks++;
    } else if (reason == CHG_R_UNPLUG_EVT || reason == CHG_R_PLUG) {
        st->Unplugs++;                                  /* P3: a normal cable unplug under HC is not a trip */
    } else {
        st->Trips++;
        st->TripReason = reason;
    }
    Log(ops, 3, reason, 0);

    BuildFd0Lower(fd0);
    for (attempt = 0; attempt < 2; attempt++) {
        st->LastFd0 = ChgSendOwn(st, ops, CHG_IOCTL_FD0, fd0, sizeof(fd0));
        if (st->LastFd0 == 0 &&
            ChgRd(st, ops, 0x1366, &v) == 0 && (v & 0x01) == 0) {
            st->OurHc = 0;
            st->LastHcSeen = 0;
            st->LowerFd0Fails = 0;
            ChgRestore2A(st, ops);
            return CHG_LOWER_OK;
        }
        st->LowerFd0Fails++;
    }
    /* 2 failed FD0: emergency USBIN + DCIN suspend (never the reverse) */
    BuildFe4Suspend(fe4);
    st->LastFe4 = ChgSendOwn(st, ops, CHG_IOCTL_FE4, fe4, sizeof(fe4));
    st->Suspended = 1;
    st->OurHc = 0;
    st->LastHcSeen = 0;
    Log(ops, 4, (chg_u32)st->LastFe4, reason);
    ChgRestore2A(st, ops);
    return CHG_LOWER_SUSPENDED;
}

int ChgLower(CHG_STATE *st, const CHG_OPS *ops, chg_u32 reason, int force)
{
    return ChgLowerImpl(st, ops, reason, force, 0);
}

/* thermal stock: no fresh T > 60 s, < 10 C, > 43 C (> 45 C is the emergency trip in HcViolation) */
static chg_u32 ThermalReason(const CHG_STATE *st)
{
    if (!TempFresh(st, CHG_T_MAX_AGE_S)) return CHG_R_T_NONE;
    if (st->TempDeciC < CHG_T_RAISE_MIN_DC) return CHG_R_T_COLD;
    if (st->TempDeciC > CHG_T_L2_MAX_DC) return CHG_R_T_HOT;
    return CHG_R_NONE;
}

void ChgSetEnabled(CHG_STATE *st, const CHG_OPS *ops, int enabled)
{
    enabled = enabled ? 1 : 0;
    if (st->Enabled && !enabled && (st->OurHc || st->LastHcSeen)) {
        st->Enabled = 0;
        (void)ChgLower(st, ops, CHG_R_DISABLED, 1);   /* lower first, then pass-through */
        return;
    }
    st->Enabled = enabled;
}

void ChgNoteUnplug(CHG_STATE *st)
{
    st->UnplugEvent = 1;
}

/* ---------------------------------------------------------------- watchdog */
static chg_u32 HcViolation(CHG_STATE *st, const CHG_OPS *ops)
{
    chg_u8 v;
    if (st->Tripped || st->Suspended) return CHG_R_TRIPPED;           /* no HC after a trip, from anyone */
    if (st->UnplugEvent) return CHG_R_UNPLUG_EVT;
    if (!st->Enabled && st->OurHc) return CHG_R_DISABLED;
    if (ChgRd(st, ops, 0x1370, &v) || v == 0 || v > IclLimit(st)) return CHG_R_ICL;
    if (ChgRd(st, ops, 0x1107, &v) || v > IclLimit(st)) return CHG_R_ICL_STATUS;
    if (ChgRd(st, ops, 0x1108, &v) || v > IclLimit(st)) return CHG_R_ICL_STATUS;
    if (ChgRd(st, ops, 0x1070, &v) || v != CHG_FV_CODE) return CHG_R_FV;
    if (ChgRd(st, ops, 0x1061, &v) || v > CHG_FCC_MAX_CODE) return CHG_R_FCC;
    if (ChgRd(st, ops, 0x1310, &v)) return CHG_R_READ;             /* read error: a trip (Errors), not an unplug */
    if (!(v & 0x10)) return CHG_R_PLUG;
    if (ChgRd(st, ops, 0x1506, &v) || (v & 0x7F) != 0x02) return CHG_R_RP;
    if (ChgRd(st, ops, 0x1308, &v) || (v & 0x7F) != 0x08) return CHG_R_APSD;
    if (ChgRd(st, ops, 0x1309, &v) || v != 0x01) return CHG_R_QC5V;
    if (ChgRd(st, ops, 0x1307, &v) || (v & 0x02)) return CHG_R_QCBIT;
    if (ChgRd(st, ops, 0x1090, &v) || !(v & 0x10)) return CHG_R_JEITA;
    if (ChgRd(st, ops, 0x1210, &v) || (v & 0x10)) return CHG_R_THERM_MISSING;
    if (ChgRd(st, ops, 0x1362, &v) || (v & 0x04)) return CHG_R_HVDCP;
    /* > 45 C: emergency (trip). 43..45 C, < 10 C, no T: thermal stock in ThermalReason (back after cooling) */
    if (TempFresh(st, CHG_T_MAX_AGE_S) && st->TempDeciC > CHG_T_EMERG_DC) return CHG_R_T_EMERG;
    return CHG_R_NONE;
}

/*
 * Raise per plug session; was one-shot per boot,. A session opens when the watchdog sees
 * 0x1310 b4 go 0 -> 1 (also after a 0x801B0FB4 unplug event) and closes on unplug. Per session at most one attempt:
 * cable stable >= 5 s, >= 30 s since the previous attempt, <= 10 attempts per boot; waits (without spending the
 * attempt) for a qcbattmngr FA0 seen and a fresh T. Then: own FA0 {1, FCC, FV, 9, DcIcl} -> every gate incl.
 * readback 0 < 0x1370 <= 0x28 -> own FD0 {1,1,1,1}.
 */
static void ChgPlugStart(CHG_STATE *st)
{
    st->Plugged = 1;
    st->PlugSince = st->Now;
    st->OneShotDone = 0;
    st->RaiseSends = 0;
    st->Mode3 = 0;
    st->ModeUps = 0;
    st->ModeSends = 0;
    if (!st->Suspended) st->Tripped = 0;               /* a trip lasts until the cable is re-connected */
}

static void ChgPlugEnd(CHG_STATE *st)
{
    st->Plugged = 0;
}

static void ChgPlugRaise(CHG_STATE *st, const CHG_OPS *ops)
{
    chg_u8 fa0[CHG_FA0_MIN_LEN], fd0[CHG_OWN_FD0_LEN];
    chg_u32 why = 0;

    if (!st->Armed || !st->Enabled || !st->Plugged || st->OneShotDone || st->Tripped || st->Suspended) return;
    if (st->RaiseAttempts >= CHG_RAISE_MAX_PER_BOOT) {
        if (!st->LimitLogged) { st->LimitLogged = 1; st->OneShotReason = CHG_R_LIMIT; Log(ops, 6, CHG_R_LIMIT, st->RaiseAttempts); }
        return;                                                           /* passive until reboot */
    }
    if (st->Now - st->PlugSince < CHG_PLUG_DEBOUNCE_S) { st->OneShotReason = CHG_R_DEBOUNCE; return; }
    if (st->HaveAttempted && st->Now - st->LastAttemptTime < CHG_RAISE_GAP_S) { st->OneShotReason = CHG_R_RATE; return; }
    if (!st->Fa0Seen) { st->OneShotReason = CHG_R_NO_FA0; return; }       /* log only, wait */
    if (!TempHeld(st, st->Cool2Ok, st->Cool2Since)) {                   /* 12..41 C held >= 60 s; wait */
        st->OneShotReason = TempFresh(st, CHG_T_RAISE_AGE_S) ? CHG_R_T_HOLD : CHG_R_T_NONE;
        return;
    }

    st->OneShotDone = 1;                                                  /* one attempt per plug session */
    st->RaiseAttempts++;
    st->HaveAttempted = 1;
    st->LastAttemptTime = st->Now;
    if (CHG_ENCODE(st->Fa0Fv) != CHG_FV_CODE) { st->OneShotReason = CHG_R_FV; Log(ops, 6, CHG_R_FV, 0); return; }
    Put32(fa0, 0, 1); Put32(fa0, 4, st->Fa0Fcc); Put32(fa0, 8, st->Fa0Fv); Put32(fa0, 12, CHG_ICL_PREIMAGE); Put32(fa0, 16, st->Fa0Dc);
    if (ChgSendRaise(st, ops, CHG_IOCTL_FA0, fa0, sizeof(fa0)) != 0) { st->OneShotReason = CHG_R_SEND; Log(ops, 6, CHG_R_SEND, 0); return; }
    st->Fa0Capped = 1;
    st->FvOk = 1;
    st->Mode3 = 0;                                     /* the raise is always 2 A; 3 A only via ChgModeAdjust */
    st->Icl3Dirty = 0;
    if (!ChgRaiseGates(st, ops, &why)) { st->OneShotReason = why; Log(ops, 6, why, 0); return; }
    Put32(fd0, 0, 1); Put32(fd0, 4, 1); Put32(fd0, 8, 1); Put32(fd0, 12, 1);
    st->OurHc = 1;                                     /* also on failure: state unknown, the watchdog verifies */
    if (ChgSendRaise(st, ops, CHG_IOCTL_FD0, fd0, sizeof(fd0)) != 0) { st->OneShotReason = CHG_R_SEND; Log(ops, 6, CHG_R_SEND, 1); return; }
    st->OneShotReason = CHG_R_NONE;
    st->Raises++;
    NoteLevel(st, 2, CHG_R_NONE);
    Log(ops, 1, st->Raises, 1);
}

/*
 * 2 <-> 3 A within a plug session (1.0.0.6), only with OUR HC on and no violation:
 * up   : IclMa = 3000, T 12..38 C held >= 60 s, every gate (2 A limits), < 3 ups and < 6 mode FA0 this session ->
 *        own FA0 {1, FccPre or qcbattmngr FCC, FV, 19, DcIcl} -> readback 0 < 0x1370 <= 0x38, FCC <= 0x32;
 * down : in 3 A and (IclMa != 3000 or T > 40 C) -- at once -> own FA0 {1, qcbattmngr FCC, FV, 9, DcIcl} -> 0x1370 <= 0x28.
 * Any failed readback (or a down that cannot be sent) -> lowered to stock (trip).
 */
static void ChgModeSet(CHG_STATE *st, const CHG_OPS *ops, int up, chg_u32 reason)
{
    chg_u8 fa0[CHG_FA0_MIN_LEN], v, f;
    chg_u32 fcc = (up && st->CfgFccPre) ? st->CfgFccPre : st->Fa0Fcc;
    int r;

    if (up) st->ModeUps++; else st->ModeDowns++;
    Put32(fa0, 0, 1); Put32(fa0, 4, fcc); Put32(fa0, 8, st->Fa0Fv);
    Put32(fa0, 12, up ? CHG_ICL3_PREIMAGE : CHG_ICL_PREIMAGE); Put32(fa0, 16, st->Fa0Dc);
    if (!ChgOwnRaiseAllowed(CHG_IOCTL_FA0, fa0, sizeof(fa0))) {   /* FCC/FV policy: nothing sent */
        st->Errors++;
        Log(ops, 9, CHG_R_FCC, fcc);
        if (!up) (void)ChgLower(st, ops, CHG_R_FCC, 1);
        return;
    }
    if (up) st->Icl3Dirty = 1;                          /* 0x1370 may become 0x38 from here on */
    r = ChgSendMode(st, ops, fa0, sizeof(fa0));
    /* readback decides (also after a failed send: the state is unknown) */
    if (ChgRd(st, ops, 0x1370, &v) || ChgRd(st, ops, 0x1061, &f) || v == 0 || f > CHG_FCC_MAX_CODE ||
        v > (up ? CHG_ICL3_CODE : CHG_ICL_CAP_CODE) || (!up && r != 0)) {
        (void)ChgLower(st, ops, r != 0 ? CHG_R_SEND : CHG_R_ICL, 1);
        return;
    }
    st->Mode3 = v > CHG_ICL_CAP_CODE;
    st->Icl3Dirty = st->Mode3;
    NoteLevel(st, st->Mode3 ? 3u : 2u, reason);
    Log(ops, 9, st->Mode3 ? 3 : 2, v);
}

static void ChgModeAdjust(CHG_STATE *st, const CHG_OPS *ops)
{
    chg_u32 why;
    if (!st->Armed || !st->Enabled || !st->OurHc || !st->Plugged || st->Tripped || st->Suspended) return;
    if (st->Mode3) {                                        /* down at once (T fresh <= 60 s: ThermalReason ran first) */
        if (!st->Cfg3A) ChgModeSet(st, ops, 0, CHG_R_CFG);
        else if (st->TempDeciC > CHG_T_L3_MAX_DC) ChgModeSet(st, ops, 0, CHG_R_T_WARM);
        return;
    }
    if (!st->Cfg3A || st->ModeUps >= CHG_MODE_UPS_MAX || st->ModeSends >= CHG_MODE_SENDS_MAX) return;
    if (!TempHeld(st, st->Cool3Ok, st->Cool3Since)) return;  /* 12..38 C for >= 60 s */
    if (!ChgRaiseGates(st, ops, &why)) return;              /* Rp-3.0A + DCP + QC_5V + JEITA ... at 2 A limits */
    ChgModeSet(st, ops, 1, CHG_R_NONE);
}

int ChgWatchdogTick(CHG_STATE *st, const CHG_OPS *ops, chg_u32 now)
{
    chg_u8 r1366, v;
    chg_u32 why;
    int hc;

    st->Now = now;
    if (!st->Armed) { st->UnplugEvent = 0; return 0; }       /* pass-through until armed: no reads, no requests */
    if (ChgRd(st, ops, 0x1366, &r1366) != 0) {
        /* HC state unknown: lower if HC was ours or last seen on */
        if (st->OurHc || st->LastHcSeen) (void)ChgLower(st, ops, CHG_R_READ_1366, 0);
        if (st->UnplugEvent) ChgPlugEnd(st);
        st->UnplugEvent = 0;
        return 0;
    }
    hc = r1366 & 0x01;
    st->LastHcSeen = hc;
    if (hc) {
        why = HcViolation(st, ops);
        if (why != CHG_R_NONE) (void)ChgLower(st, ops, why, 0);
        else if ((why = ThermalReason(st)) != CHG_R_NONE) (void)ChgLowerImpl(st, ops, why, 0, 1);
        else ChgModeAdjust(st, ops);
    } else {
        st->OurHc = 0;   /* someone (PTCC, qcbattmngr) already left HC: nothing to lower */
        ChgRestore2A(st, ops);                       /* Z2: no-op unless 0x1370 may still be 0x38 */
        NoteLevel(st, 0, CHG_R_HC_OFF);
        /* Z1: > 45 C with HC already off (thermal stock, PTCC): still the emergency trip until replug, no request */
        if (st->Plugged && !st->Tripped && TempFresh(st, CHG_T_MAX_AGE_S) && st->TempDeciC > CHG_T_EMERG_DC) {
            st->Tripped = 1;
            st->Trips++;
            st->TripReason = CHG_R_T_EMERG;
            Log(ops, 3, CHG_R_T_EMERG, 0);
        }
        /* without HC: only log (stop condition for the owner, nothing to lower) */
        if (ChgRd(st, ops, 0x1107, &v) == 0 && v > CHG_ICL_USB900_CODE) { st->NoHcAlarms++; Log(ops, 5, CHG_R_NOHC_ICL_STATUS, v); }
        if (ChgRd(st, ops, 0x1070, &v) == 0 && v != CHG_FV_CODE) { st->NoHcAlarms++; Log(ops, 5, CHG_R_NOHC_FV, v); }
    }
    /* plug sessions: an FB4 unplug event closes the session; 0x1310 b4 opens / closes it */
    if (st->UnplugEvent) ChgPlugEnd(st);
    if (ChgRd(st, ops, 0x1310, &v) == 0) {
        if ((v & 0x10) && !st->Plugged) ChgPlugStart(st);
        else if (!(v & 0x10) && st->Plugged) ChgPlugEnd(st);
    }
    if (!hc) ChgPlugRaise(st, ops);
    st->UnplugEvent = 0;

    if (!st->ResetDone && st->QcpmicStarted && st->Trips == 0 && st->Errors == st->ErrorsAtArm &&
        (now - st->ArmTime) >= CHG_STABLE_RESET_S) {
        st->ResetDone = 1;
        return 1;
    }
    return 0;
}

/* ---------------------------------------------------------------- exit to stock */
static void ChgOnExitLower(CHG_STATE *st, const CHG_OPS *ops, CHG_EXIT_RESULT *res);

void ChgOnExit(CHG_STATE *st, const CHG_OPS *ops, CHG_EXIT_RESULT *res)
{
    ChgOnExitLower(st, ops, res);
    if (st->Armed && (st->Mode3 || st->Icl3Dirty)) ChgRestore2A(st, ops);   /* Z2: QCOMPMIC already open (R3) */
}

static void ChgOnExitLower(CHG_STATE *st, const CHG_OPS *ops, CHG_EXIT_RESULT *res)
{
    chg_u8 v = 0xFF, fd0[CHG_OWN_FD0_LEN], fe4[CHG_OWN_FE4_LEN];
    int haveRead, attempt;

    res->Fd0Status = 1;
    res->Reg1366 = CHG_EXIT_NO_READ;
    res->Lower = -1;
    if (!st->Armed) return;                             /* pass-through until armed: no reads, no requests */
    haveRead = ChgRd(st, ops, 0x1366, &v) == 0;
    if (haveRead) res->Reg1366 = v;

    if (!st->Enabled && !st->OurHc && haveRead && !(v & 0x01))
        return;                                         /* stock and not HC: no own write */
    BuildFd0Lower(fd0);

    /*
     * P2: FD0 {1,1,1,0} + readback 0x1366, up to twice. FE4 suspend ONLY if FD0 failed or the readback
     * showed b0 = 1. FD0 ok but readback unavailable (S5, QCOMPMIC already stopped) -> 0xFFFF, no FE4.
     */
    st->Tripped = 1;                                    /* no HC after an exit path, even if the system stays up */
    for (attempt = 0; attempt < 2; attempt++) {
        st->LastFd0 = ChgSendOwn(st, ops, CHG_IOCTL_FD0, fd0, sizeof(fd0));
        res->Fd0Status = st->LastFd0;
        if (st->LastFd0 != 0) continue;                 /* FD0 failed: retry, then FE4 */
        if (ChgRd(st, ops, 0x1366, &v) != 0) {
            res->Reg1366 = CHG_EXIT_NO_READ;
            res->Lower = CHG_LOWER_NOREAD;
            st->OurHc = 0;
            st->LastHcSeen = 0;
            return;
        }
        res->Reg1366 = v;
        if (!(v & 0x01)) {
            res->Lower = CHG_LOWER_OK;
            st->OurHc = 0;
            st->LastHcSeen = 0;
            return;
        }
    }
    BuildFe4Suspend(fe4);
    st->LastFe4 = ChgSendOwn(st, ops, CHG_IOCTL_FE4, fe4, sizeof(fe4));
    st->Suspended = 1;
    st->OurHc = 0;
    st->LastHcSeen = 0;
    res->Lower = CHG_LOWER_SUSPENDED;
    Log(ops, 4, (chg_u32)st->LastFe4, CHG_R_EXIT);
    res->Reg1366 = ChgRd(st, ops, 0x1366, &v) == 0 ? v : CHG_EXIT_NO_READ;
}
