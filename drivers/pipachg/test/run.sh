#!/bin/bash
# run.sh -- pipachg host tests: unit/fuzz tests of chgcore.c, source policy greps, .sys scanner self-test, mutation tests.
# Usage: pipachg/test/run.sh   (gcc, python3; temp files in $TMPDIR via mktemp)
set -u
cd "$(dirname "$0")/.." || exit 2
T=$(mktemp -d) || exit 2
trap 'rm -rf "$T"' EXIT
CC=${CC:-gcc}
CFLAGS="-std=c99 -Wall -Wextra -Werror -O1"
fail=0

echo "== unit + fuzz"
$CC $CFLAGS -o "$T/t" test/chgtest.c chgcore.c || exit 1
"$T/t" | tail -1
[ "${PIPESTATUS[0]}" -eq 0 ] || { echo "unit tests FAILED"; exit 1; }

echo "== source policy (driver sources only)"
SRC="chgcore.c chgcore.h pipachg.c"
pol() { # name, command (0 = ok)
  if eval "$2"; then echo "ok   $1"; else echo "FAIL $1"; fail=1; fi
}
# 1. the qcpmic write IOCTL and its device type never appear (also not as 0x802b / 802B0FA0 / 0x802A)
pol "no 0x802B/0x802A in sources" "! grep -niE '802b|802a' $SRC"
# 2. FE4 registers (suspend) are never named; nothing builds an FE4 with b4/b5 = 0
pol "no 0x1340/0x1440 in sources" "! grep -nE '0x1340|0x1440' $SRC"
pol "FE4 built only in BuildFe4Suspend" "[ \$(grep -c 'b\[4\] = 1; b\[5\] = 1' chgcore.c) -eq 1 ] && ! grep -nE 'b\[[45]\] = 0' chgcore.c"
# 3. own requests: the KMDF send path re-checks ChgOwnIoctlAllowed; exactly 3 synchronous IOCTL sends
pol "pipachg.c Send re-checks policy" "grep -q 'ChgOwnIoctlAllowed' pipachg.c && grep -q 'ChgOwnRaiseAllowed(code, in, inLen) || ctx->RaiseBudget == 0' pipachg.c"
# 3a. own raise requests (owner variant A) only from ChgOneShot: exactly 2 calls, both inside it
pol "INF Enabled=1, no UserOff, NoAttach NOCLOBBER" "grep -q '^HKR,Parameters,\"Enabled\", *0x00010001, *1\$' pipachg.inf && ! grep -qi '^HKR.*UserOff' pipachg.inf && grep -qE '^HKR,Parameters,\"NoAttach\", *0x00010003, *0( |;|\$)' pipachg.inf && [ \$(grep -c '^HKR,Parameters,\"NoAttach\"' pipachg.inf) -eq 1 ]"
pol "UserOff read live with Enabled" "[ \$(grep -c 'ChgEffectiveEnabled(enabled, userOff)' pipachg.c) -eq 2 ] && ! grep -q 'enabled == 1' pipachg.c"
pol "ThisBoot RaiseAttempts volatile" "grep -q 'REG_OPTION_VOLATILE' pipachg.c && grep -q 'ChgThisBootStore(attempts)' pipachg.c && grep -q '(CHG_RAISE_BUDGET + CHG_MODE_SENDS_MAX + CHG_MODE_UPS_MAX) \* (CHG_RAISE_MAX_PER_BOOT - prior)' pipachg.c"
pol "ChgSendMode only in ChgModeSet" "[ \$(grep -c 'ChgSendMode(st, ops' chgcore.c) -eq 1 ] && [ \$(awk '/^static void ChgModeSet/,/^}/' chgcore.c | grep -c 'ChgSendMode(st, ops') -eq 1 ]"
pol "FCC 0x1061 only read (written only by FA0 p[1])" "! grep -q '0x1061' pipachg.c && [ \$(grep -c '0x1061' chgcore.c) -eq \$(grep -cE 'ChgRd\\(st, ops, 0x1061|0x1061, 0x1070, 0x1090' chgcore.c) ]"
pol "INF IclMa 2000 / FccMa 0" "grep -qE '^HKR,Parameters,\"IclMa\", *0x00010001, *2000( |;|\$)' pipachg.inf && grep -qE '^HKR,Parameters,\"FccMa\", *0x00010001, *0( |;|\$)' pipachg.inf"
pol "3 A static caps" "grep -q 'icl3_cap_3000' chgcore.h && grep -q 'fcc_cap_2500' chgcore.h && grep -q 'icl3_preimage' chgcore.h && ! grep -q 'HOLD3' chgcore.c chgcore.h && grep -q 't_43_below_45' chgcore.h && grep -q 't_hyst_2' chgcore.h && grep -q 't_emerg_45' chgcore.h && grep -q 't_40_below_43' chgcore.h"
pol "ChgSendRestore only in ChgRestore2A, FA0 p[3]=9 only" "[ \$(grep -c 'ChgSendRestore(st, ops' chgcore.c) -eq 1 ] && [ \$(awk '/^static void ChgRestore2A/,/^}/' chgcore.c | grep -c 'ChgSendRestore(st, ops') -eq 1 ] && grep -q 'Get32(in, 12) != CHG_ICL_PREIMAGE) return -1;' chgcore.c"
pol "ChgSendRaise only in ChgPlugRaise" "[ \$(grep -c 'ChgSendRaise(st, ops' chgcore.c) -eq 2 ] && [ \$(awk '/^static void ChgPlugRaise/,/^}/' chgcore.c | grep -c 'ChgSendRaise(st, ops') -eq 2 ]"
# 3b. AddDevice does not write the registry (boot-start, before SMSS)
pol "AddDevice read-only" "! awk '/^NTSTATUS ChgEvtDeviceAdd/,/^}/' pipachg.c | grep -qE 'ParamSet|ParamFlush|ZwFlushKey'"
pol "3 WdfIoTargetSendIoctlSynchronously" "[ \$(grep -c 'WdfIoTargetSendIoctlSynchronously(' pipachg.c) -eq 3 ]"
pol "PMIC read code only 0x80110FAC" "[ \"\$(grep -ohiE '0x8011[0-9a-f]{4}' $SRC | sort -u | tr -d '\n')\" = '0x80110FAC' ]"
# 3d. R1: ThisBoot volatile key created (REG_OPTION_VOLATILE) before arming; failure -> no arming
pol "ThisBoot volatile before ChgSetArmed" "awk '/^static NTSTATUS ChgThisBoot/,/^}/' pipachg.c | grep -q 'REG_OPTION_VOLATILE' && [ \$(awk '/^static VOID ChgTryArm/,/^}/' pipachg.c | grep -nE 'ChgThisBoot\\(|ChgSetArmed\\(' | head -1 | grep -c ChgThisBoot) -eq 1 ]"
pol "R2 arming guard" "awk '/^static VOID ChgTryArm/,/^}/' pipachg.c | grep -q 'InterlockedCompareExchange(&ctx->Arming, 1, 0)'"
# 3e. R3: exit never opens QCOMPMIC lazily: the Pmic==NULL branch precedes ChgOnExit in ChgExitToStock
pol "R3 exit without lazy QCOMPMIC open" "[ \$(awk '/^static VOID ChgExitToStock/,/^}/' pipachg.c | grep -nE 'ctx->Pmic == NULL|ChgOnExit\\(' | head -1 | grep -c 'Pmic == NULL') -eq 1 ] && awk '/^static VOID ChgExitToStock/,/^}/' pipachg.c | grep -q CHG_EXIT_NO_PMIC"
# 3c. P3: battery query only in its own work item, which D0Exit never flushes
pol "battery query only in TempWork" "[ \$(grep -c 'ChgQueryBatteryTemp(ctx' pipachg.c) -eq 1 ] && awk '/^VOID ChgEvtTempWork/,/^}/' pipachg.c | grep -q 'ChgQueryBatteryTemp(ctx'"
pol "D0Exit does not flush TempWork" "! grep -q 'WdfWorkItemFlush(ctx->TempWork' pipachg.c"
# 4. static asserts present (float <= 4350, ICL preimage)
pol "static asserts" "grep -q 'float_cap_4350' chgcore.h && grep -q 'icl_preimage' chgcore.h"
# 5. no WMI, no forbidden address ranges
pol "no WMI calls" "! grep -nE 'IoWMI|Wmi[A-Z]|wmilib|WMI_|WmiQuery' pipachg.c chgcore.c"
pol "no 0x3DA/0xB2955 addresses" "! grep -niE '0x0?3da[0-9a-f]{4}|0xb2955' $SRC"

