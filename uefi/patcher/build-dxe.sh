#!/bin/bash
# build-dxe.sh: build OUR DXE drivers from the sources in this repo and put .efi/.depex into an inputs directory
# for pipa_uefi_patch.py. Checked on 28 Dec 2026 on a GitHub runner (Ubuntu 24.04, cross compiler): all five modules build.
# The modules built that way have not been started on a tablet. The commands are the ones our Fedora aarch64 builds used (see release/docs/BUILD-UEFI.*). Linux only. No sudo, no network, no flashing.
#
# usage: build-dxe.sh <edk2-dir> <out-inputs-dir> [<linux-src-dir for genphy.py, only for PipaPcieDxe>]
# edk2 must be tag edk2-stable202405, commit 3e722403cd16388a0e4044e705a2b34c841d76ca, with BaseTools built.
# Our hashes in chain.json come from a native aarch64 gcc 16.2.1 (GCC5, RELEASE). Another compiler gives other bytes:
# then run the patcher with --accept-own-build (the result is checked structurally, not by sha).
set -euo pipefail
E=${1:?edk2 dir}; OUT=${2:?out dir}; LINUX=${3:-}
R=$(cd "$(dirname "$0")/../.." && pwd)            # repo root
[ "$(git -C "$E" rev-parse HEAD)" = 3e722403cd16388a0e4044e705a2b34c841d76ca ] || { echo "edk2 is not 3e722403" >&2; exit 1; }
mkdir -p "$OUT"
WS=$(mktemp -d); trap 'rm -rf "$WS"' EXIT
export WORKSPACE=$WS PACKAGES_PATH=$E:$R/uefi EDK_TOOLS_PATH=$E/BaseTools PYTHONDONTWRITEBYTECODE=1
export GCC5_AARCH64_PREFIX=${GCC5_AARCH64_PREFIX:-}   # set to aarch64-linux-gnu- when cross compiling
set +u; cd "$E" && source ./edksetup.sh BaseTools >/dev/null; set -u
B=$WS/Build/PipaRtcPkg/RELEASE_GCC5/AARCH64
mod() {   # <inf> [build flags...]
  local inf=$1; shift
  ( cd "$R/uefi" && build -a AARCH64 -t GCC5 -b RELEASE -p PipaRtcPkg/PipaRtcPkg.dsc -m "$inf" "$@" ) >"$WS/build.log" 2>&1 \
    || { tail -30 "$WS/build.log"; echo "BUILD FAIL $inf" >&2; exit 1; }
  local n; n=$(basename "$inf" .inf)
  cp "$(find "$B" -name "$n.efi" | head -1)" "$OUT/$n.efi"
  cp "$(find "$B" -path "*OUTPUT/$n.depex" | head -1)" "$OUT/$n.depex"
}
mod PipaRtcPkg/PipaRtcInfoDxe/PipaRtcInfoDxe.inf
mod PipaRtcPkg/PipaRtcTimeDxe/PipaRtcTimeDxe.inf
mod PipaRtcPkg/PipaVregDxe/PipaVregDxe.inf
mod PipaRtcPkg/PipaProfileSelectDxe/PipaProfileSelectDxe.inf
if [ -n "$LINUX" ]; then
  # PHY table: generated from a Linux tree (GPL-2.0 data), never committed
  python3 -I "$R/uefi/tools/genphy.py" "$LINUX/drivers/phy/qualcomm" > "$R/uefi/PipaRtcPkg/PipaPcieDxe/PipaPciePhyTbl.h"
  mod PipaRtcPkg/PipaPcieDxe/PipaPcieDxe.inf -D PIPA_PCIE_MAX_STEP=9 -D PIPA_D3F_SSDT=1 -D PIPA_D3F_OEMID=1 \
      -D PIPA_PCIE_SMMU_BYPASS=8 -D PIPA_PCIE_HALT=0 -D PIPA_PCIE_SMMU8_WIN=1 -D PIPA_PCIE_BDF_WRITE=1
else
  echo "note: PipaPcieDxe skipped (needs the Linux tree for genphy.py): stage r13/r13a not buildable" >&2
fi
# safety check used by our builds: the real Vreg driver must contain the vote
python3 -I "$R/uefi/tools/check_vote.py" "$OUT/PipaVregDxe.efi" --expect present
( cd "$OUT" && sha256sum *.efi *.depex )
echo "inputs written to $OUT; compare with uefi/patcher/chain.json (inputs)"
