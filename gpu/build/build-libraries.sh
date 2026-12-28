#!/usr/bin/env bash
# SPDX-License-Identifier: AGPL-3.0-or-later
# build-libraries.sh d3d11|vulkan SRC OUT [JOBS] -- one of the two user mode libraries, on Windows in Git Bash.
#   SRC  the folder src that fetch-source.sh made;  OUT  a new folder with a short path
#   d3d11   adreno740_d3d11umd.dll (DXVK behind the Windows D3D11 driver interface);  vulkan  vulkan_a650_a64.dll (Mesa Turnip)
# Both are ARM64X: one file for ARM64 and x64 programs.  Needed in the environment (versions and sums in ../README.md):
#   LLVM_MINGW  folder of llvm-mingw;  WDK_INC  .../Include/10.0.26100.0 with um, shared and km
#   PATH        python 3 with meson, ninja, mako, pyyaml, packaging; glslangValidator; flex (called flex.exe, not win_flex) and win_bison
# DXVK_URL and MESA_URL may name a mirror; the commits stay the same.  The last line compares the file with the one that ran on
# the tablet.  Nothing is installed or signed.
set -euo pipefail
[ $# -ge 3 ] && [ -n "${LLVM_MINGW:-}" ] && [ -n "${WDK_INC:-}" ] || { sed -n '3,11p' "$0"; exit 2; }
WHAT=$1; SRC=$(cd "$2" && pwd); J=${4:-6}; HERE=$(cd "$(dirname "$0")" && pwd)
mkdir -p "$3"; W=$(cd "$3" && pwd); [ -z "$(ls "$W")" ] || { echo "STOP: $W is not empty"; exit 2; }
M=$(cygpath -m "$W"); I=$(cygpath -m "$WDK_INC"); export PATH="$(cygpath -u "$LLVM_MINGW")/bin:$PATH" PYTHONDONTWRITEBYTECODE=1
! command -v win_flex >/dev/null || { echo "STOP: win_flex in PATH: Mesa then passes an option that changes the generated files"; exit 2; }
get() { # folder address commit
  mkdir -p "$1"; ( cd "$1"; git init -q .; git config core.autocrlf false; git config core.eol lf; git fetch -q --depth 1 "$2" "$3"; git checkout -q --detach FETCH_HEAD
  [ "$(git rev-parse HEAD)" = "$3" ] ) || { echo "STOP: $1 is another commit"; exit 2; }; echo "ok   $1 $3"; }
cat > "$W/lf.py" <<'PY'
import pathlib, subprocess, sys          # the patchers write CRLF on Windows: back to LF, as everywhere else
n = 0
for d in map(pathlib.Path, sys.argv[1:]):
    for l in subprocess.run(['git', '-C', str(d), 'status', '--short', '-uall'], capture_output=True, text=True).stdout.splitlines():
        p = d / l[3:]
        if p.is_file() and b'\r\n' in (b := p.read_bytes()): p.write_bytes(b.replace(b'\r\n', b'\n')); n += 1
print(n, 'files back to LF')
PY
check() { local got; got=$(sha256sum < "$1" | cut -c1-64); echo "$got  $(basename "$1")"
  if [ "$got" = "$2" ]; then echo "SAME as the library that ran on the tablet"; else echo "DIFFERENT from the library that ran on the tablet"; exit 3; fi; }
mkdir "$W/out"; cd "$W"

if [ "$WHAT" = d3d11 ]; then
  K=https://github.com/KhronosGroup
  get dxvk "${DXVK_URL:-https://github.com/anonymix007/dxvk}" 086cea5b0008506d2c0779722f088998b0f00982
  get dxvk/include/vulkan $K/Vulkan-Headers 6802bb4733b63ed5efd3adb308a6c885ef180ea1
  get dxvk/include/spirv $K/SPIRV-Headers 04f10f650d514df88b76d25e83db360142c7b174
  get dxvk/subprojects/dxbc-spirv https://github.com/doitsujin/dxbc-spirv 6196cc6c62b7b04acb4f3e713ff3bb1a7e7950fd
  get dxvk/subprojects/dxbc-spirv/submodules/spirv_headers $K/SPIRV-Headers c8ad050fcb29e42a2f57d9f59e97488f465c436d
  mkdir -p r g inc/alias; cp -r "$SRC/d3d11-dxvk" "$SRC/umd-patches" r/
  python -I "$M/r/d3d11-dxvk/apply_dxvk_adreno740.py" "$M/dxvk" > out/patcher.txt 2>&1 || { tail -3 out/patcher.txt; exit 2; }
  python -I lf.py "$M/dxvk" "$M/dxvk/subprojects/dxbc-spirv"
  python -I - "$M/dxvk/src/dxvk/dxvk_device_info.cpp" <<'PY'
import pathlib, sys                      # Turnip on Adreno 650 has no 8 bit storage: DXVK must not ask for it
f = pathlib.Path(sys.argv[1]); s = f.read_bytes().decode(); a = 'ENABLE_FEATURE(vk12, storageBuffer8BitAccess, %s)'
assert s.count(a % 'true') == 1; f.write_bytes(s.replace(a % 'true', a % 'false').encode())
PY
  for p in r/umd-patches/dxvk/*.patch; do git -C dxvk apply --whitespace=nowarn "$M/$p"; echo "     $(basename "$p")"; done
  cp -r r/d3d11-dxvk g/umd; cp -r "$SRC/kmd" kmd      # the library includes headers of the kernel driver by ../../kmd
  export LB_MAP="$I=/home/runner/third/inc;$M=/home/runner/third"     # fixed names in the version of the shader cache
  t=$(date +%s); rc=0
  nice -n 19 mingw32-make -C "$M/g/umd" -k -j "$J" PREFIX=aarch64-w64-mingw32 "BUILD_DIR=$M/g/build" "DXVK_PATH=$M/dxvk" "WDK_INC=$I" \
    "PYTHON=python -I $(cygpath -m "$HERE")/gen-version.py" "EXTRA_FLAGS=-Wframe-larger-than=16384 -fstack-usage -idirafter $M/inc/alias -marm64x" \
    EXTRA_LDFLAGS=-Wl,--no-insert-timestamp > out/build.txt 2>&1 || rc=$?
  echo "make rc=$rc, $(($(date +%s) - t)) s"; [ $rc = 0 ] || { grep -E "error:|undefined symbol|\*\*\*" out/build.txt | sort | uniq -c | head -20; exit 1; }
  cp g/build/dist/adreno740_d3d11umd.dll out/
  check out/adreno740_d3d11umd.dll b5610e2cb34ca7d02fed7ae24d60d4180ff60e3ecde28e6ca1d9d6aa4d06c90f

elif [ "$WHAT" = vulkan ]; then
  get mesa "${MESA_URL:-https://gitlab.freedesktop.org/mesa/mesa.git}" 3b45ed48e81f5237e66199add1d4aaa25150e270
  mkdir ccx; for n in clang clang++; do x86_64-w64-mingw32-clang -O2 -municode "$HERE/ccx.c" -o ccx/aarch64-w64-mingw32-$n.exe; done
  cd mesa; cp -a "$SRC/umd-mesa/overlay/src/freedreno/drm/wddm" src/freedreno/drm/
  python -I "$(cygpath -m "$SRC")/umd-mesa/apply_turnip_27.py" "$M/mesa" > ../out/patcher.txt 2>&1 || { tail -3 ../out/patcher.txt; exit 2; }
  python -I ../lf.py .
  python -I - <<'PY'
import re                                # llvm-mingw brings its own clock_gettime
f = 'src/freedreno/drm/wddm/fd_wddm.c'; s = open(f, 'rb').read().decode()
s, k = re.subn(r'(?m)^int clock_gettime\(int clk.*$', '/* pipa: llvm-mingw provides clock_gettime */', s); assert k; open(f, 'wb').write(s.encode())
PY
  for p in "$SRC"/umd-patches/mesa/*.patch; do git apply --whitespace=nowarn "$p"; echo "     $(basename "$p")"; done
  # a check script of the build that does not know Windows paths; not part of the library
  sed -i 's|^    relpath = FILENAME$|    relpath = FILENAME\n    gsub(/\\\\/, "/", relpath)   # pipa: build host is Windows|' src/freedreno/tests/check_xml_includes.awk
  cd ..; export CCX_BIN=$(cygpath -m "$LLVM_MINGW")/bin; A=aarch64-w64-mingw32
  printf "[binaries]\nc = '$M/ccx/$A-clang.exe'\ncpp = '$M/ccx/$A-clang++.exe'\nar = '$CCX_BIN/llvm-ar.exe'\nstrip = '$CCX_BIN/llvm-strip.exe'\nwindres = '$CCX_BIN/$A-windres.exe'\n[host_machine]\nsystem = 'windows'\ncpu_family = 'aarch64'\ncpu = 'aarch64'\nendian = 'little'\n" > a64.ini
  CA="['-idirafter', '$I/shared', '-Wframe-larger-than=16384', '-fstack-usage']"; LA="['-static', '-Wl,--no-insert-timestamp', '-Wl,--error-limit=0', '-Wl,--no-demangle']"
  nice -n 19 meson setup b mesa --cross-file a64.ini -Dbuildtype=release -Db_ndebug=true -Dplatforms=windows -Dvulkan-drivers=freedreno \
    -Dgallium-drivers= -Dfreedreno-kmds=msm -Dllvm=disabled -Dopengl=false -Degl=disabled -Dgles1=disabled -Dgles2=disabled -Dglx=disabled \
    -Dgbm=disabled -Dvideo-codecs= -Dzstd=disabled -Dexpat=disabled -Dbuild-tests=false -Dvalgrind=disabled -Dlibunwind=disabled \
    -Dmicrosoft-clc=disabled -Dspirv-to-dxil=false -Dzlib:default_library=static "-Dc_link_args=$LA" "-Dcpp_link_args=$LA" \
    "-Dc_args=$CA" "-Dcpp_args=$CA" > out/setup.txt 2>&1 || { tail -15 out/setup.txt; exit 1; }
  slash() { python -I -c "import re; f='b/build.ninja'; s=open(f, encoding='utf-8', newline='').read(); s=re.sub(r'\"-I[^\"]*\"', lambda m: m[0].replace('\\\\\\\\', '/'), s); open(f, 'w', encoding='utf-8', newline='').write(s)"; }   # source names get into the library
  make() { nice -n 19 ninja -C b -k 0 -j "$J" src/freedreno/vulkan/vulkan_freedreno.dll > "$1" 2>&1; }
  slash; t=$(date +%s); rc=0; make out/build.txt || rc=$?; echo "ninja rc=$rc, $(($(date +%s) - t)) s"
  if [ $rc != 0 ]; then
    # second link: 0 for the entry points Turnip does not have (only its own tu_...; in the ARM64 half the same names are weak symbols = 0)
    grep -oE 'undefined symbol: \S+ \(EC symbol\)' out/build.txt | sed 's/undefined symbol: //; s/ (EC symbol)//' | LC_ALL=C sort -u > out/zero.txt || true
    echo "undefined in the half for x64 programs: $(wc -l < out/zero.txt)"
    if grep -vE '^#?_Z[0-9]+tu_[A-Za-z0-9]' out/zero.txt > out/zero-other.txt; then echo "STOP: no functions of Turnip:"; head out/zero-other.txt; exit 1; fi
    grep -E 'error:' out/build.txt | grep -vE 'undefined symbol: |linker command failed' | head -5 || true; [ -s out/zero.txt ] || exit 1
    while read -r n; do printf '.globl "%s"\n.set "%s", 0\n' "$n" "$n"; done < out/zero.txt > b/weaknull.s
    arm64ec-w64-mingw32-clang -c b/weaknull.s -o b/weaknull.o; LA="${LA%]}, '$M/b/weaknull.o']"
    meson configure b "-Dc_link_args=$LA" "-Dcpp_link_args=$LA" > out/setup2.txt 2>&1; nice -n 19 ninja -C b build.ninja >> out/setup2.txt 2>&1; slash
    make out/build2.txt || { grep -E 'error:' out/build2.txt | head; exit 1; }
  fi
  llvm-strip --strip-debug -o out/vulkan_a650_a64.dll b/src/freedreno/vulkan/vulkan_freedreno.dll
  check out/vulkan_a650_a64.dll 2f54ab62b0b81d575b087fe60852450be92086f34f8b96c9a05c75b6b61f323f
else echo "d3d11 or vulkan"; exit 2; fi
