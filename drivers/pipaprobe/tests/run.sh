#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Host tests of pipaprobe: pen packet parser (pen.h) and pen code cut out of probe.c. Installs nothing;
# binaries go to directory $1 (default: a new mktemp directory).
set -eu
D=$(cd "$(dirname "$0")" && pwd); O=${1:-$(mktemp -d)}
sed -n '/^#define RID_FINGER/,/^};/p' "$D/../probe.c" > "$O/touch_desc.inc"
cc -std=c11 -I"$O" -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -o "$O/pen_test" "$D/pen_test.c" \
  || cc -std=c11 -I"$O" -Wall -Wextra -Werror -o "$O/pen_test" "$D/pen_test.c"
sed -n '/^#define PEN_CMD  /,/^#define PEN_WHY_DISPON/p;/^static VOID PrbPenArm(/,/^}/p;/^static VOID PrbPenDisarm(/p;/^static VOID PrbPenCmdStep(/,/^}/p' \
  "$D/../probe.c" > "$O/pen_cmd.inc"
cc -std=c11 -I"$O" -Wall -Wextra -Werror -o "$O/cmd_test" "$D/cmd_test.c"
# pen-mode: PrbPenFrame (statistics / report) and a check that the parser call sits only under PenOn || PenWatch
sed -n '/^static VOID PrbPenLift(/,/^}/p;/^static BOOLEAN PrbDockSuppress(/,/^}/p;/^#define HALL_MS/p;/^static VOID PrbHallTick(/,/^}/p;/^static VOID PrbHallStart(/,/^}/p;/^static VOID PrbHallStop(/,/^}/p;/^static VOID PrbPenStatsInit(/,/^}/p;/^static VOID PrbPenFrame(/,/^}/p' \
  "$D/../probe.c" > "$O/pen_frame.inc"
cc -std=c11 -I"$O" -Wall -Wextra -Werror -o "$O/frame_test" "$D/frame_test.c"
n=$(grep -c 'PrbPenFrame(c, buf)' "$D/../probe.c"); g=$(grep -c 'if (c->PenOn || c->PenWatch) PrbPenFrame(c, buf);' "$D/../probe.c")
[ "$n" = 1 ] && [ "$g" = 1 ] || { echo "FAIL: PrbPenFrame call is not guarded by PenOn || PenWatch ($n/$g)"; exit 1; }
# pen-sprint: PenEnable is the main switch: read once, through PenModeEffective, default PEN_ENABLE_DEF (=1)
[ "$(grep -c 'L"PenEnable"' "$D/../probe.c")" = 1 ] && grep -q 'c->PenEnable = PrbReadParam(L"PenEnable", PEN_ENABLE_DEF);' "$D/../probe.c" \
  && grep -q 'c->PenMode = PenModeEffective(c->PenEnable, PrbReadParam(L"PenMode", 0));' "$D/../probe.c" \
  || { echo "FAIL: PenEnable is not the master switch over PenMode"; exit 1; }
grep -q '^HKR,Parameters,PenEnable,0x00010001,1$' "$D/../pipaprobe.inf" && grep -q '^HKR,Parameters,PenMode,0x00010001,1$' "$D/../pipaprobe.inf" \
  || { echo "FAIL: INF pen defaults (PenEnable=1, PenMode=1, overwrite)"; exit 1; }
# D2-2: Hall is read-only: TLMM WEST is mapped PAGE_READONLY only and there is no WRITE_REGISTER through c->Hall
grep -q 'TLMM_WEST + 136 \* 0x1000);' "$D/../probe.c" && grep -q 'MmMapIoSpaceEx(pa, 3 \* 0x1000, PAGE_READONLY | PAGE_NOCACHE)' "$D/../probe.c" \
  || { echo "FAIL: Hall mapping is not the reviewed read-only one"; exit 1; }
