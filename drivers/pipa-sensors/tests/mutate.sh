#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause-Patent
# every mutant must turn tests/run.sh red
set -u
D=$(cd "$(dirname "$0")/.." && pwd); W=$(mktemp -d); trap 'rm -rf "$W"' EXIT; fail=0; n=0
mut() { local m="$W/m$n"; n=$((n+1)); mkdir -p "$m/o"; cp -r "$D/src" "$D/tests" "$D/pkg" "$m/"
  python3 -I -c 'import sys;p,a,b=sys.argv[1:4];s=open(p,encoding="utf-8").read();sys.exit(3) if s.count(a)!=1 else open(p,"w",encoding="utf-8").write(s.replace(a,b))' "$m/src/$1" "$2" "$3" \
    || { echo "NOT APPLIED  $4"; fail=1; return; }
  if timeout 30 bash "$m/tests/run.sh" "$m/o" >"$m/out.txt" 2>&1; then echo "SURVIVED     $4"; fail=1; else echo "KILLED       $4: $(grep -m1 -E 'FAIL|error' "$m/out.txt" | cut -c1-90 || true)"; fi; }
bash "$D/tests/run.sh" "$W" >"$W/base.txt" 2>&1 || { echo "BASE IS RED"; tail -20 "$W/base.txt"; exit 1; }
mut pipa_sns_switch.h 'display == 0 && settled' 'settled' 'slow only with the display off'
mut pipa_sns_switch.h 'display == 0 && settled' 'display == 0' 'the search keeps 10 ms'
mut pipa_sns_switch.h 'display == 0 &&' 'display != 1 &&' 'dimmed and unknown = 10 ms'
mut pipa_sns_switch.h '&& off_ms != 0u' '' 'switch 0'
mut pipa_sns_switch.h 'v > 200u ? 200u' 'v > 9000u ? 200u' 'limit 200 ms'
mut pipa_sns_switch.h 'v == 0u || v == PIPA_SNS_REG_MISSING' 'v == 0u' 'missing value = 1.0.3.1'
mut pipa_sns_switch.h '#define PIPA_SNS_LUX_MAX 0x1FFFFu' '#define PIPA_SNS_LUX_MAX 0x2FFFFu' 'limit of the descriptor'
mut pipa_sns_switch.h 'milli_lux > 0 ?' 'milli_lux != 0 ?' 'negative light'
mut elish_qmi_sns.c 'return g_sns_ticks > SNS_SEARCH_TICKS;' 'return TRUE;' 'settled after the search'
mut elish_sensors_main.c 'elish_sleep_ms(pipa_sns_pump_ms(g_Display, elish_sns_settled(), g_OffPollMs));' 'elish_sleep_ms(10);' 'the worker uses it'
mut elish_hid_sns.c 'if (kind == HID_RPT_ACCEL && !g_PipaRotate)' 'if (0)' 'honest log'
echo "mutate: $n mutants, $([ $fail = 0 ] && echo 'all killed' || echo 'SOME SURVIVED or not applied')"; exit $fail
