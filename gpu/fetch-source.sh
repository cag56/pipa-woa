#!/usr/bin/env bash
# SPDX-License-Identifier: AGPL-3.0-or-later
# fetch-source.sh DIR -- the complete source of the GPU driver: the public base at a fixed commit + patches/ + files/.
#   DIR/src   kmd (kernel driver), d3d11-dxvk, umd-mesa and umd-patches (libraries), as they ran on the tablet on 28 Dec 2026
#   BASE_URL  another address of the same base (a mirror, a git bundle); the checks stay the same
# Every step is compared with a fixed git tree hash; the script stops at the first difference.  It installs nothing.
set -euo pipefail
export LC_ALL=C GIT_CONFIG_NOSYSTEM=1 GIT_CONFIG_GLOBAL=/dev/null
URL=${BASE_URL:-https://github.com/JopangJovan/windows_oem_xiaomi_umi.git}
COMMIT=7217db8d294a369e29b9e1b5b25f6300495b31dd        # 23 Dec 2026
T_BASE=a8ecc2ceb501a08cb1123b2200aedee91a23ef0e        # Source/GPU without its one ready binary
T_PORT=019c8f4485c76e2a8fbb7efae02b48c9b1e3db27        # + patches/nishant713
T_KMD=d445142ef2be100451c4f992a937eb7371f09a5b        # + patches/pipa/0001, 0002 and files/kmd
declare -A PART=([kmd]=eedd40b997681b6ca35a5cfa54c0215506cd6ee1 [d3d11-dxvk]=84c7e45459d4e9baa06973881b231b13b288f0da
  [umd-mesa]=ac366e4d8fc9b66ed56c6ee1770ec888f4d3f6a5 [umd-patches]=49ee4c7af0889e41dc088aa0f9c1e88c94103241)
[ $# = 1 ] || { sed -n '3,6p' "$0"; exit 2; }
HERE=$(cd "$(dirname "$0")" && pwd); [ ! -e "$1" ] || { echo "STOP: $1 exists"; exit 2; }
mkdir -p "$1/base"; OUT=$(cd "$1" && pwd); cd "$OUT/base"
same() { local t; t=$(git write-tree); [ "$t" = "$2" ] || { echo "STOP: $1 is tree $t, not $2"; exit 1; }; echo "ok   $1  $t"; }
add()  { (cd "$HERE/files" && find "$@" -type f | sort) | while read -r f; do git update-index --add --cacheinfo "100644,$(git hash-object -w --no-filters "$HERE/files/$f"),$f"; done; }
use()  { git apply --cached --whitespace=nowarn "$1"; echo "     $(basename "$1")"; }

git init -q .; git config core.autocrlf false; git config core.filemode false
git remote add origin "$URL"; git config remote.origin.promisor true; git config remote.origin.partialclonefilter blob:none
git fetch -q --depth 1 --filter=blob:none origin "$COMMIT"
[ "$(git rev-parse FETCH_HEAD)" = "$COMMIT" ] || { echo "STOP: another commit"; exit 1; }
git sparse-checkout set --no-cone /Source/GPU/; git checkout -q --detach "$COMMIT"     # brings the files in one go
git read-tree "$COMMIT:Source/GPU"
git update-index --force-remove tools/dpu6_probe.sys                                   # a ready driver: not wanted, not needed
for f in apply_freedreno_ogl apply_turnip_27 verify_freedreno_ogl; do                    # no execute bit, as in our tree
  git update-index --cacheinfo "100644,$(git rev-parse ":umd-mesa/$f.py"),umd-mesa/$f.py"; done
same "base" $T_BASE
for p in "$HERE"/patches/nishant713/*.patch; do use "$p"; done
same "port to this tablet" $T_PORT
use "$HERE/patches/pipa/0001-kernel-driver-1.0.108.1.patch"; use "$HERE/patches/pipa/0002-kernel-driver-tests.patch"; add kmd
same "kernel driver" $T_KMD
use "$HERE/patches/pipa/0003-d3d11-library.patch"; use "$HERE/patches/pipa/0004-vulkan-wddm-layer.patch"; add d3d11-dxvk umd-patches
all=$(git write-tree)
for d in kmd d3d11-dxvk umd-mesa umd-patches; do
  t=$(git rev-parse "$all:$d"); [ "$t" = "${PART[$d]}" ] || { echo "STOP: $d is tree $t, not ${PART[$d]}"; exit 1; }; echo "ok   $d  $t"
done
mkdir "$OUT/src"; git checkout-index -a --prefix="$OUT/src/"
echo "source in $OUT/src"