echo "== .sys scanner self-test"
python3 test/scan_sys.py --selftest || fail=1

echo "== mutations (each must be caught by chgtest)"
mut() { # name, python replace old -> new
  python3 - "$T/m.c" "$2" "$3" <<'EOF' || { echo "MUT-SETUP-FAIL $1"; fail=1; return 1; }
import sys
dst, old, new = sys.argv[1], sys.argv[2], sys.argv[3]
s = open('chgcore.c').read()
if s.count(old) < 1: sys.exit('pattern not found: ' + old)
open(dst, 'w').write(s.replace(old, new, 1))
EOF
  cp chgcore.h "$T/chgcore.h"
  mkdir -p "$T/test"; cp test/chgtest.c "$T/test/chgtest.c"
  if $CC $CFLAGS -w -o "$T/tm" "$T/test/chgtest.c" "$T/m.c" 2>/dev/null && "$T/tm" >/dev/null 2>&1; then
    echo "SURVIVED $1"; fail=1
  else
    echo "killed   $1"
  fi
}
mut "FA0 p3 not capped"           "Put32(buf, 12, CHG_ICL_PREIMAGE);" "(void)0;"
mut "FA0 FvOk always"             "== CHG_FV_CODE;" "|| 1;"
mut "gate 1370 cap"               "v == 0 || v > IclLimit(st)) { *why = CHG_R_ICL" "v == 0) { *why = CHG_R_ICL"
mut "gate Rp-3.0A"                "(v & 0x7F) != 0x02) { *why" "0) { *why"
mut "gate DCP"                    "(v & 0x7F) != 0x08) { *why" "0) { *why"
mut "gate QC_5V"                  "v != 0x01) { *why = CHG_R_QC5V" "0) { *why = CHG_R_QC5V"
mut "gate QC_CHARGER"             "(v & 0x02)) { *why = CHG_R_QCBIT" "0) { *why = CHG_R_QCBIT"
mut "gate JEITA b4"               "!(v & 0x10)) { *why = CHG_R_JEITA" "0) { *why = CHG_R_JEITA"
mut "gate HVDCP_EN"               "(v & 0x04)) { *why = CHG_R_HVDCP" "0) { *why = CHG_R_HVDCP"
mut "gate T missing"              "if (!TempFresh(st, CHG_T_RAISE_AGE_S))" "if (0)"
mut "gate tripped"                "if (st->Tripped || st->Suspended) { *why" "if (0) { *why"
mut "PTCC FD0 rewritten up"       "if (Get32(buf, 4) == 0) {" "if (0) {"
mut "stock HC not forced down"    "        Put32(buf, 12, 0);
        Log(ops, 2, why, 0);" "        Log(ops, 2, why, 0);"
