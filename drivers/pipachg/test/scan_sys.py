#!/usr/bin/env python3
"""scan_sys.py -- forbidden-IOCTL scan of the built pipachg.sys (ARM64 PE).

Fails (exit 1) if the binary contains
  * the dword 0x802B0FA0 (qcpmic PMIC write IOCTL) anywhere, or
  * an ARM64 MOVZ/MOVK with imm16 0x802B or 0x802A shifted by 16 (how MSVC builds 0x802Bxxxx / 0x802Axxxx codes).
Prints the 0x8011/0x801B IOCTL device types it finds (info) -- expected: 0x8011 (read) and 0x801B (FA0/FD0/FE4/FB4).
--selftest checks the scanner on synthetic buffers.
"""
import struct
import sys

FORBIDDEN_HI = (0x802B, 0x802A)
FORBIDDEN_DWORDS = (0x802B0FA0,)


def scan(data):
    bad = []
    for d in FORBIDDEN_DWORDS:
        pat = struct.pack('<I', d)
        i = data.find(pat)
        while i >= 0:
            bad.append('dword 0x%08X at 0x%X' % (d, i))
            i = data.find(pat, i + 1)
    seen = set()
    for off in range(0, len(data) - 3, 4):
        w = struct.unpack_from('<I', data, off)[0]
        kind = w & 0x7F800000
        if kind not in (0x52800000, 0x72800000):        # MOVZ / MOVK (32 or 64 bit)
            continue
        hw = (w >> 21) & 3
        imm = (w >> 5) & 0xFFFF
        if hw != 1:
            continue
        if imm in FORBIDDEN_HI:
            bad.append('%s #0x%04X, lsl #16 at 0x%X' % ('movk' if kind == 0x72800000 else 'movz', imm, off))
        if imm in (0x8011, 0x801B, 0x8029, 0x0029):
            seen.add(imm)
    return bad, seen


def selftest():
    ok = True
    clean = struct.pack('<4I', 0x52800008 | (0x0FD0 << 5), 0x72A00008 | (0x801B << 5), 0xD503201F, 0xD65F03C0)
    b, s = scan(clean)
    ok &= (b == [] and 0x801B in s)
    movk = struct.pack('<2I', 0x52800008 | (0x0FA0 << 5), 0x72A00008 | (0x802B << 5))
    ok &= len(scan(movk)[0]) == 1
    movz64 = struct.pack('<I', 0xD2A00000 | (0x802A << 5) | 3)
    ok &= len(scan(movz64)[0]) == 1
    lit = b'\x00\x01' + struct.pack('<I', 0x802B0FA0) + b'\x00\x00'
    ok &= len(scan(lit)[0]) >= 1
    print('scan_sys selftest:', 'ok' if ok else 'FAILED')
    return ok


def main():
    if len(sys.argv) == 2 and sys.argv[1] == '--selftest':
        return 0 if selftest() else 1
    if len(sys.argv) != 2:
        print('usage: scan_sys.py <pipachg.sys> | --selftest')
        return 2
    data = open(sys.argv[1], 'rb').read()
    if data[:2] != b'MZ':
        print('not a PE file')
        return 1
    bad, seen = scan(data)
    print('IOCTL device types seen (movz/movk hi16):', ' '.join('0x%04X' % x for x in sorted(seen)) or '-')
    for x in bad:
        print('FORBIDDEN', x)
    print('scan_sys:', 'FAILED' if bad else 'ok', '(%d bytes)' % len(data))
    return 1 if bad else 0


if __name__ == '__main__':
    sys.exit(main())
