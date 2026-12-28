#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# mutate.sh - mutation check of the D2-2 (pen-mode) host tests. Each mutation is an exact string replacement in a COPY of
# the driver directory (the original is not touched); tests/run.sh must fail on the mutant (KILLED).
# A surviving mutant or a replacement that is not found -> exit 1. Installs nothing, needs no network.
set -u
D=$(cd "$(dirname "$0")/.." && pwd); W=$(mktemp -d); trap 'rm -rf "$W"' EXIT
fail=0; n=0
mut() { # file | from | to | description
  local f=$1 a=$2 b=$3 why=$4 m="$W/m$n"; n=$((n+1))
  rm -rf "$m"; mkdir -p "$m"; cp -r "$D/." "$m/"
  if ! python3 -I -c 'import sys;p,a,b=sys.argv[1:4];s=open(p,encoding="utf-8").read();c=s.count(a);sys.exit(3) if c!=1 else open(p,"w",encoding="utf-8").write(s.replace(a,b))' "$m/$f" "$a" "$b"; then
    echo "NOT APPLIED  $why"; fail=1; return
  fi
  if timeout 60 bash "$m/tests/run.sh" "$m" >"$m/out.txt" 2>&1; then echo "SURVIVED     $why"; fail=1; else echo "KILLED       $why: $(grep -m1 -E "FAIL|error" "$m/out.txt" | cut -c1-110)"; fi
}
# the base without edits has to be green: else every KILLED means nothing
mkdir -p "$W/base"; bash "$D/tests/run.sh" "$W/base" >"$W/base.txt" 2>&1 || { echo "BASE IS RED"; tail -20 "$W/base.txt"; exit 1; }
mut pen.h '(bits != 3)' '(bits == 3)' 'LOW polarity in PenDockLevel'
mut pen.h '(mode == PEN_DOCK_HIGH) ?' '(mode == PEN_DOCK_LOW) ?' 'PenDock 2 = HIGH'
mut pen.h '#define PEN_DOCK_MS      50UL' '#define PEN_DOCK_MS      0UL' 'Hall debounce 50 ms'
mut pen.h 'if (nd && !d->docked) d->docks++;' 'd->docks++;' 'Hall_Docks only on transition'
mut pen.h 'if (b2) fl |= PEN_F_INVERT;' ';' 'Invert in range with PenBtn2'
mut pen.h 'if (!s->active || !(s->last.flags & (PEN_F_TIP | PEN_F_ERASER))) s->erasing = b2;' 's->erasing = b2;' 'eraser latched at touch-down'
mut pen.h 'b2 = (UCHAR)((s->btn2 && (f->btn & 0x02)) ? 1 : 0);' 'b2 = (UCHAR)(((f->btn & 0x02)) ? 1 : 0);' 'PenBtn2 = 0 ignores b1'
mut pen.h 'if (s->tiltFlip & 2) ty' 'if (s->tiltFlip & 1) ty' 'PenTilt bit1 = Y'
mut pen.h 'g < PEN_RATE_GAP_MS' 'g <= PEN_RATE_GAP_MS' 'stroke gap limit 250 ms'
mut pen.h 'r->lastMs = now; if (r->lastMs == 0) r->lastMs = 1;' 'r->lastMs = now;' 'time 0 in PenRateStep'
mut pen.h 'if (f->btn & 0x01) fl |= PEN_F_BARREL;' ';' 'Barrel = b0'
mut probe.c 'return (c->DockMode != PEN_DOCK_OBS && c->HallOk && c->Dock.docked) ? TRUE : FALSE;' 'return (c->DockMode != PEN_DOCK_OBS && c->Dock.docked) ? TRUE : FALSE;' 'filter only with Hall_Ok'
mut probe.c 'return (c->DockMode != PEN_DOCK_OBS && c->HallOk && c->Dock.docked) ? TRUE : FALSE;' 'return (c->HallOk && c->Dock.docked) ? TRUE : FALSE;' 'PenDock 0 = statistics only'
mut probe.c 'c->DockMode, now) && PrbDockSuppress(c)) PrbPenLift(c);' 'c->DockMode, now) && PrbDockSuppress(c)) { }' 'release at once when put on the magnet'
mut probe.c 'if (c->Dock.init && (now - c->HallLastMs) < HALL_MS) return;' 'if (c->Dock.init && (now - c->HallLastMs) < 1) return;' 'Hall read every 10 ms'
mut probe.c 'if (f.dist != 0 || f.p != 0) PenRateStep' 'PenRateStep' 'rate only in range'
mut probe.c 'if (c->HallOk && c->Dock.docked) c->PenDockFr++;' 'if (c->Dock.docked) c->PenDockFr++;' 'Pen_DockFr only with Hall_Ok'
mut probe.c 'c->PenDockSup++;' ';' 'Pen_DockSup counter'
mut probe.c 'if (c->DispState == 0) {                     /* pen-mode Z1' 'if (c->DispState == 1) {                     /* pen-mode Z1' 'Z1 display off'
mut probe.c 'c->Hall = (PUCHAR)MmMapIoSpaceEx(pa, 3 * 0x1000, PAGE_READONLY | PAGE_NOCACHE);' 'c->Hall = (PUCHAR)MmMapIoSpaceEx(pa, 3 * 0x1000, PAGE_READWRITE | PAGE_NOCACHE);' 'Hall PAGE_READONLY only'
mut probe.c '        c->HallEn = (PrbReadParam(L"PenHall", 0) == 1) ? TRUE : FALSE;   /* U1: default 0 = TLMM WEST is not mapped */
    }' '    }
        c->HallEn = (PrbReadParam(L"PenHall", 0) == 1) ? TRUE : FALSE;' 'new keys only with PenMode != 0'
