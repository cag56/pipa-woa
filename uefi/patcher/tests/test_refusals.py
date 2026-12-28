#!/usr/bin/env python3
"""Refusal tests for pipa_uefi_patch.py. They need NO image: fake files only.
Run: python3 -I uefi/patcher/tests/test_refusals.py"""
import os, subprocess, sys, tempfile, re
HERE = os.path.dirname(os.path.abspath(__file__))
P = os.path.join(HERE, '..', 'pipa_uefi_patch.py')
tmp = tempfile.mkdtemp()
fake = os.path.join(tmp, 'fake.img'); open(fake, 'wb').write(b'not an image')
fakelz = os.path.join(tmp, 'lz'); open(fakelz, 'wb').write(b'x')
full = os.path.join(tmp, 'full'); os.mkdir(full); open(os.path.join(full, 'x'), 'w').write('x')
fails = 0
def run(args):
    r = subprocess.run([sys.executable, '-I', P] + args, capture_output=True, text=True)
    return r.returncode, r.stderr + r.stdout
def expect(name, args, code, text):
    global fails
    c, o = run(args)
    ok = c == code and text in o
    print(('PASS ' if ok else 'FAIL ') + name + ('' if ok else f'  (exit {c}: {o.strip()[:200]})'))
    fails += not ok
out = os.path.join(tmp, 'out')
expect('no base', ['--lzma', fakelz, '--out-dir', out], 2, '--base is required')
expect('wrong base sha', ['--base', fake, '--lzma', fakelz, '--out-dir', out], 2, 'This is not the image we built the chain on')
expect('wrong base sha (start d2)', ['--base', fake, '--start', 'd2', '--target', 'r13a', '--lzma', fakelz, '--out-dir', out], 2, 'base sha256')
expect('experimental without flag', ['--base', fake, '--start', 'd2', '--target', 'kep-ge80-p1', '--lzma', fakelz, '--out-dir', out], 2, 'EXPERIMENTAL')
expect('unknown stage', ['--base', fake, '--target', 'nope', '--lzma', fakelz, '--out-dir', out], 2, 'unknown stage')
expect('start == target', ['--base', fake, '--start', 'r13a', '--target', 'r13a', '--lzma', fakelz, '--out-dir', out], 2, 'nothing to do')
expect('not reachable', ['--base', fake, '--start', 'ps2', '--target', 'r13a', '--allow-experimental', '--lzma', fakelz, '--out-dir', out], 2, 'not reachable')
expect('missing base file', ['--base', os.path.join(tmp, 'none.img'), '--lzma', fakelz, '--out-dir', out], 2, 'not a file')
# static: the wrapper must never start fastboot or flash anything
src = open(P, encoding='utf-8').read()
code_lines = [l for l in src.splitlines() if not l.lstrip().startswith(('#', '"', "'")) and 'fastboot' in l.lower()]
bad = [l for l in code_lines if 'subprocess' in l or 'os.system' in l]
print(('PASS ' if not bad else 'FAIL ') + 'wrapper never executes fastboot')
fails += bool(bad)
# main image stage: chain.json must reach r13a-kep-ge80-p1 (b880763e) from r13a and not be marked experimental
import json
chain = json.load(open(os.path.join(HERE, '..', 'chain.json'), encoding='utf-8'))
stg = chain['stages']
ok = (stg['r13a-kep-ge80-p1']['parent'] == 'r13a-kep-ge80' and stg['r13a-kep-ge80']['parent'] == 'r13a'
      and stg['r13a-kep-ge80-p1']['output_sha256'].startswith('b880763e') and not stg['r13a-kep-ge80-p1'].get('experimental'))
print(('PASS ' if ok else 'FAIL ') + 'chain: r13a -> r13a-kep-ge80 -> r13a-kep-ge80-p1 (b880763e), not experimental')
fails += not ok
expect('main image: wrong base refused', ['--base', fake, '--start', 'r13a', '--target', 'r13a-kep-ge80-p1', '--lzma', fakelz, '--out-dir', out], 2, 'base sha256')
# optional full build (needs your own r13a image and the inputs; set PIPA_TEST_R13A, PIPA_TEST_INPUTS, PIPA_TEST_LZMA)
b, i, z = (os.environ.get(k) for k in ('PIPA_TEST_R13A', 'PIPA_TEST_INPUTS', 'PIPA_TEST_LZMA'))
if b and i and z:
    o2 = os.path.join(tmp, 'out-main')
    c, o = run(['--base', b, '--start', 'r13a', '--target', 'r13a-kep-ge80-p1', '--inputs', i, '--lzma', z, '--out-dir', o2, '--require-reference'])
    good = c == 0 and ('BIT-IDENTICAL' in o or 'SAME CONTENT' in o)
    print(('PASS ' if good else 'FAIL ') + 'full build r13a -> r13a-kep-ge80-p1 matches the reference' + ('' if good else f' (exit {c}: {o.strip()[-300:]})'))
    fails += not good
else:
    print('SKIP full build (set PIPA_TEST_R13A / PIPA_TEST_INPUTS / PIPA_TEST_LZMA)')
print('ALL PASS' if not fails else f'{fails} FAILED')
sys.exit(1 if fails else 0)
