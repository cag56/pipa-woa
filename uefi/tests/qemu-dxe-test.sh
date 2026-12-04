#!/usr/bin/env bash
# Functional smoke test of PipaRtcInfoDxe under QEMU (ArmVirtQemu/AAVMF + UEFI Shell).
# Run 1: load the driver from FAT, reconnect all (new SimpleFS -> protocol notify -> file read),
#        dump RTCInfo + PipaRtcInfoStatus, power off.
# Run 2: fresh boot, dump RTCInfo again (NV persistence in the vars flash).
# usage: qemu-dxe-test.sh <PipaRtcInfoDxe.efi> <workdir>
set -euo pipefail
EFI=$1; W=$2
mkdir -p "$W"; cd "$W"
CODE=/usr/share/AAVMF/AAVMF_CODE.fd
VARS=/usr/share/AAVMF/AAVMF_VARS.fd
cp "$VARS" vars.fd
# test RTCInfo: offset 0x11223344, valid=1, + CRC32 (exercises the 16-byte path)
python3 -I -c "
import struct,zlib
b=struct.pack('<IhBB4s',0x11223344,0,1,0,b'\0'*4)
open('RTCInfo.bin','wb').write(b+struct.pack('<I',zlib.crc32(b)))"
rm -f fat.img; mkfs.vfat -C -F 32 fat.img 65536 >/dev/null
mmd -i fat.img ::/EFI ::/EFI/pipa
mcopy -i fat.img "$EFI" ::/PipaRtcInfoDxe.efi
mcopy -i fat.img RTCInfo.bin ::/EFI/pipa/RTCInfo.bin
printf '%s\r\n' 'echo PIPA-RUN1-BEGIN' 'fs0:' 'load PipaRtcInfoDxe.efi' \
  'dmpstore -guid 882f8c2b-9646-435f-8de5-f208ff80c1bd' 'reconnect -r' 'echo PIPA-AFTER-RECONNECT' \
  'dmpstore -guid 882f8c2b-9646-435f-8de5-f208ff80c1bd' 'dmpstore -guid 7b8a8f32-231d-4d66-9fcf-1c752ca3d089' \
  'echo PIPA-RUN1-END' 'reset -s' > startup.nsh
mcopy -i fat.img startup.nsh ::/startup.nsh
run() {
  timeout 600 qemu-system-aarch64 -M virt -cpu cortex-a57 -m 1024 -nographic -net none \
    -drive if=pflash,format=raw,readonly=on,file="$CODE" \
    -drive if=pflash,format=raw,file=vars.fd \
    -drive if=none,id=d0,format=raw,file=fat.img -device virtio-blk-device,drive=d0 \
    </dev/null > "$1" 2>&1 || true
  tr -d '\r' < "$1" | sed 's/\x1b\[[0-9;]*[A-Za-z]//g' > "$1.txt"
}
run run1.log
printf '%s\r\n' 'echo PIPA-RUN2-BEGIN' 'dmpstore -guid 882f8c2b-9646-435f-8de5-f208ff80c1bd' 'echo PIPA-RUN2-END' 'reset -s' > startup.nsh
mcopy -o -i fat.img startup.nsh ::/startup.nsh
run run2.log
echo "== run1"; sed -n '/PIPA-RUN1-BEGIN/,/PIPA-RUN1-END/p' run1.log.txt | grep -v '^\s*$' | tail -40
echo "== run2"; sed -n '/PIPA-RUN2-BEGIN/,/PIPA-RUN2-END/p' run2.log.txt | grep -v '^\s*$' | tail -15
ok=1
grep -q 'PIPA-RUN1-END' run1.log.txt || { echo 'FAIL: run1 did not finish'; ok=0; }
sed -n '/PIPA-AFTER-RECONNECT/,/PIPA-RUN1-END/p' run1.log.txt | grep -qi '44 33 22 11 00 00 01 00' || { echo 'FAIL: RTCInfo from file not set'; ok=0; }
sed -n '/PIPA-RUN2-BEGIN/,/PIPA-RUN2-END/p' run2.log.txt | grep -qi '44 33 22 11 00 00 01 00' || { echo 'FAIL: RTCInfo not persistent (NV)'; ok=0; }
[ $ok = 1 ] && echo 'QEMU DXE TEST: PASS' || { echo 'QEMU DXE TEST: FAIL'; exit 1; }