# review cc81f01: U1 (PenHall, Hall_Pend marker) and U2 (pull-up)
mut probe.c 'if ((c->PenOn || c->PenWatch) && c->HallEn && c->Hall == NULL' 'if ((c->PenOn || c->PenWatch) && c->Hall == NULL' 'U1 map only with PenHall'
mut probe.c 'if ((c->PenOn || c->PenWatch) && c->HallEn && c->Hall == NULL' 'if (c->HallEn && c->Hall == NULL' 'U1 map only with PenMode 1/2'
mut probe.c 'if (PrbDevGet(c, L"Hall_Pend", 0) != 0) {' 'if (0) {' 'U1 marker from last time = skip'
mut probe.c 'PrbDevSet(c, L"Hall_Pend", 1);       /* armed' ';       /* armed' 'U1 marker BEFORE map'
mut probe.c 'if (c->HallPend) { c->HallPend = FALSE; PrbDevSet(c, L"Hall_Pend", 0); }   /* U1' ';   /* U1' 'U1 clear marker after the first read'
mut probe.c '    if (c->HallPend) { c->HallPend = FALSE; PrbDevSet(c, L"Hall_Pend", 0); }
}' '}' 'U1 clear marker on clean stop'
mut probe.c 'c->HallSkip = 1;                     /* last time' ';                     /* last time' 'U1 Hall_Skip in context'
mut probe.c 'c->HallEn = (PrbReadParam(L"PenHall", 0) == 1) ? TRUE : FALSE;' 'c->HallEn = (PrbReadParam(L"PenHall", 1) != 0) ? TRUE : FALSE;' 'U1 PenHall default 0'
mut pipaprobe.inf 'HKR,Parameters,PenHall,0x00010003,0' 'HKR,Parameters,PenHall,0x00010003,1' 'U1 INF PenHall 0'
mut probe.c 'c->HallOk = PenHallCfgOk(c->HallCfg0, c->HallCfg1);' 'c->HallOk = 1UL;' 'U2 Hall_Ok from CFG'
mut pen.h '#define PEN_HALL_CFG_MASK  ((0xFUL << 2) | (1UL << 9) | 3UL)' '#define PEN_HALL_CFG_MASK  ((0xFUL << 2) | (1UL << 9))' 'U2 pull-up in mask'
mut pen.h ' && (cfg1 & PEN_HALL_CFG_MASK) == PEN_HALL_CFG_WANT)' ')' 'U2 both pins'
# pen-sprint: PenEnable
mut pen.h 'return (enable == 1UL) ? PenModeFromReg(mode) : PEN_MODE_OFF;' 'return (enable != 0UL) ? PenModeFromReg(mode) : PEN_MODE_OFF;' 'PenEnable only 1 = on'
mut pen.h 'return (enable == 1UL) ? PenModeFromReg(mode) : PEN_MODE_OFF;' 'return PenModeFromReg(mode);' 'PenEnable 0 ignored'
mut pen.h '#define PEN_ENABLE_DEF   1UL' '#define PEN_ENABLE_DEF   0UL' 'PenEnable default 1'
mut probe.c 'c->PenMode = PenModeEffective(c->PenEnable, PrbReadParam(L"PenMode", 0));' 'c->PenMode = PenModeFromReg(PrbReadParam(L"PenMode", 0));' 'the driver uses PenEnable'
mut pipaprobe.inf 'HKR,Parameters,PenEnable,0x00010001,1' 'HKR,Parameters,PenEnable,0x00010003,1' 'INF PenEnable overwrites'
# 1.0.0.54: OffPollMs, PalmReject
mut probe.c 'if (irqMode && c->DispState == 0 && c->OffPollMs != 0) {' 'if (irqMode && c->OffPollMs != 0) {' 'slow only with the display off'
mut probe.c 'if (irqMode && c->DispState == 0 && c->OffPollMs != 0) {' 'if (irqMode && c->DispState != 1 && c->OffPollMs != 0) {' 'dimmed and unknown display = as before'
mut probe.c 'if (irqMode && c->DispState == 0 && c->OffPollMs != 0) {' 'if (irqMode && c->DispState == 0) {' 'OffPollMs 0 = as 1.0.0.53'
mut probe.c '        if (c->TmrHeld) { (VOID)ExSetTimerResolution(0, FALSE); c->TmrHeld = FALSE; }
        c->OffWaits++;' '        c->OffWaits++;' 'the 1 ms timer is released'
