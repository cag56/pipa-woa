#!/usr/bin/env python3
"""madt_msi.py - append one GIC MSI Frame (MADT subtable type 0x0D, ACPI 5.0+) to an APIC table.

  python3 -I tools/madt_msi.py --in APIC.aml --out APIC-msi.aml \
      --base 0x17A10000 --spi-base 0x320 --spi-count 0x60 [--frame-id 0]

Only the length, the checksum and the appended 24 bytes change; every other byte is kept.
Refuses a table that already has an MSI Frame or a GIC ITS (type 0x0F), or lacks a GICD (0x0C).
Flags bit 0 (SPI Count/Base Select) is always set: the doorbell page on SM8250 has no MSI_TYPER.
"""
import argparse, struct, sys


def die(s):
    print('FATAL: ' + s, file=sys.stderr)
    sys.exit(2)


def subtables(t):
    off, res = 44, []
    while off < len(t):
        typ, ln = t[off], t[off + 1]
        if ln < 2 or off + ln > len(t):
            die(f'bad subtable at {off:#x}')
        res.append((off, typ, ln))
        off += ln
    return res


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--in', dest='inp', required=True)
    ap.add_argument('--out', required=True)
    ap.add_argument('--base', type=lambda x: int(x, 0), required=True)
    ap.add_argument('--spi-base', type=lambda x: int(x, 0), required=True)
    ap.add_argument('--spi-count', type=lambda x: int(x, 0), required=True)
    ap.add_argument('--frame-id', type=lambda x: int(x, 0), default=0)
    a = ap.parse_args()

    t = bytearray(open(a.inp, 'rb').read())
    if t[:4] != b'APIC' or struct.unpack_from('<I', t, 4)[0] != len(t) or sum(t) & 0xff:
        die('input is not a valid APIC table (signature/length/checksum)')
    if t[8] < 3:
        die(f'MADT revision {t[8]} < 3: MSI Frame needs ACPI 5.0+')
    st = subtables(t)
    types = [x[1] for x in st]
    if 0x0C not in types:
        die('no GIC Distributor (0x0C)')
    if 0x0D in types or 0x0F in types:
        die('table already has an MSI Frame or ITS')
    if not (32 <= a.spi_base and a.spi_base + a.spi_count - 1 <= 1019 and a.spi_count > 0):
        die('SPI range must be inside INTID 32..1019')
    if a.base & 0xFFF:
        die('MSI frame base must be 4 KiB aligned')

    frame = struct.pack('<BBHIQIHH', 0x0D, 24, 0, a.frame_id, a.base, 1, a.spi_count, a.spi_base)
    assert len(frame) == 24
    t += frame
    struct.pack_into('<I', t, 4, len(t))
    t[9] = 0
    t[9] = (0x100 - (sum(t) & 0xff)) & 0xff
    assert sum(t) & 0xff == 0
    open(a.out, 'wb').write(bytes(t))
    print(f'MADT {len(t) - 24} -> {len(t)} B; + MSI Frame id {a.frame_id} base {a.base:#x} flags 1 '
          f'SPI base {a.spi_base:#x} count {a.spi_count:#x} (INTID {a.spi_base:#x}..{a.spi_base + a.spi_count - 1:#x}); '
          f'checksum {t[9]:#04x}')


if __name__ == '__main__':
    main()
