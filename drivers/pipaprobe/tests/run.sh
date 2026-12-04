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
! grep -q 'L"PenEnable"' "$D/../probe.c" || { echo "FAIL: driver still reads PenEnable"; exit 1; }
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
"$O/pen_test"
"$O/frame_test"
exec "$O/cmd_test"
