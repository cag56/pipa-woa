#!/usr/bin/env python3
"""no_smc.py -- check for AArch64 SMC instructions (any imm16) in the executable sections of a PE (.sys).

  python3 -I no_smc.py <pipadsp.sys>    exit 0 = no SMC, 1 = an SMC found, 2 = bad PE / no executable sections
  python3 -I no_smc.py --expect N --section NAME <pipadsp.sys>
                                        mode 2 (pipadsp 0.1.0.2, dspsmc.asm): exit 0 only if there are exactly N SMCs, each is smc #0,
                                        all in the section NAME (the DspSmcRaw wrapper), the section NAME is executable, there is one such section and it is no
                                        larger than 0x100 bytes (one small function + literals). Otherwise 1.
  python3 -I no_smc.py --selftest       synthetic PEs: smc #0, smc #0x1234, smc #0xFFFF are caught; hvc/svc/nop are not;
                                        an SMC in a non-executable section (.rdata) is not counted; --expect/--section: an SMC outside the
                                        wrapper, two SMCs, smc #1, zero SMCs, an oversized section, two NAME sections -- fail

SMC = 1101 0100 000 imm16 000 11  =>  (w & 0xFFE0001F) == 0xD4000003 (Arm ARM C6.2 SMC). All sections with
IMAGE_SCN_MEM_EXECUTE (0x20000000) or IMAGE_SCN_CNT_CODE (0x20) are scanned, in 4-byte words from the start of the section (instructions are aligned).
"""
import struct, sys

SMC_MASK, SMC_VAL = 0xFFE0001F, 0xD4000003
WRAP_MAX = 0x100


def code_sections(d, all_secs=None):
    if len(d) < 0x40 or d[:2] != b'MZ':
        return None
    pe, = struct.unpack_from('<I', d, 0x3C)
    if pe + 24 > len(d) or d[pe:pe + 4] != b'PE\0\0':
        return None
    nsec, = struct.unpack_from('<H', d, pe + 6)
    optsz, = struct.unpack_from('<H', d, pe + 20)
    st = pe + 24 + optsz
    out = []
    for i in range(nsec):
        o = st + 40 * i
        if o + 40 > len(d):
            return None
        name = d[o:o + 8].rstrip(b'\0').decode('ascii', 'replace')
        vsz, va, rsz, roff = struct.unpack_from('<IIII', d, o + 8)
        ch, = struct.unpack_from('<I', d, o + 36)
        if all_secs is not None:
            all_secs.append((name, vsz, ch))
        if ch & 0x20000020:
            n = min(rsz, vsz) if vsz else rsz
            if roff + n > len(d):
                return None
            out.append((name, roff, n, va))
    return out


def scan(d):
    secs = code_sections(d)
    if not secs:
        return None
    hits = []
    for name, roff, n, va in secs:
        for k in range(0, n - 3, 4):
            w, = struct.unpack_from('<I', d, roff + k)
            if (w & SMC_MASK) == SMC_VAL:
                hits.append((name, va + k, w))
    return hits


def check_expect(d, expect, section):
    """mode 2: (ok, message)"""
    secs = []
    hits = scan_secs(d, secs)
    if hits is None:
        return None, 'bad PE or no executable sections'
    wrap = [x for x in secs if x[0] == section]
    if len(wrap) != 1:
        return False, 'section %s found %d times' % (section, len(wrap))
    name, vsz, ch = wrap[0]
    if not ch & 0x20000000:
        return False, 'section %s is not executable' % section
    if vsz > WRAP_MAX:
        return False, 'section %s is 0x%X bytes > 0x%X (more than one small wrapper?)' % (section, vsz, WRAP_MAX)
    if len(hits) != expect:
        return False, '%d SMC instruction(s), expected %d' % (len(hits), expect)
    for n, va, w in hits:
        if n != section:
            return False, 'SMC outside %s: %s RVA 0x%X' % (section, n, va)
        if (w >> 5) & 0xFFFF:
            return False, 'SMC imm16 0x%X != 0 at RVA 0x%X' % ((w >> 5) & 0xFFFF, va)
    return True, '%d SMC, all smc #0 in %s (0x%X bytes)' % (len(hits), section, vsz)


def scan_secs(d, secs):
    if code_sections(d, secs) is None:
        return None
    return scan(d)


def mkpe2(sections):
    """minimal PE32+ from the sections [(name, words, characteristics)]"""
    pe, optsz = 0x40, 0xF0
    st = pe + 24 + optsz
    off = 0x400
    raw = []
    for name, words, ch in sections:
        b = b''.join(struct.pack('<I', w) for w in words) or b'\0' * 4
        raw.append((name, b, ch, off))
        off += (len(b) + 0x1FF) & ~0x1FF
    d = bytearray(off)
    d[0:2] = b'MZ'
    struct.pack_into('<I', d, 0x3C, pe)
    d[pe:pe + 4] = b'PE\0\0'
    struct.pack_into('<HH', d, pe + 4, 0xAA64, len(raw))
    struct.pack_into('<H', d, pe + 20, optsz)
    for i, (name, b, ch, o) in enumerate(raw):
        struct.pack_into('<8sIIII12xI', d, st + 40 * i, name.encode(), len(b), 0x1000 * (i + 1), len(b), o, ch)
        d[o:o + len(b)] = b
    return bytes(d)


