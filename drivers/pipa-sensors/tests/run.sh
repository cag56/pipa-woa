#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause-Patent
# worker_test: the real worker, the real sensor search and the real report builder of the driver, cut out of the sources. $1 = work folder
set -eu
D=$(cd "$(dirname "$0")" && pwd); S="$D/../src"; O=${1:-$(mktemp -d)}
sed -n '/^#define HID_RPT_ACCEL/,/^#define HID_RPT_COMP/p;/^#pragma pack(push/,/^static HID_SNS_ORIENT_IN g_LastOrient;/p;/^static u16 elish_heading_cdeg/,/^static u32 g_hid_feat_logs/p;/^static BOOLEAN g_hid_sub_logged/,$p' "$S/elish_hid_sns.c" > "$O/hid.inc"
sed -n '/^#define SNS_SEARCH_TICKS/p;/^BOOLEAN elish_sns_settled/p;/^void elish_sns_tick(void)/,/^}/p' "$S/elish_qmi_sns.c" > "$O/tick.inc"
sed -n '/^static VOID SensorWorkerThread/,/^}/p' "$S/elish_sensors_main.c" > "$O/worker.inc"
cc -std=c11 -I"$O" -I"$S" -Wall -Wextra -Werror -Wno-unused -Wno-unknown-pragmas -o "$O/worker_test" "$D/worker_test.c"
if grep -q g_OffPollMs "$S/elish_sensors_main.c"; then
  grep -q 'g_OffPollMs = pipa_sns_off_poll(pipa_reg_dword(L"OffPollMs", PIPA_SNS_REG_MISSING));' "$S/elish_sensors_main.c" \
    && grep -q '^HKR,Parameters,OffPollMs,0x00010003,100' "$D/../pkg/pipa-sensors.inf" && grep -q '^HKR,Parameters,RotateEnable,0x00010003,0' "$D/../pkg/pipa-sensors.inf" \
    && [ "$(grep -c 'PoRegisterPowerSettingCallback(' "$S/elish_sensors_main.c")" = 1 ] && [ "$(grep -c 'PoUnregisterPowerSettingCallback(' "$S/elish_sensors_main.c")" = 1 ] \
    || { echo "FAIL: OffPollMs wiring"; exit 1; }
fi
"$O/worker_test"
