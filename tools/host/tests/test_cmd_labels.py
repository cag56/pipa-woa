#!/usr/bin/env python3
"""Tests for cmd-labels.py against fake .cmd files only (no real batches).

Run: python3 -I tools/host/tests/test_cmd_labels.py
"""
import os
import subprocess
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
PROGRAM = os.path.join(HERE, '..', 'cmd-labels.py')


def run(args):
    r = subprocess.run([sys.executable, '-I', PROGRAM] + args,
                       capture_output=True, text=True)
    return r.returncode, r.stdout.replace('\r\n', '\n'), r.stderr.replace('\r\n', '\n')


class TestCmdLabels(unittest.TestCase):
    def setUp(self):
        self._tmp = tempfile.TemporaryDirectory()
        self.tmp = self._tmp.name

    def tearDown(self):
        self._tmp.cleanup()

    def write(self, name, text):
        path = os.path.join(self.tmp, name)
        open(path, 'w', encoding='ascii', newline='').write(text)
        return path

    def test_missing_call_label(self):
        path = self.write('x.cmd', 'call :nope\n')
        rc, out, err = run([path])
        self.assertEqual(rc, 1)
        self.assertEqual(out, 'cmd-labels FAIL: %s:1: no label :nope\n' % path)

    def test_missing_goto_label(self):
        path = self.write('x.cmd', 'goto :missing\n')
        rc, out, err = run([path])
        self.assertEqual(rc, 1)
        self.assertEqual(out, 'cmd-labels FAIL: %s:1: no label :missing\n' % path)

    def test_duplicate_label(self):
        path = self.write('x.cmd', ':foo\n:bar\n:foo\n')
        rc, out, err = run([path])
        self.assertEqual(rc, 1)
        self.assertEqual(out, 'cmd-labels FAIL: %s: duplicate label :foo\n' % path)

    def test_goto_eof_ok(self):
        path = self.write('x.cmd', 'goto :eof\n')
        rc, out, err = run([path])
        self.assertEqual(rc, 0)
        self.assertEqual(out, 'cmd-labels OK (1 files)\n')

    def test_clean_rem_and_label_ok(self):
        path = self.write('x.cmd', 'rem clean comment\ncall :s\n:s\n')
        rc, out, err = run([path])
        self.assertEqual(rc, 0)
        self.assertEqual(out, 'cmd-labels OK (1 files)\n')

    def test_rem_special_chars(self):
        path = self.write('x.cmd',
                          'rem clean line\n'
                          ':: comment | pipe\n'
                          '@rem comment & amp\n'
                          'rem comment < > redir\n')
        rc, out, err = run([path])
        self.assertEqual(rc, 1)
        self.assertEqual(out,
                         'cmd-labels FAIL: %s:2: rem line has one of < > | &\n' % path +
                         'cmd-labels FAIL: %s:3: rem line has one of < > | &\n' % path +
                         'cmd-labels FAIL: %s:4: rem line has one of < > | &\n' % path)

    def test_require_colon_spelling(self):
        path = self.write('x.cmd', ':one\n:two\n')
        req = self.write('req.txt', 'x.cmd: one three\n')
        rc, out, err = run(['--require', req, path])
        self.assertEqual(rc, 1)
        self.assertEqual(out, 'cmd-labels FAIL: %s: required label :three is missing\n' % path)

    def test_require_space_spelling(self):
        path = self.write('x.cmd', ':one\n:two\n')
        req = self.write('req.txt', '# comment\n\nx.cmd one two\n')
        rc, out, err = run(['--require', req, path])
        self.assertEqual(rc, 0)
        self.assertEqual(out, 'cmd-labels OK (1 files)\n')

    def test_directory_skips_bak_bad(self):
        self.write('good.cmd', ':l\ncall :l\n')
        self.write('skip.bak.cmd', 'call :missing\n')
        self.write('skip.bad.bat', 'call :missing\n')
        rc, out, err = run([self.tmp])
        self.assertEqual(rc, 0)
        self.assertEqual(out, 'cmd-labels OK (1 files)\n')

    def test_empty_directory(self):
        rc, out, err = run([self.tmp])
        self.assertEqual(rc, 0)
        self.assertEqual(out, 'cmd-labels OK (0 files)\n')

    def test_empty_file(self):
        path = self.write('empty.cmd', '')
        rc, out, err = run([path])
        self.assertEqual(rc, 0)
        self.assertEqual(out, 'cmd-labels OK (1 files)\n')

    def test_no_final_newline(self):
        path = self.write('x.cmd', 'goto :eof')
        rc, out, err = run([path])
        self.assertEqual(rc, 0)
        self.assertEqual(out, 'cmd-labels OK (1 files)\n')


if __name__ == '__main__':
    unittest.main()