! grep -n 'WRITE_REGISTER.*c->Hall' "$D/../probe.c" || { echo "FAIL: write through c->Hall"; exit 1; }
# D2-2: the new keys are read only inside if (c->PenMode != PEN_MODE_OFF) (mode 0 = exactly v31)
awk '/if \(c->PenMode != PEN_MODE_OFF\) \{/{f=1} f&&/^    \}/{f=0} /L"Pen(Dock|Btn2|Tilt|Hall)"/{ if(!f) bad=1; n++ } END{ exit (bad || n != 4) }' "$D/../probe.c" \
  || { echo "FAIL: PenDock/PenBtn2/PenTilt/PenHall read outside the PenMode != 0 block"; exit 1; }
# U1: TLMM WEST is mapped only in PrbHallStart, which is called exactly once
[ "$(grep -c 'TLMM_WEST + 136' "$D/../probe.c")" = 1 ] && [ "$(grep -c 'PrbHallStart(c, key);' "$D/../probe.c")" = 1 ] \
  || { echo "FAIL: TLMM WEST mapped outside PrbHallStart or PrbHallStart called more than once"; exit 1; }
# U1: PenHall defaults to 0 both in the driver (only value 1 enables it) and in the INF
grep -q 'c->HallEn = (PrbReadParam(L"PenHall", 0) == 1) ? TRUE : FALSE;' "$D/../probe.c" && grep -q '^HKR,Parameters,PenHall,0x00010003,0$' "$D/../pipaprobe.inf" \
  || { echo "FAIL: PenHall default is not 0"; exit 1; }
# 1.0.0.54: touch - the real PrbReportOnce / PrbWdLiftAll / PrbWdResetTouch / PrbIdleWait; for 1.0.0.53 the stand-in of the last one is two old lines
if [ -f "$D/../touch.h" ]; then echo '#include "touch.h"' > "$O/touch_h.inc"; else : > "$O/touch_h.inc"; fi
{ echo '#define RID_FINGER 0x01'; sed -n '/^#pragma pack(push/,/^#pragma pack(pop/p' "$D/../probe.c"; } > "$O/touch_rpt.inc"
{ grep '^#define NVT_MAX_ID ' "$D/../probe.c"; sed -n '/^static BOOLEAN PrbWdLiftAll(/,/^}/p;/^static VOID PrbWdResetTouch(/,/^}/p;/^static VOID PrbReportOnce(/,/^}/p' "$D/../probe.c"
  if grep -q '^static VOID PrbIdleWait(' "$D/../probe.c"; then sed -n '/^static VOID PrbIdleWait(/,/^}/p' "$D/../probe.c"
  else echo 'static VOID PrbIdleWait(PRB_CTX *c, BOOLEAN irqMode) { LARGE_INTEGER due;'
    sed -n '/^        due.QuadPart = irqMode ? -10000 : -100000;/,/^        KeWaitForSingleObject/p' "$D/../probe.c"; echo '}'; fi; } > "$O/touch_code.inc"
cc -std=c11 -I"$O" -I"$D/.." -Wall -Wextra -Werror -Wno-unused -Wno-unused-parameter -o "$O/touch_test" "$D/touch_test.c"
# the new names are read in one place each, value absent = 1.0.0.53; the thread waits only through PrbIdleWait
if [ -f "$D/../touch.h" ]; then
  grep -q 'c->OffPollMs = TchOffPoll(PrbReadParam(L"OffPollMs", 0));' "$D/../probe.c" && grep -q 'c->PalmOn = (PrbReadParam(L"PalmReject", 0) == 1) ? 1UL : 0UL;' "$D/../probe.c" \
    && [ "$(grep -c '^        PrbIdleWait(c, irqMode);' "$D/../probe.c")" = 1 ] && grep -q '^HKR,Parameters,OffPollMs,0x00010003,50' "$D/../pipaprobe.inf" \
    && grep -q '^HKR,Parameters,PalmReject,0x00010003,1' "$D/../pipaprobe.inf" || { echo "FAIL: OffPollMs / PalmReject wiring"; exit 1; }
fi
"$O/touch_test"
"$O/pen_test"
"$O/frame_test"
exec "$O/cmd_test"