mut "wd 1370 check"               "v > IclLimit(st)) return CHG_R_ICL;" "0) return CHG_R_ICL;"
mut "wd 1107 check"               "0x1107, &v) || v > IclLimit(st))" "0x1107, &v) || 0)"
mut "wd Rp"                       "(v & 0x7F) != 0x02) return CHG_R_RP;" "0) return CHG_R_RP;"
mut "wd 1309"                     "v != 0x01) return CHG_R_QC5V;" "0) return CHG_R_QC5V;"
mut "wd JEITA"                    "!(v & 0x10)) return CHG_R_JEITA;" "0) return CHG_R_JEITA;"
mut "wd plugin"                   "    if (!(v & 0x10)) return CHG_R_PLUG;" "    if (0) return CHG_R_PLUG;"
mut "wd 1310 read error = unplug" "if (ChgRd(st, ops, 0x1310, &v)) return CHG_R_READ;" "if (ChgRd(st, ops, 0x1310, &v)) return CHG_R_PLUG;"
mut "wd unplug event"             "if (st->UnplugEvent) return CHG_R_UNPLUG_EVT;" ""
mut "wd read 1366 fail"           "if (st->OurHc || st->LastHcSeen) (void)ChgLower" "if (0) (void)ChgLower"
mut "lower: 1 FD0 before FE4"     "attempt < 2" "attempt < 1"
mut "lower: no readback"          "ChgRd(st, ops, 0x1366, &v) == 0 && (v & 0x01) == 0) {" "1) {"
mut "lower: no FE4"               "st->LastFe4 = ChgSendOwn(st, ops, CHG_IOCTL_FE4, fe4, sizeof(fe4));" "st->LastFe4 = -1;"
mut "FE4 policy b5"               "in[4] == 1 && in[5] == 1" "in[4] == 1"
mut "FD0 policy p3"               "Get32(in, 8) == 1 && Get32(in, 12) == 0" "Get32(in, 8) == 1"
mut "boot >= 3"                   "if (noAttach == 1 || bootAttempts >= CHG_BOOT_ATTEMPTS_MAX)" "if (noAttach == 1 || bootAttempts > CHG_BOOT_ATTEMPTS_MAX)"
mut "arm refuse >= 3"             "if (bootAttempts >= CHG_BOOT_ATTEMPTS_MAX) { *newAttempts" "if (bootAttempts > CHG_BOOT_ATTEMPTS_MAX) { *newAttempts"
mut "repeat boot increments"      "*newAttempts = repeatBoot ? bootAttempts : bootAttempts + 1;" "*newAttempts = bootAttempts + 1;"
mut "repeat boot count reset"     "st->RaiseAttempts = repeatBoot ? priorAttempts : 0;" "st->RaiseAttempts = 0;"
mut "arm no increment"            "repeatBoot ? bootAttempts : bootAttempts + 1;" "repeatBoot ? bootAttempts : bootAttempts;"
mut "arm delay 120"               "now >= CHG_ARM_DELAY_S" "now >= 0"
mut "arm needs battery"           "now >= CHG_ARM_DELAY_S && batteryPresent" "now >= CHG_ARM_DELAY_S"
mut "unarmed FA0 rewritten"       "    if (!st->Armed) return;                           /* not armed" "    if (0) return;                           /* not armed"
mut "unarmed FD0 rewritten"       "    if (!st->Armed) return;                                       /* not armed" "    if (0) return;                                       /* not armed"
mut "unarmed watchdog"            "if (!st->Armed) { st->UnplugEvent = 0; return 0; }" "if (0) { st->UnplugEvent = 0; return 0; }"
# (ChgSendOwn's own Armed check is defence in depth behind ChgLower/ChgOnExit: equivalent mutant, not listed)
mut "unarmed lower"               "if (!st->Armed) return CHG_LOWER_SKIPPED;" ""
mut "unarmed exit"                "    if (!st->Armed) return;                             /* pass-through until armed: no reads" ""
mut "reset from ArmTime"          "(now - st->ArmTime) >= CHG_STABLE_RESET_S" "(now - st->StartTime) >= CHG_STABLE_RESET_S"
mut "errors baseline at arm"      "st->ErrorsAtArm = st->Errors;" "st->ErrorsAtArm = 0;"
mut "session attempt not consumed" "    st->OneShotDone = 1;                                                  /* one attempt per plug session */" "    (void)0;"
mut "attempts not counted"        "    st->RaiseAttempts++;
    st->HaveAttempted = 1;" "    st->HaveAttempted = 1;"
