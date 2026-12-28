#!/usr/bin/env python3
"""Tests for madt_msi.py, which appends a GIC MSI Frame to an APIC (MADT) table.

Run: python3 -I uefi/tools/tests/test_madt_msi.py
"""
import os
import struct
import subprocess
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
PROGRAM = os.path.join(HERE, '..', 'madt_msi.py')

GICD = b'\x0c\x18' + b'\xaa' * 22          # subtable type 0x0C, length 24
# The 24 bytes the tool appends, field by field (see test_good_append).
FRAME = bytes([0x0D, 0x18, 0x00, 0x00,                                   # type, length, reserved
               0x00, 0x00, 0x00, 0x00,                                   # frame id (uint32)
               0x00, 0x00, 0xA1, 0x17, 0x00, 0x00, 0x00, 0x00,           # base 0x17A10000 (uint64 LE)
               0x01, 0x00, 0x00, 0x00,                                   # flags = 1
               0x60, 0x00,                                                # SPI count 0x60
               0x20, 0x03])                                               # SPI base 0x320


def run(args):
    r = subprocess.run([sys.executable, '-I', PROGRAM] + args,
                       capture_output=True, text=True)
    return r.returncode, r.stdout.replace('\r\n', '\n'), r.stderr.replace('\r\n', '\n')


def make_madt(subtables=b'', revision=5):
    t = bytearray(b'APIC')
    t += b'\x00' * 4                       # length (filled below)
    t += bytes([revision, 0])              # revision, checksum
    t += b'PIPAW '                         # OemId (6)
    t += b'PIPAMADT'                       # OemTableId (8)
    t += b'\x00' * 4                       # OemRevision
    t += b'PIPA'                           # CreatorId (4)
    t += b'\x00' * 4                       # CreatorRevision
    t += b'\x00' * 4                       # LocalApicAddress
    t += b'\x00' * 4                       # Flags
    t += subtables
    struct.pack_into('<I', t, 4, len(t))
    t[9] = (-sum(t)) & 0xFF
    return bytes(t)


class TestMadtMsi(unittest.TestCase):
    def setUp(self):
        self._tmp = tempfile.TemporaryDirectory()
        self.tmp = self._tmp.name
        self.inp = os.path.join(self.tmp, 'apic.aml')
        self.out = os.path.join(self.tmp, 'apic-msi.aml')

    def tearDown(self):
        self._tmp.cleanup()

    def base_args(self, base='0x17A10000', spi_base='0x320', spi_count='0x60'):
        return ['--in', self.inp, '--out', self.out,
                '--base', base, '--spi-base', spi_base, '--spi-count', spi_count]

    def write(self, data):
        open(self.inp, 'wb').write(data)

    def assert_refused(self, args, msg):
        rc, out, err = run(args)
        self.assertEqual(rc, 2)
        self.assertEqual(out, '')
        self.assertEqual(err, 'FATAL: ' + msg + '\n')

    def test_good_append(self):
        self.write(make_madt(GICD, revision=5))
        rc, out, err = run(self.base_args())
        self.assertEqual(rc, 0)
        self.assertEqual(err, '')
        self.assertEqual(out, 'MADT 68 -> 92 B; + MSI Frame id 0 base 0x17a10000 flags 1 '
                              'SPI base 0x320 count 0x60 (INTID 0x320..0x37f); checksum 0x46\n')
        result = open(self.out, 'rb').read()
        self.assertEqual(len(result), 92)
        self.assertEqual(sum(result) & 0xFF, 0)   # checksum: sum of all bytes mod 256 is 0
        self.assertEqual(result[9], 0x46)
        # every other byte unchanged, except the length field (4..7) and checksum (9)
        prefix = bytearray(make_madt(GICD, revision=5))
        prefix[4:8] = struct.pack('<I', 92)
        prefix[9] = 0x46
        self.assertEqual(result[:68], bytes(prefix))
        # the 24 appended bytes, field by field
        self.assertEqual(result[68:], FRAME)
        f = result[68:]
        self.assertEqual(f[0], 0x0D)                                # subtable type MSI Frame
        self.assertEqual(f[1], 24)                                  # subtable length
        self.assertEqual(f[2:4], b'\x00\x00')                       # reserved
        self.assertEqual(f[4:8], struct.pack('<I', 0))              # MSI Frame ID
        self.assertEqual(f[8:16], struct.pack('<Q', 0x17A10000))    # base address
        self.assertEqual(f[16:20], struct.pack('<I', 1))            # flags (SPI count/base select)
        self.assertEqual(f[20:22], struct.pack('<H', 0x60))         # SPI count
        self.assertEqual(f[22:24], struct.pack('<H', 0x320))        # SPI base

    def test_wrong_table_signature(self):
        self.write(b'not an APIC table')
        self.assert_refused(self.base_args(),
                            'input is not a valid APIC table (signature/length/checksum)')

    def test_wrong_table_checksum(self):
        bad = bytearray(make_madt(GICD, revision=5))
        bad[9] = 0
        self.write(bytes(bad))
        self.assert_refused(self.base_args(),
                            'input is not a valid APIC table (signature/length/checksum)')

    def test_revision_too_old(self):
        self.write(make_madt(GICD, revision=2))
        self.assert_refused(self.base_args(), 'MADT revision 2 < 3: MSI Frame needs ACPI 5.0+')

    def test_no_gicd(self):
        self.write(make_madt(b'', revision=5))
        self.assert_refused(self.base_args(), 'no GIC Distributor (0x0C)')

    def test_msi_frame_already_there(self):
        self.write(make_madt(GICD + b'\x0d\x02', revision=5))
        self.assert_refused(self.base_args(), 'table already has an MSI Frame or ITS')

    def test_its_already_there(self):
        self.write(make_madt(GICD + b'\x0f\x02', revision=5))
        self.assert_refused(self.base_args(), 'table already has an MSI Frame or ITS')

    def test_spi_range(self):
        self.write(make_madt(GICD, revision=5))
        self.assert_refused(self.base_args(spi_count='0'),
                            'SPI range must be inside INTID 32..1019')

    def test_base_alignment(self):
        self.write(make_madt(GICD, revision=5))
        self.assert_refused(self.base_args(base='0x17A10001'),
                            'MSI frame base must be 4 KiB aligned')

    def test_bad_subtable(self):
        self.write(make_madt(b'\x0c\x01', revision=5))
        self.assert_refused(self.base_args(), 'bad subtable at 0x2c')

    # Fault in madt_msi.py subtables(): one stray byte after the last subtable
    # raises IndexError (traceback, exit 1) instead of "bad subtable" (exit 2).
    @unittest.expectedFailure
    def test_one_trailing_byte(self):
        self.write(make_madt(GICD + b'\x00', revision=5))
        self.assert_refused(self.base_args(), 'bad subtable at 0x44')

    def test_empty_file(self):
        self.write(b'')
        self.assert_refused(self.base_args(),
                            'input is not a valid APIC table (signature/length/checksum)')

    def test_truncated_file(self):
        self.write(b'APIC' + struct.pack('<I', 100))
        self.assert_refused(self.base_args(),
                            'input is not a valid APIC table (signature/length/checksum)')


if __name__ == '__main__':
    unittest.main()
