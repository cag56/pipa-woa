#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Guard and host test of pipapep_l3.h, reading the L3 frequency: this path can never write.

python3 -I drivers/pipapep/test/l3mut.py      # CC = compiler command
 1. pipapep_l3.h: no register write, no SMC, one mapping (READONLY, 0x18590000, 4 KB), one READ_REGISTER in L3Rd, a const pointer whose const is cast
    away only there, no other module's mapping or write function; only L3_AutoKill and L3_Pend go to Parameters. pipapep.inf does not set L3Read.
 2. l3sim.c with the real header, and mutants of the header: each must be caught by 1 or 2.
The stand-ins of l3sim.c compare names as char strings, so L"..." of the header becomes "..." here. l3sim.c does not work with the header as it is."""
import os, re, shlex, subprocess, sys, tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
SRC = os.path.dirname(HERE)
H = 'pipapep_l3.h'


def rd(n):
    with open(os.path.join(SRC, n), encoding='utf-8') as f:
        return f.read()


def code(s):
    return re.sub(r'\s+', ' ', re.sub(r'/\*.*?\*/', ' ', s, flags=re.S))


def rules(h):
    c, f = code(h), []
    bad = re.findall(r'\b(WRITE_\w+|PAGE_READWRITE|PAGE_EXECUTE\w*|\w*[Ss][Mm][Cc]\w*|__hvc|Rtl\w+|memcpy|memset|Interlocked\w+|Zw\w+|PepMap|PepWr\w*|PepRd|PepApply\w*|gDom|gFbRo|gBcm\w*|Bcm\w+|Se6\w+|Ad\w+|Eps\w+|Tsc\w+)\b', c)
    if bad:
        f.append('forbidden: %s' % sorted(set(bad)))
    m = re.findall(r'MmMapIoSpace\w*\([^;]*;', c)
    if m != ['MmMapIoSpaceEx(pa, L3_MAP_BYTES, PAGE_READONLY | PAGE_NOCACHE);'] or c.count('pa.QuadPart = (LONGLONG)L3_PHYS;') != 1 or c.count('QuadPart') != 1:
        f.append('mapping: %r' % m)
    if not re.search(r'#define L3_PHYS 0x18590000ULL #define L3_MAP_BYTES 0x1000UL ', c):
        f.append('address or size')
    if len(re.findall('READ_REGISTER', c)) != 1 or c.count('v = READ_REGISTER_ULONG((volatile ULONG *)&gL3Map[Off / 4]);') != 1:
        f.append('READ_REGISTER')
    if c.count('static const volatile ULONG *gL3Map = NULL;') != 1 or c.count('volatile') != 3 or sorted(re.findall(r'gL3Map(?: ?\W+)', c)) != sorted(['gL3Map = ', 'gL3Map == ', 'gL3Map[', 'gL3Map == ', 'gL3Map = (', 'gL3Map == ']):
        f.append('gL3Map: %r' % re.findall(r'gL3Map(?: ?\W+)', c))
    if set(re.findall(r'L3Put\((L"\w+")', c)) != {'L"L3_AutoKill"', 'L"L3_Pend"'} or c.count('PepParamPut(') != 1:
        f.append('values in Parameters')
    if re.search(r'\*\s*\(\s*(volatile )?ULONG \*\)', c):
        f.append('direct access')
    return f


fails = []
if 'L3Read' in rd('pipapep.inf'):
    fails.append('1: pipapep.inf sets L3Read')
real = rd(H)
fails += ['1: ' + x for x in rules(real)]


def sim(h):
    with tempfile.TemporaryDirectory() as d:
        with open(os.path.join(d, H), 'w', encoding='utf-8', newline='\n') as f:
            f.write(re.sub(r'\bL"', '"', h))
        exe = os.path.join(d, 'l3sim.exe')
        c = subprocess.run(shlex.split(os.environ.get('CC', 'cc')) + ['-std=gnu99', '-O1', '-Wall', '-Wextra', '-Werror', '-Wno-unused-function', '-I', d, '-o', exe, os.path.join(HERE, 'l3sim.c')],
                           capture_output=True, text=True, encoding='utf-8', errors='replace')
        if c.returncode:
            return 2, 'build: ' + (re.findall(r'error: [^\n]*', c.stderr) or [c.stderr[-300:]])[0]
        r = subprocess.run([exe], capture_output=True, text=True, encoding='utf-8', errors='replace', timeout=120)
        return r.returncode, r.stdout


MUT = [
    ('PAGE_READONLY | PAGE_NOCACHE', 'PAGE_READWRITE | PAGE_NOCACHE'),
    ('    gL3Req = L3Rd(0x320UL);', '    WRITE_REGISTER_ULONG((volatile ULONG *)&gL3Map[0x320 / 4], 0); gL3Req = L3Rd(0x320UL);'),
    ('    gL3Req = L3Rd(0x320UL);', '    ((ULONG *)(ULONG64)gL3Map)[200] = 17; gL3Req = L3Rd(0x320UL);'),
    ('    gL3Req = L3Rd(0x320UL);', '    gL3Map[200] = 17; gL3Req = L3Rd(0x320UL);'),
    ('0x18590000ULL', '0x18591000ULL'),
    ('Off == 0x020UL || ', 'Off == 0x024UL || '),
    ('0x100UL + 4 * L3_LUT_MAX))) return 0;', '0x100UL + 4 * L3_LUT_MAX))) v = 1;'),
    ('|| v != 1) return;', '|| v == 0) return;'),
    ('    if (gL3On == 0) return;\n    if (gL3KillPar', '    if (gL3KillPar'),
    ('    if (gL3On == 0) return;\n    PutU', '    PutU'),
    ('if (gClean != 0 || gNoMmio != 0) return;', 'if (gClean != 0) return;'),
    ('if (gClean != 0 || gNoMmio != 0) return;', 'if (gNoMmio != 0) return;'),
    ('        if (!L3Put(L"L3_Pend", 1)) { ', '        if (!L3Put(L"L3_Pend", 1) && gL3N) { '),
    ('gL3N >= 2 ||', 'gL3N >= 0 ||'),
    ('gL3KillPar != 0 || gL3PendPrev != 0 ||', 'gL3KillPar != 0 ||'),
    ('if ((gL3En & 1UL) == 0) return L3_W_OFF;', ''),
    ('if (i < 2 || i == L3_LUT_MAX) return', 'if (i < 1) return'),
    ('    if (gL3Seh != 0) {\n        gL3Why = L3_W_ERR;\n        return;\n    }\n', ''),
    ('if (gL3Req < gL3Rows) ', ''),
    ('? (Raw & 0xFFUL) : EPSS_SRC0_L', '? (Raw & 0xFFUL) : 0'),
]
rc, out = sim(real)
print(out.strip())
if rc:
    fails.append('2: l3sim')
else:
    for i, (x, y) in enumerate(MUT, 1):
        if real.count(x) != 1:
            sys.exit('mutant %d: pattern found %d times: %s' % (i, real.count(x), x))
        m = real.replace(x, y)
        r, (rc, out) = rules(m), sim(m)
        print('  mutant %d %s: rules %s, test %s' % (i, 'caught' if r or rc else 'NOT CAUGHT', 'fail' if r else 'pass', (re.findall(r'FAIL[^\n]*|build:[^\n]*', out) or ['pass'])[0][:90]))
        if not r and not rc:
            fails.append('2: mutant %d not caught' % i)
for f in fails:
    print('FAIL', f)
print('l3mut: %d mutants, %d failures' % (len(MUT), len(fails)))
sys.exit(1 if fails else 0)
