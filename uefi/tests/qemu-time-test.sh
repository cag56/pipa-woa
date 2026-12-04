#!/usr/bin/env bash
# QEMU (AAVMF + UEFI Shell) test of PipaRtcTimeDxe.
# Run F: PipaRtcInfoDxe sets RTCInfo (offset 1465464254) from the FAT file, then the FAKE-raw build
#        (raw 14621873) hooks gRT->GetTime -> shell `date`/`time` must show 2026-11-30 15:02:07 UTC + boot delay.
# Run P: production build in QEMU: no SPMI MMIO in GCD -> must fall back to the original GetTime (host date), no crash.
# usage: qemu-time-test.sh <PipaRtcInfoDxe.efi> <PipaRtcTimeDxe-fake.efi> <PipaRtcTimeDxe.efi> <workdir>
set -euo pipefail
INFO=$1; FAKE=$2; PROD=$3; W=$4
mkdir -p "$W"; cd "$W"
CODE=/usr/share/AAVMF/AAVMF_CODE.fd
python3 -I -c "
import struct,zlib
b=struct.pack('<IhBB4s',1465464254,0,1,0,b'\0'*4)
open('RTCInfo.bin','wb').write(b+struct.pack('<I',zlib.crc32(b)))"
mk() {
  rm -f fat.img; mkfs.vfat -C -F 32 fat.img 65536 >/dev/null
  mmd -i fat.img ::/EFI ::/EFI/pipa
  mcopy -i fat.img "$INFO" ::/PipaRtcInfoDxe.efi
  mcopy -i fat.img "$FAKE" ::/PipaRtcTimeDxe-fake.efi
  mcopy -i fat.img "$PROD" ::/PipaRtcTimeDxe.efi
  mcopy -i fat.img RTCInfo.bin ::/EFI/pipa/RTCInfo.bin
  printf '%s\r\n' "$@" > startup.nsh
  mcopy -i fat.img startup.nsh ::/startup.nsh
}
run() {
  cp /usr/share/AAVMF/AAVMF_VARS.fd vars.fd
  timeout 600 qemu-system-aarch64 -M virt -cpu cortex-a57 -m 1024 -nographic -net none \
    -drive if=pflash,format=raw,readonly=on,file="$CODE" \
    -drive if=pflash,format=raw,file=vars.fd \
    -drive if=none,id=d0,format=raw,file=fat.img -device virtio-blk-device,drive=d0 \
    </dev/null > "$1" 2>&1 || true
  tr -d '\r' < "$1" | sed 's/\x1b\[[0-9;]*[A-Za-z]//g' > "$1.txt"
}
mk 'echo PIPA-F-BEGIN' 'fs0:' 'load PipaRtcInfoDxe.efi' 'echo PIPA-BEFORE' 'date' 'time' \
   'load PipaRtcTimeDxe-fake.efi' 'echo PIPA-AFTER' 'date' 'time' 'stall 2000000' 'time' \
   'dmpstore -guid 7b8a8f32-231d-4d66-9fcf-1c752ca3d089' 'echo PIPA-F-END' 'reset -s'
run runF.log
mk 'echo PIPA-P-BEGIN' 'fs0:' 'load PipaRtcInfoDxe.efi' 'load PipaRtcTimeDxe.efi' 'echo PIPA-AFTER' 'date' 'time' \
   'dmpstore -guid 7b8a8f32-231d-4d66-9fcf-1c752ca3d089' 'echo PIPA-P-END' 'reset -s'
run runP.log
echo "== run F (fake raw)"; sed -n '/PIPA-F-BEGIN/,/PIPA-F-END/p' runF.log.txt | grep -v '^\s*$'
echo "== run P (production, QEMU has no SPMI)"; sed -n '/PIPA-P-BEGIN/,/PIPA-P-END/p' runP.log.txt | grep -v '^\s*$'
python3 -I - "$W" <<'PY'
import re,sys,datetime
w=sys.argv[1]; ok=True
f=open(w+'/runF.log.txt').read(); p=open(w+'/runP.log.txt').read()
seg=f[f.find('PIPA-AFTER'):f.find('PIPA-F-END')] if 'PIPA-F-END' in f else ''
d=re.findall(r'\b(\d\d)/(\d\d)/(\d{4})\b',seg); t=re.findall(r'\b(\d\d):(\d\d):(\d\d)\b',seg)
exp=datetime.datetime(2026,11,30,15,2,7)
if not seg or not d or len(t)<2: print('FAIL: run F output missing'); ok=False
else:
    if d[0]!=('11','30','2026'): print('FAIL: date',d[0]); ok=False
    secs=[(datetime.datetime(2026,11,30,int(h),int(m),int(s))-exp).total_seconds() for h,m,s in t]
    print('run F: time offsets vs raw+offset (s):',secs)
    if not (0<=secs[0]<=120): print('FAIL: time not within 0..120 s of expected'); ok=False
    if not (1<=secs[-1]-secs[0]<=4): print('FAIL: clock does not advance ~2 s across stall'); ok=False
    if 'PRTT' not in seg: print('FAIL: no PipaRtcTimeStatus'); ok=False
if 'PIPA-P-END' not in p: print('FAIL: run P did not finish (crash/hang?)'); ok=False
else:
    segp=p[p.find('PIPA-AFTER'):p.find('PIPA-P-END')]
    dp=re.findall(r'\b(\d\d)/(\d\d)/(\d{4})\b',segp)
    st=re.search(r'50 52 54 54 01 00 00 00-([0-9A-F]{2})',segp)
    print('run P date:',dp[:1],'status State byte:',st.group(1) if st else None,'(02 = no SPMI MMIO -> fallback)')
    if 'PRTT' not in segp: print('FAIL: no status in run P'); ok=False
print('QEMU TIME TEST:', 'PASS' if ok else 'FAIL'); sys.exit(0 if ok else 1)
PY
