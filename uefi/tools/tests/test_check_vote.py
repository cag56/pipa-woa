#!/usr/bin/env python3
"""Tests for check_vote.py, which scans a PE image's .text for MOVZ #0xBD0.

Run: python3 -I uefi/tools/tests/test_check_vote.py
"""
import os
import struct
import subprocess
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
PROGRAM = os.path.join(HERE, '..', 'check_vote.py')

MOVZ_W5 = 0x52817A05    # MOVZ W5,  #0xBD0
MOVZ_X3 = 0xD2817A03    # MOVZ X3,  #0xBD0
NEAR_MISS = 0x52817A20  # MOVZ W0,  #0xBD1 (one immediate higher)


def run(args):
    r = subprocess.run([sys.executable, '-I', PROGRAM] + args,
                       capture_output=True, text=True)
    return r.returncode, r.stdout.replace('\r\n', '\n'), r.stderr.replace('\r\n', '\n')


def build_pe(words, name=b'.text\0\0\0'):
    code = b''.join(struct.pack('<I', w) for w in words)
    data = bytearray(0x40)
    data[0:2] = b'MZ'
    data[0x3C:0x40] = struct.pack('<I', 0x40)          # e_lfanew -> PE header at 0x40
    data += b'PE\x00\x00'
    data += struct.pack('<HH', 0xAA64, 1)              # machine AArch64, 1 section
    data += b'\x00' * 12                                # timestamp, symtab ptr, num syms
    data += struct.pack('<HH', 0, 0)                    # optional header size 0, characteristics
    data += name                                        # section name (8 bytes)
    data += struct.pack('<IIII', len(code), 0x1000, len(code), 0x80)  # vsize, va, rsize, rptr
    data += b'\x00' * 16                                # rest of the 40-byte section header
    assert len(data) == 0x80
    data += code
    return bytes(data)


class TestCheckVote(unittest.TestCase):
    def setUp(self):
        self._tmp = tempfile.TemporaryDirectory()
        self.tmp = self._tmp.name
        self.path = os.path.join(self.tmp, 'x.efi')

    def tearDown(self):
        self._tmp.cleanup()

    def write(self, data):
        open(self.path, 'wb').write(data)

    def test_present_w_register(self):
        self.write(build_pe([MOVZ_W5]))
        rc, out, err = run([self.path, '--expect', 'present'])
        self.assertEqual(rc, 0)
        self.assertEqual(err, '')
        self.assertEqual(out, '  RVA 0x1000: 52817a05  MOVZ #0xbd0\n'
                              '%s: 1 vote-immediate hit(s), expected present\n' % self.path)

    def test_present_x_register(self):
        self.write(build_pe([MOVZ_X3]))
        rc, out, err = run([self.path, '--expect', 'present'])
        self.assertEqual(rc, 0)
        self.assertEqual(err, '')
        self.assertEqual(out, '  RVA 0x1000: d2817a03  MOVZ #0xbd0\n'
                              '%s: 1 vote-immediate hit(s), expected present\n' % self.path)

    def test_absent_with_hits(self):
        self.write(build_pe([MOVZ_W5, MOVZ_X3]))
        rc, out, err = run([self.path, '--expect', 'absent'])
        self.assertEqual(rc, 1)
        self.assertEqual(out, '  RVA 0x1000: 52817a05  MOVZ #0xbd0\n'
                              '  RVA 0x1004: d2817a03  MOVZ #0xbd0\n'
                              '%s: 2 vote-immediate hit(s), expected absent\n' % self.path)

    def test_present_near_miss(self):
        self.write(build_pe([NEAR_MISS]))
        rc, out, err = run([self.path, '--expect', 'present'])
        self.assertEqual(rc, 1)
        self.assertEqual(out, '%s: 0 vote-immediate hit(s), expected present\n' % self.path)

    def test_absent_near_miss(self):
        self.write(build_pe([NEAR_MISS]))
        rc, out, err = run([self.path, '--expect', 'absent'])
        self.assertEqual(rc, 0)
        self.assertEqual(out, '%s: 0 vote-immediate hit(s), expected absent\n' % self.path)

    def test_non_text_section_ignored(self):
        self.write(build_pe([MOVZ_W5], name=b'.data\0\0\0'))
        rc, out, err = run([self.path, '--expect', 'present'])
        self.assertEqual(rc, 1)
        self.assertEqual(out, '%s: 0 vote-immediate hit(s), expected present\n' % self.path)

    def test_empty_file(self):
        self.write(b'')
        rc, out, err = run([self.path, '--expect', 'present'])
        self.assertEqual(rc, 1)
        self.assertEqual(out, 'ERROR %s: not an MZ image\n' % self.path)

    def test_truncated_no_pe_signature(self):
        # 'MZ' plus an e_lfanew that points past the end of the file: the tool
        # reports "no PE signature" (the exception is caught, not a traceback).
        self.write(b'MZ' + b'\x00' * 0x3A + struct.pack('<I', 0x100))
        rc, out, err = run([self.path, '--expect', 'present'])
        self.assertEqual(rc, 1)
        self.assertEqual(out, 'ERROR %s: no PE signature\n' % self.path)


if __name__ == '__main__':
    unittest.main()