def mkpe(text_words, rdata_words=(), tch=0x60000020):
    """minimal PE32+ with .text (RX) and .rdata (R)"""
    return mkpe2([('.text', list(text_words), tch), ('.rdata', list(rdata_words), 0x40000040)])


def selftest():
    nop, ret = 0xD503201F, 0xD65F03C0
    bad = 0
    cases = [
        ('clean', [nop, ret], [], 0),
        ('smc #0', [nop, 0xD4000003, ret], [], 1),
        ('smc #0x1234', [nop, 0xD4000003 | (0x1234 << 5), ret], [], 1),
        ('smc #0xFFFF', [0xD4000003 | (0xFFFF << 5)], [], 1),
        ('hvc #0 / svc #0 / brk', [0xD4000002, 0xD4000001, 0xD4200000, ret], [], 0),
        ('smc in .rdata only', [nop, ret], [0xD4000003 | (7 << 5)], 0),
        ('two smc', [0xD4000003, nop, 0xD4000003 | (1 << 5)], [], 2),
        ('smc in X section without CNT_CODE', [nop, 0xD4000003 | (2 << 5)], [], 1, 0x60000000),
        ('smc in CNT_CODE section without MEM_EXECUTE', [0xD4000003 | (3 << 5)], [], 1, 0x40000020),
        ('smc in last word', [nop, nop, 0xD4000003 | (4 << 5)], [], 1),
    ]
    for name, t, r, want, *ch in cases:
        h = scan(mkpe(t, r, *ch))
        ok = h is not None and len(h) == want
        bad += not ok
        print('%s selftest %s: %s' % ('ok  ' if ok else 'FAIL', name, h))
    for name, d in (('not PE', b'\0' * 64), ('truncated', mkpe([nop])[:0x200])):
        ok = scan(d) is None
        bad += not ok
        print('%s selftest %s rejected' % ('ok  ' if ok else 'FAIL', name))
    # mode 2: --expect 1 --section DSPSMC
    smc0, smc1 = 0xD4000003, 0xD4000003 | (1 << 5)
    wrap = [nop, smc0, ret]
    x = 0x60000020
    ecases = [
        ('one smc #0 in DSPSMC', [('.text', [nop, ret], x), ('DSPSMC', wrap, x)], 1, True),
        ('smc in .text, wrapper has one', [('.text', [nop, smc0], x), ('DSPSMC', wrap, x)], 1, False),
        ('only smc is in .text', [('.text', [smc0, ret], x), ('DSPSMC', [nop, ret], x)], 1, False),
        ('two smc in DSPSMC', [('.text', [ret], x), ('DSPSMC', [smc0, nop, smc0, ret], x)], 1, False),
        ('smc #1 in DSPSMC', [('.text', [ret], x), ('DSPSMC', [nop, smc1, ret], x)], 1, False),
        ('zero smc', [('.text', [ret], x), ('DSPSMC', [nop, ret], x)], 1, False),
        ('DSPSMC too big', [('.text', [ret], x), ('DSPSMC', [nop] * 64 + [smc0, ret], x)], 1, False),
        ('no DSPSMC section', [('.text', [smc0, ret], x)], 1, False),
        ('two DSPSMC sections', [('DSPSMC', wrap, x), ('DSPSMC', [nop, ret], x)], 1, False),
        ('DSPSMC not executable', [('.text', [ret], x), ('DSPSMC', wrap, 0x40000040)], 1, False),
        ('DSPSMC CNT_CODE without MEM_EXECUTE', [('.text', [ret], x), ('DSPSMC', wrap, 0x40000020)], 1, False),
        ('smc in X section w/o CNT_CODE', [('.text', [ret], x), ('DSPSMC', wrap, x), ('.xtra', [smc0], 0x60000000)], 1, False),
        ('expect 0 with none', [('.text', [ret], x), ('DSPSMC', [nop, ret], x)], 0, True),
    ]
    for name, secs, n, want in ecases:
        ok, msg = check_expect(mkpe2(secs), n, 'DSPSMC')
        good = (ok is True) == want
        bad += not good
        print('%s selftest expect %s: %s' % ('ok  ' if good else 'FAIL', name, msg))
    print('no_smc selftest: %d failed' % bad)
    return 1 if bad else 0


def main():
    if len(sys.argv) == 2 and sys.argv[1] == '--selftest':
        return selftest()
    if len(sys.argv) == 6 and sys.argv[1] == '--expect' and sys.argv[3] == '--section':
        ok, msg = check_expect(open(sys.argv[5], 'rb').read(), int(sys.argv[2], 0), sys.argv[4])
        for name, va, w in (scan(open(sys.argv[5], 'rb').read()) or []):
            print('SMC %s RVA 0x%X word 0x%08X imm16 0x%X' % (name, va, w, (w >> 5) & 0xFFFF))
        print('no_smc: %s: %s' % ('OK' if ok else 'FAIL', msg))
        return 2 if ok is None else (0 if ok else 1)
    if len(sys.argv) != 2:
        print(__doc__)
        return 2
    d = open(sys.argv[1], 'rb').read()
    h = scan(d)
    if h is None:
        print('bad PE or no executable sections: %s' % sys.argv[1])
        return 2
    for name, va, w in h:
        print('SMC %s RVA 0x%X word 0x%08X imm16 0x%X' % (name, va, w, (w >> 5) & 0xFFFF))
    print('no_smc: %d SMC instruction(s) in %s' % (len(h), sys.argv[1]))
    return 1 if h else 0


if __name__ == '__main__':
    sys.exit(main())
