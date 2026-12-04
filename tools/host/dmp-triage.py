#!/usr/bin/env python3
# dmp-triage.py MINIDUMP.dmp  — Windows ARM64 kernel triage dump (PAGEDU64, DumpType 4):
# bugcheck, exception record/context (for 0x7E/0x8E), PC/LR -> module+offset, return addrs on stack.
import struct, sys, datetime
d = open(sys.argv[1], 'rb').read()
if d[:8] != b'PAGEDU64': sys.exit('not a 64-bit kernel dump')
bug = struct.unpack_from('<I', d, 0x38)[0]; P = struct.unpack_from('<4Q', d, 0x40)
ft = struct.unpack_from('<Q', d, 0xFA8)[0]
print('bugcheck %#x' % bug, [hex(x) for x in P], 'time(UTC by Windows clock)',
      datetime.datetime(1601, 1, 1) + datetime.timedelta(microseconds=ft // 10))
T = 0x2000; v = struct.unpack_from('<18I', d, T)
so, ss, DL, DC = v[10], v[11], v[12], v[13]
top = struct.unpack_from('<Q', d, T + 0x48)[0]
mods = []
for i in range(DC):
    o = DL + i * 0x90
    no = struct.unpack_from('<I', d, o)[0]
    base = struct.unpack_from('<Q', d, o + 0x38)[0]; size = struct.unpack_from('<I', d, o + 0x48)[0]
    L = struct.unpack_from('<I', d, no)[0]
    mods.append((base, size, d[no + 4:no + 4 + 2 * L].decode('utf-16le', 'replace')))
def who(a):
    for b, s, n in mods:
        if b <= a < b + s: return '%s+%#x' % (n, a - b)
    return ''
stk = d[so:so + ss]
for i, p in enumerate(P):
    if who(p): print(' P%d %#x = %s' % (i + 1, p, who(p)))
sp = None
if bug & 0xFFFF in (0x7E, 0x8E) and top <= P[2] < top + ss and top <= P[3] < top + ss:
    er, cr = P[2] - top, P[3] - top
    code = struct.unpack_from('<I', stk, er)[0]; addr = struct.unpack_from('<Q', stk, er + 0x10)[0]
    n = struct.unpack_from('<I', stk, er + 0x18)[0]; info = struct.unpack_from('<4Q', stk, er + 0x20)[:n]
    print('exception %#x at %#x %s info %s' % (code, addr, who(addr), [hex(x) for x in info]))
    X = struct.unpack_from('<29Q', stk, cr + 8); fp, lr, sp, pc = struct.unpack_from('<4Q', stk, cr + 0xF0)
    print('PC %#x %s | LR %#x %s | SP %#x' % (pc, who(pc), lr, who(lr), sp))
    print(' ' + ' '.join('x%d=%x' % (i, x) for i, x in enumerate(X[:8])))
start = (sp - top) if sp and top <= sp < top + ss else 0
print('== code addresses on stack (from %s)' % ('SP' if start else 'stack base'))
k = 0
for off in range(start, ss - 8, 8):
    q = struct.unpack_from('<Q', stk, off)[0]; w = who(q)
    if w:
        print('  [+%04x] %x %s' % (off - start, q, w)); k += 1
        if k >= 30: break
