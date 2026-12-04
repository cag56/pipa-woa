#!/bin/bash
# tools/scaletest/run.sh - native aarch64 test of pipa_scale.cxx: NEON result == per-pixel reference,
# for x1.5 and x2, all four rotations, full frames and random dirty rects (incremental == full).
set -e
D=$(cd "$(dirname "$0")" && pwd); B=${1:-$D/build}; mkdir -p "$B"
# pipa_scale.cxx includes "bdd.hxx": build from a copy next to a shim bdd.hxx that pulls the real pipadod.hxx parts
cp "$D/../../pipa_scale.cxx" "$B/pipa_scale.cxx"
{ echo '#include "bdd_shim.hxx"'; sed -n '/typedef struct _PIPA_SCALE_JOB/,/^VOID PipaScaleRect/p' "$D/../../pipadod.hxx";
  echo 'VOID GetPitches(const BLT_INFO*, LONG*, LONG*); BYTE* GetRowStart(const BLT_INFO*, const RECT*);'; } > "$B/bdd.hxx"
cp "$D/bdd_shim.hxx" "$B/"
# the stock GetPitches/GetRowStart from bltfuncs.cxx, extracted verbatim
{ echo '#include "bdd.hxx"'; echo '#define BDD_LOG_ASSERTION1(a,b)';
  sed -n '/^VOID GetPitches(/,/^}/p;/^BYTE\* GetRowStart(/,/^}/p' "$D/../../bltfuncs.cxx"; } > "$B/rowfuncs.cxx"
for neon in 1 0; do
  extra=""; [ $neon = 0 ] && extra="-DPIPA_SCALAR_ONLY"
  ${CXX:-g++} -O2 -std=c++17 -Wall -Wno-unused-function -Wno-unknown-pragmas $extra -I"$B" "$B/pipa_scale.cxx" "$B/rowfuncs.cxx" "$D/test.cpp" -o "$B/scaletest$neon"
  "$B/scaletest$neon" && echo "PASS (NEON=$neon)"
done
