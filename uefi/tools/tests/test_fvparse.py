#!/usr/bin/env python3
"""Tests for fvparse.py: one small firmware volume with a file and two section
kinds (USER_INTERFACE and RAW), walked with and without --dump.

Run: python3 -I uefi/tools/tests/test_fvparse.py
"""
import os
import struct
import subprocess
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
PROGRAM = os.path.join(HERE, '..', 'fvparse.py')

FS_GUID = bytes([0x78, 0xE5, 0x8C, 0x8C, 0x3D, 0x8A, 0x1C, 0x4F,
                 0x99, 0x35, 0x89, 0x61, 0x85, 0xC3, 0x2D, 0xD3])
FS_GUID_STR = '8c8ce578-8a3d-4f1c-9935-896185c32dd3'
FILE_GUID = bytes(range(16))
FILE_GUID_STR = '03020100-0504-0706-0809-0a0b0c0d0e0f'
RAW_BODY = b'\xde\xad\xbe\xef\xca\xfe\xba\xbe'


def run(args):
    r = subprocess.run([sys.executable, '-I', PROGRAM] + args,
                       capture_output=True, text=True)
    return r.returncode, r.stdout.replace('\r\n', '\n'), r.stderr.replace('\r\n', '\n')


def build_fv():
    fv = bytearray()
    fv += b'\x00' * 16                      # ZeroVector
    fv += FS_GUID                           # FileSystemGuid (bytes_le)
    fv += b'\x00' * 8                       # FvLength (filled below)
    fv += b'_FVH'
    fv += b'\x00' * 4                       # Attributes
    fv += struct.pack('<H', 0x38)           # HeaderLength = 56
    fv += b'\x00\x00'                       # Checksum
    fv += b'\x00\x00'                       # ExtHeaderOffset = 0
    fv += b'\x00\x02'                       # Reserved, Revision
    assert len(fv) == 56
    fv += FILE_GUID                         # FFS file name (GUID)
    fv += b'\x00\x00'                       # integrity check
    fv += b'\x07'                           # type DRIVER
    fv += b'\x00'                           # attributes (no large-file flag)
    fv += b'\x34\x00\x00'                   # file size = 52 (3 bytes LE)
    fv += b'\xF8'                           # state
    assert len(fv) == 80
    fv += b'\x10\x00\x00\x15'               # SECT USER_INTERFACE, size 16
    fv += 'hello'.encode('utf-16le') + b'\x00\x00'
    fv += b'\x0c\x00\x00\x19'               # SECT RAW, size 12
    fv += RAW_BODY
    assert len(fv) == 108
    struct.pack_into('<Q', fv, 0x20, len(fv))   # FvLength
    return bytes(fv)


class TestFvparse(unittest.TestCase):
    def setUp(self):
        self._tmp = tempfile.TemporaryDirectory()
        self.tmp = self._tmp.name

    def tearDown(self):
        self._tmp.cleanup()

    def walk_lines(self, dump_line=None):
        sig = repr(RAW_BODY[:4])
        lines = [
            'FV @0x0 len=0x6c hdrlen=0x38 fs=%s attr=0x0' % FS_GUID_STR,
            '  FILE %s type=DRIVER off=0x38 size=0x34 state=0xf8' % FILE_GUID_STR,
            '    SECT USER_INTERFACE off=0x0 size=0x10 "hello"',
            '    SECT RAW off=0x10 size=0xc',
        ]
        if dump_line is None:
            lines.append('      RAW sig=%s len=8' % sig)
        else:
            lines.append('      RAW sig=%s len=8 -> %s' % (sig, dump_line))
        return '\n'.join(lines) + '\n'

    def test_walk(self):
        fname = os.path.join(self.tmp, 'fv.bin')
        open(fname, 'wb').write(build_fv())
        rc, out, err = run([fname])
        self.assertEqual(rc, 0)
        self.assertEqual(err, '')
        self.assertEqual(out, self.walk_lines())

    def test_dump(self):
        fname = os.path.join(self.tmp, 'fv.bin')
        open(fname, 'wb').write(build_fv())
        dumpdir = os.path.join(self.tmp, 'dump')
        rc, out, err = run([fname, '--dump', dumpdir])
        dumped = os.path.join(dumpdir, '03020100_10.raw')
        self.assertEqual(rc, 0)
        self.assertEqual(out, self.walk_lines(dumped))
        with open(dumped, 'rb') as f:
            self.assertEqual(f.read(), RAW_BODY)

    def test_empty_file(self):
        fname = os.path.join(self.tmp, 'empty.bin')
        open(fname, 'wb').write(b'')
        rc, out, err = run([fname])
        # No '_FVH' signature: nothing is listed; the tool prints one blank line.
        self.assertEqual(rc, 0)
        self.assertEqual(out, '\n')

    def test_truncated_file(self):
        # The FV header claims 108 bytes but the file stops inside the FFS body.
        # Today fvparse silently skips such a volume (no traceback): it prints
        # one blank line and exits 0.
        fname = os.path.join(self.tmp, 'trunc.bin')
        open(fname, 'wb').write(build_fv()[:80])
        rc, out, err = run([fname])
        self.assertEqual(rc, 0)
        self.assertEqual(out, '\n')


if __name__ == '__main__':
    unittest.main()