mut "limit 10 ignored"            "if (st->RaiseAttempts >= CHG_RAISE_MAX_PER_BOOT) {
        if (!st->LimitLogged)" "if (0) {
        if (!st->LimitLogged)"
mut "debounce 5 s ignored"        "if (st->Now - st->PlugSince < CHG_PLUG_DEBOUNCE_S)" "if (0)"
mut "rate 30 s ignored"           "if (st->HaveAttempted && st->Now - st->LastAttemptTime < CHG_RAISE_GAP_S)" "if (0)"
mut "rate 30 s -> 10 s"           "st->Now - st->LastAttemptTime < CHG_RAISE_GAP_S" "st->Now - st->LastAttemptTime < 10u"
mut "raise without session"       "if (!st->Armed || !st->Enabled || !st->Plugged ||" "if (!st->Armed || !st->Enabled ||"
mut "session start keeps attempt" "    st->PlugSince = st->Now;
    st->OneShotDone = 0;" "    st->PlugSince = st->Now;"
mut "session start keeps trip"    "    if (!st->Suspended) st->Tripped = 0;" ""
mut "replug clears FE4 suspend"   "    if (!st->Suspended) st->Tripped = 0;" "    st->Tripped = 0; st->Suspended = 0;"
mut "unplug event keeps session"  "    if (st->UnplugEvent) ChgPlugEnd(st);
    if (ChgRd(st, ops, 0x1310, &v) == 0) {" "    if (ChgRd(st, ops, 0x1310, &v) == 0) {"
mut "1310 b4=0 keeps session"     "        else if (!(v & 0x10) && st->Plugged) ChgPlugEnd(st);" ""
mut "raise while HC on"           "    if (!hc) ChgPlugRaise(st, ops);" "    ChgPlugRaise(st, ops);"
mut "keep-alive without our HC"   "if (st->OurHc && st->Plugged && st->OneShotDone && ChgRaiseGates(st, ops, &why)) {" "if (ChgRaiseGates(st, ops, &why)) {"
mut "keep-alive without gates"    "if (st->OurHc && st->Plugged && st->OneShotDone && ChgRaiseGates(st, ops, &why)) {" "if (st->OurHc && st->Plugged && st->OneShotDone) {"
mut "UserOff ignored"             "return enabled == 1 && userOff != 1;" "return enabled == 1;"
mut "session ignores done"        "!st->Plugged || st->OneShotDone || st->Tripped" "!st->Plugged || st->Tripped"
mut "session ignores tripped"     "st->OneShotDone || st->Tripped || st->Suspended) return;" "st->OneShotDone || st->Suspended) return;"
mut "oneshot without FA0"         "if (!st->Fa0Seen) { st->OneShotReason = CHG_R_NO_FA0; return; }" ""
mut "oneshot FV unchecked"        "if (CHG_ENCODE(st->Fa0Fv) != CHG_FV_CODE) { st->OneShotReason = CHG_R_FV;" "if (0) { st->OneShotReason = CHG_R_FV;"
mut "oneshot no gates"            "if (!ChgRaiseGates(st, ops, &why)) { st->OneShotReason = why;" "if (0) { st->OneShotReason = why;"
mut "oneshot FD0 after FA0 fail"  "if (ChgSendRaise(st, ops, CHG_IOCTL_FA0, fa0, sizeof(fa0)) != 0) { st->OneShotReason = CHG_R_SEND;" "if (ChgSendRaise(st, ops, CHG_IOCTL_FA0, fa0, sizeof(fa0)) != 0 && 0) { st->OneShotReason = CHG_R_SEND;"
mut "oneshot FA0 own ICL"         "Put32(fa0, 12, CHG_ICL_PREIMAGE);" "Put32(fa0, 12, 10);"
mut "oneshot FA0 FCC"             "Put32(fa0, 4, st->Fa0Fcc);" "Put32(fa0, 4, 2800);"
mut "raise budget"                "st->RaiseSends >= CHG_RAISE_BUDGET ||" "0 ||"
mut "raise policy p3 9"           "(Get32(in, 12) == CHG_ICL_PREIMAGE || " "("
mut "raise policy FV"             "CHG_ENCODE(Get32(in, 8)) == CHG_FV_CODE && CHG_ENCODE(Get32(in, 4))" "CHG_ENCODE(Get32(in, 4))"
mut "boot NoAttach"               "noAttach == 1 ||" ""
mut "stable 10 min"               "(now - st->ArmTime) >= CHG_STABLE_RESET_S" "(now - st->ArmTime) >= 60u"
mut "stable needs no errors"      "st->Trips == 0 && st->Errors == st->ErrorsAtArm &&" ""
mut "exit skips lowering"         "        st->LastFd0 = ChgSendOwn(st, ops, CHG_IOCTL_FD0, fd0, sizeof(fd0));
        res->Fd0Status" "        st->LastFd0 = 0;
        res->Fd0Status"
mut "exit FE4 on missing readback" "            res->Lower = CHG_LOWER_NOREAD;
            st->OurHc = 0;
            st->LastHcSeen = 0;
            return;" "            continue;"
mut "exit no retry on b0=1"       "    for (attempt = 0; attempt < 2; attempt++) {
        st->LastFd0" "    for (attempt = 0; attempt < 1; attempt++) {
        st->LastFd0"
mut "exit no FE4"                 "    st->LastFe4 = ChgSendOwn(st, ops, CHG_IOCTL_FE4, fe4, sizeof(fe4));
    st->Suspended = 1;
    st->OurHc = 0;
    st->LastHcSeen = 0;
    res->Lower = CHG_LOWER_SUSPENDED;" "    res->Lower = CHG_LOWER_SUSPENDED;"
mut "exit ignores b0"             "        if (!(v & 0x01)) {
            res->Lower = CHG_LOWER_OK;" "        if (1) {
            res->Lower = CHG_LOWER_OK;"
mut "disable without lowering"    "(void)ChgLower(st, ops, CHG_R_DISABLED, 1);" ""
mut "read whitelist +0x1340"      "0x1070, 0x1090," "0x1340, 0x1070, 0x1090,"
mut "unplug counted as trip"      "if (reason == CHG_R_UNPLUG_EVT || reason == CHG_R_PLUG) {" "if (0) {"
mut "lowering does not trip"      "        st->Tripped = 1;                                /* no HC until the next plug session */" ""
mut "FB4 6D ignored"              "if (Get32(out, 8) == CHG_QCPMICEXT_ERR) return 1;" ""
mut "Enabled=0 rewrites FA0"      "    if (!st->Enabled) return;                         /* Enabled=0" "    if (0) return;                         /* Enabled=0"
mut "ups unlimited"               "st->ModeUps >= CHG_MODE_UPS_MAX ||" "0 ||"
mut "up without gates"            "    if (!ChgRaiseGates(st, ops, &why)) return;              /* Rp-3.0A" "    (void)why;              /* Rp-3.0A"
mut "up without IclMa 3000"       "    if (!st->Cfg3A || st->ModeUps" "    if (st->ModeUps"
mut "3A limits in 2A"             "return st->Mode3 ? CHG_ICL3_CODE : CHG_ICL_CAP_CODE;" "return CHG_ICL3_CODE;"
mut "1108 not checked"            "    if (ChgRd(st, ops, 0x1108, &v) || v > IclLimit(st)) return CHG_R_ICL_STATUS;" ""
mut "FCC not checked (watchdog)"  "    if (ChgRd(st, ops, 0x1061, &v) || v > CHG_FCC_MAX_CODE) return CHG_R_FCC;" ""
mut "FCC readback after mode FA0" "v == 0 || f > CHG_FCC_MAX_CODE ||" "v == 0 ||"
mut "policy FCC unchecked"        "&& CHG_ENCODE(Get32(in, 4)) <= CHG_FCC_MAX_CODE;" ";"
mut "policy ICL 3A preimage"      "Get32(in, 12) == CHG_ICL3_PREIMAGE" "Get32(in, 12) == 20u"
mut "session keeps mode budget"   "    st->ModeUps = 0;
    st->ModeSends = 0;" ""
mut "down failure not lowered"    "|| (!up && r != 0)) {" ") {"
mut "Mode3 not from readback"     "st->Mode3 = v > CHG_ICL_CAP_CODE;" "st->Mode3 = up;"
mut "FccMa ignored"               "(up && st->CfgFccPre) ? st->CfgFccPre : st->Fa0Fcc" "st->Fa0Fcc"
mut "FCC 3A also on down"         "(up && st->CfgFccPre) ? st->CfgFccPre : st->Fa0Fcc" "st->CfgFccPre ? st->CfgFccPre : st->Fa0Fcc"
mut "FCC no rounding"             "code = (fccMa / 50u) & ~7u;" "code = fccMa / 50u;"
mut "FCC max 2500 open"           "if (fccMa < CHG_FCC_MIN_MA || fccMa > CHG_FCC_MAX_MA) return 0;" "if (fccMa < CHG_FCC_MIN_MA) return 0;"
mut "IclMa any accepted"          "if (iclMa != CHG_ICL_2A_MA && iclMa != CHG_ICL_MAX_MA) bad = 1;" ""
mut "IclMa >= 3000 is 3A"         "st->Cfg3A = iclMa == CHG_ICL_MAX_MA;" "st->Cfg3A = iclMa >= CHG_ICL_MAX_MA;"
mut "whitelist without 0x1108"    "0x1107, 0x1108, 0x1210," "0x1107, 0x1210,"
mut "no mode adjust"              "        else ChgModeAdjust(st, ops);" ""
mut "Z1 no trip with HC off"      "            st->Tripped = 1;
            st->Trips++;
            st->TripReason = CHG_R_T_EMERG;" "            st->Trips++;
            st->TripReason = CHG_R_T_EMERG;"
mut "Z1 without cable too"        "if (st->Plugged && !st->Tripped && TempFresh(st, CHG_T_MAX_AGE_S) && st->TempDeciC > CHG_T_EMERG_DC) {" "if (!st->Tripped && TempFresh(st, CHG_T_MAX_AGE_S) && st->TempDeciC > CHG_T_EMERG_DC) {"
mut "Z1 at 43"                    "TempFresh(st, CHG_T_MAX_AGE_S) && st->TempDeciC > CHG_T_EMERG_DC) {" "TempFresh(st, CHG_T_MAX_AGE_S) && st->TempDeciC > CHG_T_L2_MAX_DC) {"
mut "Z2 no restore on lower"      "            st->LowerFd0Fails = 0;
            ChgRestore2A(st, ops);" "            st->LowerFd0Fails = 0;"
mut "Z2 no restore when HC gone"  "        ChgRestore2A(st, ops);                       /* Z2" "        (void)0;                       /* Z2"
mut "Z2 no restore on exit"       "    if (st->Armed && (st->Mode3 || st->Icl3Dirty)) ChgRestore2A(st, ops);" ""
mut "Z2 dirty not set by up"      "    if (up) st->Icl3Dirty = 1;" ""
mut "Z2 restore repeats"          "    st->Icl3Dirty = 0;
    st->Mode3 = 0;
    st->Restores++;" "    st->Mode3 = 0;
    st->Restores++;"
mut "Z2 restore always"           "    if (!st->Icl3Dirty && !st->Mode3) return;
    st->Icl3Dirty = 0;" "    st->Icl3Dirty = 0;"
mut "Z2 restore ICL 3A"           "Put32(fa0, 12, CHG_ICL_PREIMAGE); Put32(fa0, 16, st->Fa0Dc);
    if (ChgSendRestore" "Put32(fa0, 12, CHG_ICL3_PREIMAGE); Put32(fa0, 16, st->Fa0Dc);
    if (ChgSendRestore"
mut "Z2 restore no readback"      "ChgRd(st, ops, 0x1370, &v) != 0 || v > CHG_ICL_CAP_CODE) {
        st->RestoreFails++;" "0) {
        st->RestoreFails++;"
mut "Z3 Mode3 dropped early"      "    st->PendFa0From3 = st->Mode3;" "    st->PendFa0From3 = st->Mode3; st->Mode3 = 0;"
mut "Z3 drop on failed FA0"       "if (st->PendFa0Rewritten && st->PendFa0From3 && ok && out0 == 0) {" "if (st->PendFa0Rewritten && st->PendFa0From3) {"
mut "Z3 never drops"              "if (st->PendFa0Rewritten && st->PendFa0From3 && ok && out0 == 0) {" "if (0) {"
mut "hold to tick, not sample"    "(st->TempTime - since) >= CHG_T_HOLD_S" "(st->Now - since) >= CHG_T_HOLD_S"
mut "gate T max 45"               "> (st->Mode3 ? CHG_T_L3_MAX_DC : CHG_T_L2_MAX_DC)) { *why" "> 450) { *why"
mut "gate T 3A band = 2A band"    "> (st->Mode3 ? CHG_T_L3_MAX_DC : CHG_T_L2_MAX_DC)) { *why" "> CHG_T_L2_MAX_DC) { *why"
mut "wd T missing"                "    if (!TempFresh(st, CHG_T_MAX_AGE_S)) return CHG_R_T_NONE;" ""
mut "wd T emergency off"          "    if (TempFresh(st, CHG_T_MAX_AGE_S) && st->TempDeciC > CHG_T_EMERG_DC) return CHG_R_T_EMERG;" ""
mut "emergency at 43"             "st->TempDeciC > CHG_T_EMERG_DC) return CHG_R_T_EMERG;" "st->TempDeciC > CHG_T_L2_MAX_DC) return CHG_R_T_EMERG;"
mut "thermal hot at 45"           "if (st->TempDeciC > CHG_T_L2_MAX_DC) return CHG_R_T_HOT;" "if (st->TempDeciC > CHG_T_EMERG_DC) return CHG_R_T_HOT;"
mut "thermal cold off"            "    if (st->TempDeciC < CHG_T_RAISE_MIN_DC) return CHG_R_T_COLD;" ""
mut "thermal is a trip"           "(void)ChgLowerImpl(st, ops, why, 0, 1);" "(void)ChgLowerImpl(st, ops, why, 0, 0);"
mut "thermal off"                 "        else if ((why = ThermalReason(st)) != CHG_R_NONE) (void)ChgLowerImpl(st, ops, why, 0, 1);" ""
mut "thermal no reopen"           "        st->OneShotDone = 0;                            /* the session may raise again after cooling */" ""
mut "thermal keeps raise budget"  "        st->RaiseSends = 0;
    } else {" "    } else {"
mut "raise without T hold"        "    if (!TempHeld(st, st->Cool2Ok, st->Cool2Since)) {" "    if (0) {"
mut "hold 1 s"                    "(st->TempTime - since) >= CHG_T_HOLD_S" "(st->TempTime - since) >= 1u"
mut "hold 59 s"                   "(st->TempTime - since) >= CHG_T_HOLD_S" "(st->TempTime - since) >= 59u"
mut "hold on stale T"             "return ok && TempFresh(st, CHG_T_RAISE_AGE_S) &&" "return ok &&"
mut "2A hysteresis 0"             "t <= CHG_T_L2_MAX_DC - CHG_T_HYST_DC;" "t <= CHG_T_L2_MAX_DC;"
mut "3A hysteresis 0"             "t <= CHG_T_L3_MAX_DC - CHG_T_HYST_DC;" "t <= CHG_T_L3_MAX_DC;"
mut "cold hysteresis 0"           "c2 = t >= CHG_T_RAISE_MIN_DC + CHG_T_HYST_DC &&" "c2 = t >= CHG_T_RAISE_MIN_DC &&"
mut "hold survives sample gap"    "if (st->TempValid && now - st->TempTime > CHG_T_MAX_AGE_S) { st->Cool2Ok = 0; st->Cool3Ok = 0; }" ""
mut "hold survives break"         "if (!c2) st->Cool2Ok = 0; else" "if (0) st->Cool2Ok = 0; else"
mut "3A down at 43"               "else if (st->TempDeciC > CHG_T_L3_MAX_DC) ChgModeSet" "else if (st->TempDeciC > CHG_T_L2_MAX_DC) ChgModeSet"
mut "3A up without hold"          "    if (!TempHeld(st, st->Cool3Ok, st->Cool3Since)) return;" ""
mut "3A up on 2A hold"            "TempHeld(st, st->Cool3Ok, st->Cool3Since)" "TempHeld(st, st->Cool2Ok, st->Cool2Since)"
mut "no down on config 2000"      "        if (!st->Cfg3A) ChgModeSet(st, ops, 0, CHG_R_CFG);" ""
mut "level changes not counted"   "    st->LevelChanges++;" ""
mut "HC off not noted"            "        NoteLevel(st, 0, CHG_R_HC_OFF);" ""
mut "qcbattmngr FA0 level"        "        NoteLevel(st, 2, CHG_R_QCB_FA0);" ""
mut "level T not logged"          "    st->LastLevelT = st->TempValid ? st->TempDeciC : 0x7FFF;" ""
mut "effective ICL 3000"          "*iclMa = st->Cfg3A ? CHG_ICL3_MA : CHG_ICL_2A_MA;" "*iclMa = st->Cfg3A ? 3000u : CHG_ICL_2A_MA;"
mut "effective FCC as asked"      "*fccMa = st->CfgFccPre ? (chg_u32)CHG_ENCODE(st->CfgFccPre) * 50u : 0;" "*fccMa = st->CfgFccMa;"

if [ $fail -ne 0 ]; then echo "run.sh: FAILED"; exit 1; fi
echo "run.sh: all passed"
