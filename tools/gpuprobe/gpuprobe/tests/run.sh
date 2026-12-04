#!/usr/bin/env bash
# run.sh [a650_gmu.bin] -- host tests of pipagpuprobe 1a; logs into gpuprobe/tests/out/. Binaries go to a temp dir.
# 1. gpuprobe_core_tests (our core: masks, gates, whitelist, rollback, before = after) + the journal of the runs;
# 2. UniXNU GpuPowerBoardTests; 3. UniXNU A650GmuTests with the 0x26000 GMU window (synthetic firmware, and the real
#    a650_gmu.bin if given -- the firmware is not in the repo).
set -euo pipefail
T=$(cd "$(dirname "$0")" && pwd); R=$(cd "$T/../.." && pwd); O=$T/out; B=$(mktemp -d); trap 'rm -rf "$B"' EXIT
mkdir -p "$O"
CF=(-std=c11 -Wall -Wextra -Werror)
{
  echo "# $(date -u +%Y-%m-%dT%H:%M:%SZ) $(cc --version | head -1)"
  echo "+ cc ${CF[*]} -I.. -I../../vendor/unixnu/pipa gpuprobe_core_tests.c ../gpuprobe_core.c"
  cc "${CF[@]}" -I"$R/gpuprobe" -I"$R/vendor/unixnu/pipa" "$T/gpuprobe_core_tests.c" "$R/gpuprobe/gpuprobe_core.c" -o "$B/core"
  timeout 20 "$B/core" "$O/gpuprobe_core_journal.txt" && echo "rc=0" || echo "rc=$?"
} > "$O/gpuprobe_core_tests.txt" 2>&1
{
  echo "+ cc ${CF[*]} GpuPowerBoardTests.c"
  cc "${CF[@]}" "$R/vendor/unixnu/pipa/GpuPowerBoardTests.c" -o "$B/gpb"
  timeout 20 "$B/gpb" && echo "rc=0" || echo "rc=$?"
} > "$O/GpuPowerBoardTests.txt" 2>&1
{
  echo "+ cc ${CF[*]} -D_POSIX_C_SOURCE=200809L A650Gmu.c A650GmuTests.c AdrenoFirmware/*.c (A650_GMU_CORE_BYTES 0x26000)"
  cc "${CF[@]}" -D_POSIX_C_SOURCE=200809L -I"$R/vendor/unixnu/pipa" -I"$R/vendor/unixnu/AdrenoFirmware" \
     "$R/vendor/unixnu/pipa/A650Gmu.c" "$R/vendor/unixnu/pipa/A650GmuTests.c" "$R"/vendor/unixnu/AdrenoFirmware/AdrenoFirmware.c \
     "$R"/vendor/unixnu/AdrenoFirmware/AdrenoHfi.c "$R"/vendor/unixnu/AdrenoFirmware/AdrenoHfiStartup.c \
     "$R"/vendor/unixnu/AdrenoFirmware/AdrenoHfiVotes.c -o "$B/gmu"
  echo "--- synthetic firmware"
  timeout 20 "$B/gmu" && echo "rc=0" || echo "rc=$?"
  if [ "${1:-}" ]; then echo "--- $1 sha256 $(sha256sum "$1" | cut -d' ' -f1)"; timeout 20 "$B/gmu" "$1" && echo "rc=0" || echo "rc=$?"; fi
} > "$O/A650GmuTests.txt" 2>&1
tail -n 2 "$O"/gpuprobe_core_tests.txt "$O"/GpuPowerBoardTests.txt; tail -n 4 "$O"/A650GmuTests.txt