mut probe.c '    if (irqMode && !c->TmrHeld) { (VOID)ExSetTimerResolution(10000, TRUE); c->TmrHeld = TRUE; }
    due' '    due' 'the 1 ms timer comes back'
mut probe.c 'objs[0] = &c->StopEvt; objs[1] = &c->DispEvt;
        due.QuadPart = -(LONGLONG)c->OffPollMs' 'objs[0] = &c->StopEvt; objs[1] = &c->StopEvt;
        due.QuadPart = -(LONGLONG)c->OffPollMs' 'DispEvt ends the wait'
mut probe.c 'if (buf[pos + 5] == TCH_W_PALM) {' 'if (buf[pos + 4] == TCH_W_PALM) {' 'palm = byte 5'
mut probe.c '!(c->PalmMask & (1UL << cid)) && buf[pos + 5] > c->WMax' 'buf[pos + 5] > c->WMax' 'width of fingers only'
mut probe.c 'c->PalmMask |= 1UL << cid;' 'c->PalmMask = 1UL << cid;' 'mask of palms'
mut probe.c '            c->PalmMask &= cur; ' '            ' 'after the release the number is free again'
mut probe.c 'c->PrevMask = 0; c->PalmMask = 0; c->LiftPending = FALSE; return TRUE;' 'c->PrevMask = 0; c->LiftPending = FALSE; return TRUE;' 'LiftAll clears the palm'
mut probe.c '{ c->PrevMask = 0; c->PalmMask = 0; }' 'c->PrevMask = 0;' 'ResetTouch clears the palm'
mut touch.h '(palmOn && (palmMask' '((palmMask' 'PalmReject 0 = as 1.0.0.53'
mut touch.h 'return (UCHAR)((palmOn && (palmMask & (1UL << cid))) ? f : (f | 0x04));' 'return (UCHAR)(f | 0x04);' 'palm without confidence'
mut touch.h '#define TCH_OFF_MAX  200UL' '#define TCH_OFF_MAX  2000UL' 'at most 200 ms'
echo "mutate: $n mutants, $([ $fail = 0 ] && echo 'all killed' || echo 'SOME SURVIVED or not applied')"
exit $fail
