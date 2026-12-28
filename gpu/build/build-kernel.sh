#!/usr/bin/env bash
# SPDX-License-Identifier: AGPL-3.0-or-later
# build-kernel.sh SRC TOOLS OUT -- Adreno650.sys (ARM64, not signed) with clang 18.1.8, on Windows in Git Bash.
#   SRC    the folder src that fetch-source.sh made;  TOOLS  what "python toolchain.py TOOLS" made;  OUT  a new folder
# The build is reproducible: the last line compares the file with the one that ran on the tablet (before it was signed).
# It installs, loads and signs nothing.
set -euo pipefail
export LC_ALL=C
[ $# = 3 ] || { sed -n '3,6p' "$0"; exit 2; }
WANT=57562aad8a660658fbe12ddc2fbb06ea8b946f6a6120bcec0b751fec3b7491e3
FULL=2a9715b7d8304876de8ee513127e47448d348072         # name of this state in our work tree; it stands in the version resource
SRC_DIR=$(cd "$1" && pwd); T=$(cygpath -m "$(cd "$2" && pwd)"); [ -f "$T/READY" ] || { echo "no tools in $T: python toolchain.py $2"; exit 2; }
mkdir "$3"; OUT=$(cd "$3" && pwd); mkdir "$OUT/src" "$OUT/obj"; cp -r "$SRC_DIR/kmd" "$OUT/src/"
export MSYS2_ARG_CONV_EXCL='*' MSYS_NO_PATHCONV=1
cd "$OUT/src"                       # only relative names from here on, so that no path of this machine is in the file
LOG=../warnings.log; : > $LOG

SRC="ddi.c hw.c disp.c disp_mpo.c dp.c eng.c msm.c a740_sched.c log.c $(cd kmd/src && ls | grep "^pipa.*\.c$" | xargs || true)"

F=(--target=aarch64-pc-windows-msvc /nologo /c /kernel /O2 /GS- /Gy /W2
  -Wno-microsoft-anon-tag -Wno-pragma-pack -Wno-ignored-pragma-intrinsic -Wno-unknown-pragmas
  -Wno-nonportable-include-path -Wno-ignored-attributes -Wno-unused-function -fms-compatibility-version=19.40
  /D_ARM64_ /DARM64 /D_WIN64 /D_KERNEL_MODE /DWINNT=1 /D_WIN32_WINNT=0x0A00 /DWINVER=0x0A00
  /DNTDDI_VERSION=0x0A000010 /DPOOL_ZERO_DOWN_LEVEL_SUPPORT=1 /D_USE_DECLSPECS_FOR_SAL=0 -D__ptr32= -D__ptr64=
  /X /Brepro)                       # the last line is ours: no headers of this machine, no time in the .obj
I=(/imsvc "$T/inc/km" /imsvc "$T/inc/km/crt" /imsvc "$T/inc/shared")
L=(/nologo /driver /subsystem:native,10.00 /entry:DriverEntry /machine:arm64 /nodefaultlib /incremental:no /release /tsaware:no
  /merge:.impcall=.rdata /merge:.00cfg=.rdata /Brepro)

printf '%s\n' '1 VERSIONINFO' 'FILEVERSION 1,0,108,1' 'PRODUCTVERSION 1,0,108,1' 'FILEOS 0x40004L' 'FILETYPE 0x3L' 'FILESUBTYPE 0x4L' \
  'BEGIN BLOCK "StringFileInfo" BEGIN BLOCK "040904B0" BEGIN' \
  'VALUE "FileDescription", "Adreno 650 WDDM driver, pipa\0"' 'VALUE "FileVersion", "1.0.108.1\0"' \
  'VALUE "InternalName", "Adreno650.sys\0"' 'VALUE "OriginalFilename", "Adreno650.sys\0"' \
  "VALUE \"ProductVersion\", \"commit $FULL\\0\"" 'END END BLOCK "VarFileInfo" BEGIN VALUE "Translation", 0x0409, 1200 END END' > ../obj/version.rc
"$T/bin/llvm-rc.exe" /nologo /C 1252 /FO ../obj/version.res ../obj/version.rc

objs=(); bad=
for f in $SRC; do
  timeout 300 "$T/bin/clang-cl.exe" "${F[@]}" /Ikmd /Ikmd/src "${I[@]}" "kmd/src/$f" "/Fo../obj/${f%.c}.obj" 2>> $LOG || bad="$bad $f"
  objs+=("../obj/${f%.c}.obj")
done
[ -z "$bad" ] || { echo "FAILED:$bad"; grep -E ' error: ' $LOG | head -60; echo "OUT $OUT"; exit 1; }
"$T/bin/clang.exe" --target=aarch64-pc-windows-msvc -c kmd/src/smc_arm64.S -o ../obj/smc_arm64.obj
timeout 300 "$T/bin/lld-link.exe" "${L[@]}" /out:../Adreno650.sys /map:../Adreno650.map "${objs[@]}" ../obj/smc_arm64.obj ../obj/version.res \
  "/libpath:$T/lib/km" ntoskrnl.lib hal.lib displib.lib libcntpr.lib bufferoverflowfastfailk.lib 2>&1 | tee -a $LOG
cd "$OUT"; rm -rf obj; echo "warnings: $(grep -c 'warning:' warnings.log || true)"
"$T/bin/llvm-readobj.exe" --file-headers Adreno650.sys | grep -q 'IMAGE_FILE_MACHINE_ARM64 ' || { echo "not ARM64"; exit 1; }
GOT=$(sha256sum < Adreno650.sys | cut -c1-64); echo "$GOT  Adreno650.sys"
if [ "$GOT" = $WANT ]; then echo "SAME as the driver that ran on the tablet, before signing"; else echo "DIFFERENT from the driver that ran on the tablet"; exit 3; fi
