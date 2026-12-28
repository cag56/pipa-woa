#!/usr/bin/env python3
"""Tests for vregstatus.py, which decodes the 120-byte PipaVregStatus variable.

Run: python3 -I uefi/tools/tests/test_vregstatus.py
"""
import os
import struct
import subprocess
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
PROGRAM = os.path.join(HERE, '..', 'vregstatus.py')

FMT = '<IIII QQ 5I QQQ I IIIIII 8s8s'
STAGES = {1: 'entry', 2: 'ReadyToBoot', 3: 'diag', 4: 'cmd-db lookup',
          5: 'handle', 6: 'issued', 7: 'done'}
FLAGS = {0: 'KILL_FILE', 1: 'DRY_BUILD', 2: 'VOTE_SENT', 3: 'REDUNDANT(req_id 0)',
         4: 'BAD_SLAVE(ldoa16 not VRM)', 5: 'BAD_REV', 6: 'PMIC_NOT_LDO'}


def run(args):
    r = subprocess.run([sys.executable, '-I', PROGRAM] + args,
                       capture_output=True, text=True)
    return r.returncode, r.stdout.replace('\r\n', '\n'), r.stderr.replace('\r\n', '\n')


def make(ver=2, stage=7, flags=0x7F, rtb=0x12345678,
         rrev=0x1122334455667788, crev=0x0F0E0D0C0B0A0908,
         a=(0x00010000, 0x00020001, 0x00030002, 0x00040003, 0x00050004),
         sth=0xAAAA, sti=0xBBBB, stc=0xCCCC, req=7,
         typer=0x0000001F, iidr=0, arbv=5, apid=0x14F, spb=1, spa=6,
         before=bytes([0x04, 0x00, 0x01, 0xD0, 0x0B, 0x01, 0x80, 0x00]),
         after=bytes(8)):
    return struct.pack(FMT, ver, stage, flags, rtb, rrev, crev,
                       a[0], a[1], a[2], a[3], a[4],
                       sth, sti, stc, req, typer, iidr, arbv, apid, spb, spa,
                       before, after)


class TestVregstatus(unittest.TestCase):
    def setUp(self):
        self._tmp = tempfile.TemporaryDirectory()
        self.tmp = self._tmp.name

    def tearDown(self):
        self._tmp.cleanup()

    def test_full_decode(self):
        path = os.path.join(self.tmp, 'status.bin')
        open(path, 'wb').write(make())
        rc, out, err = run([path])
        self.assertEqual(rc, 0)
        self.assertEqual(err, '')
        expected = (
            # 'x%d' is how many times ReadyToBoot was seen (decimal counter)
            'version 2, stage 7 (done), ReadyToBoot x305419896\n'
            'flags: KILL_FILE, DRY_BUILD, VOTE_SENT, REDUNDANT(req_id 0), '
            'BAD_SLAVE(ldoa16 not VRM), BAD_REV, PMIC_NOT_LDO\n'
            'RPMh rev 0x1122334455667788, CmdDb rev 0xf0e0d0c0b0a0908\n'
            '  cmd-db ldoa16  = 0x10000  slave 1\n'
            '  cmd-db smpa4   = 0x20001  slave 2\n'
            '  cmd-db smpa5   = 0x30002  slave 3\n'
            '  cmd-db smpa6   = 0x40003  slave 4\n'
            '  cmd-db smpc8   = 0x50004  slave 5\n'
            'create_handle 0xaaaa, issue 0xbbbb req_id 7, churn_all 0xcccc\n'
            'GICD_TYPER 0x0000001f: ITLinesNumber 31 -> max INTID 0x3ff; '
            'MSI frame 0x320..0x37F fits; IIDR 0x00000000\n'
            'SPMI arbiter 0x00000005, APID 0x14f\n'
            'L16A before: type=0x04 sub=0x00 status1=0x01 vset=3024 mV mode=0x01 en_ctl=0x80 -> ON\n'
            'L16A after : not read (transfer error)\n'
        )
        self.assertEqual(out, expected)

    def test_file_and_hex_identical(self):
        buf = make()
        path = os.path.join(self.tmp, 'status.bin')
        open(path, 'wb').write(buf)
        hexstr = ' '.join('%02x' % b for b in buf)
        rc1, out1, _ = run([path])
        rc2, out2, _ = run(['--hex', hexstr])
        self.assertEqual(rc1, 0)
        self.assertEqual(rc2, 0)
        self.assertEqual(out1, out2)

    def test_each_flag_bit(self):
        for k in range(7):
            with self.subTest(bit=k):
                path = os.path.join(self.tmp, 'status.bin')
                open(path, 'wb').write(make(flags=1 << k))
                rc, out, err = run([path])
                self.assertEqual(rc, 0)
                self.assertIn(FLAGS[k], out)
                self.assertNotIn('flags: none', out)

    def test_no_flags(self):
        path = os.path.join(self.tmp, 'status.bin')
        open(path, 'wb').write(make(flags=0))
        rc, out, err = run([path])
        self.assertEqual(rc, 0)
        self.assertIn('flags: none', out)

    def test_each_stage_name(self):
        for stage, name in STAGES.items():
            with self.subTest(stage=stage):
                path = os.path.join(self.tmp, 'status.bin')
                open(path, 'wb').write(make(stage=stage))
                rc, out, err = run([path])
                self.assertEqual(rc, 0)
                # Check the stage-name mapping itself: 'ReadyToBoot' and 'handle'
                # also occur in 'ReadyToBoot x...' and 'create_handle ...', so a
                # bare assertIn(name) would pass even if STAGES[stage] were wrong.
                self.assertIn('stage %d (%s)' % (stage, name), out)

    def test_unknown_stage(self):
        path = os.path.join(self.tmp, 'status.bin')
        open(path, 'wb').write(make(stage=99))
        rc, out, err = run([path])
        self.assertEqual(rc, 0)
        self.assertIn('stage 99 (?)', out)

    def test_gicd_does_not_fit(self):
        path = os.path.join(self.tmp, 'status.bin')
        open(path, 'wb').write(make(typer=0x08))
        rc, out, err = run([path])
        self.assertEqual(rc, 0)
        self.assertIn('MSI frame 0x320..0x37F DOES NOT FIT', out)

    def test_gicd_not_read(self):
        path = os.path.join(self.tmp, 'status.bin')
        open(path, 'wb').write(make(typer=0xFFFFFFFF))
        rc, out, err = run([path])
        self.assertEqual(rc, 0)
        self.assertIn('GICD not read', out)

    def test_not_ldo(self):
        path = os.path.join(self.tmp, 'status.bin')
        open(path, 'wb').write(make(before=bytes([0x03, 0x00, 0x01, 0xD0, 0x0B, 0x01, 0x80, 0x00])))
        rc, out, err = run([path])
        self.assertEqual(rc, 0)
        self.assertIn('type=0x03 (NOT LDO!)', out)

    def test_wrong_length_short(self):
        path = os.path.join(self.tmp, 'status.bin')
        open(path, 'wb').write(make()[:119])
        rc, out, err = run([path])
        self.assertEqual(rc, 1)
        self.assertEqual(err, 'too short: 119 < 120\n')
        self.assertEqual(out, '')

    def test_wrong_length_empty(self):
        path = os.path.join(self.tmp, 'status.bin')
        open(path, 'wb').write(b'')
        rc, out, err = run([path])
        self.assertEqual(rc, 1)
        self.assertEqual(err, 'too short: 0 < 120\n')
        self.assertEqual(out, '')


if __name__ == '__main__':
    unittest.main()
