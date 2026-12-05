#!/usr/bin/env python3
"""dsp_fw_check.py -- offline check before any pipadsp boot. Read only.

  python3 -I dsp_fw_check.py --fw <directory with adsp.mbn, slpi.mbn> [--uefi <fd-decompressed.bin>]

1. adsp.mbn / slpi.mbn: ELF32 QDSP6, hash segment, LOAD segments (relocatable), span <= the pipa carveout;
   computes the same Span/Lo/MetaLen/FNV that the driver writes to Dsp_A_* / Dsp_S_* (to compare the file on the tablet with this).
2. UEFI memory map (optional; the base of our D images is the randomux69 pipa_uefi-v1 build): each region (ADSP, SLPI, SMEM)
   must lie ENTIRELY inside one entry, and that entry must be Reserved (ResourceType 5, MemoryType 0 = EfiReservedMemoryType).
Exit 0 = all fine, 1 = failure, 2 = bad input. The files themselves are copied nowhere.
"""
import argparse, os, struct, sys

REG = {  # sm8250-xiaomi-pipa.dts:260-267, sm8250.dtsi:786-789
    'ADSP': (0x8BB00000, 0x2500000, 'adsp.mbn', 1),
    'SLPI': (0x88C00000, 0x2F00000, 'slpi.mbn', 12),
    'SMEM': (0x80900000, 0x200000, None, None),
}
STRIDE = 0x48  # Mu-Silicium ARM_MEMORY_REGION_DESCRIPTOR_EX: Name[32], Address, Length, 5 x u32
fails = []


def res(ok, msg):
    print(('ok    ' if ok else 'FAIL  ') + msg)
    if not ok:
        fails.append(msg)


def fnv(data, h=2166136261):
    for c in data:
        h = ((h ^ c) * 16777619) & 0xFFFFFFFF
    return h


def check_mbn(path, base, size, pas):
    d = open(path, 'rb').read()
    if d[:4] != b'\x7fELF' or d[4] != 1 or d[5] != 1:
        res(False, '%s: not ELF32 LE' % path)
        return
    mach, = struct.unpack_from('<H', d, 18)
    phoff, = struct.unpack_from('<I', d, 28)
    phent, phnum = struct.unpack_from('<HH', d, 42)
    ph = [struct.unpack_from('<8I', d, phoff + i * phent) for i in range(phnum)]
    ehs = ph[0][4]
    hashes = [i for i in range(1, phnum) if (ph[i][6] & (7 << 24)) == (2 << 24)]
    res(mach == 164 and phent == 32, '%s: QDSP6, phentsize 32' % os.path.basename(path))
    res(len(hashes) == 1, 'one hash segment')
    if len(hashes) != 1:
        return
    h = ph[hashes[0]]
    hoff = ehs if ehs + h[4] == len(d) else h[1]
    meta = d[:ehs] + d[hoff:hoff + h[4]]
    lo, hi, nl, nr = None, 0, 0, 0
    for t, off, va, pa, fs, ms, fl, al in ph:
        if t != 1 or (fl & (7 << 24)) == (2 << 24) or ms == 0:
            continue
        nl += 1
        nr += bool(fl & (1 << 27))
        if fs and off + fs > len(d):
            res(False, 'segment beyond file')
        lo = pa if lo is None else min(lo, pa)
        hi = max(hi, (pa + ms + 0xFFF) & ~0xFFF)
    span = hi - lo
    res(nl > 0 and nr == nl, 'all %d load segments relocatable' % nl)
    res(span <= size, 'span 0x%X <= carveout 0x%X' % (span, size))
    print('info  phnum %d lo 0x%X span 0x%X meta %d fnv 0x%08X -> INIT_IMAGE(%d, meta), MEM_SETUP(%d, 0x%X, 0x%X)'
          % (phnum, lo, span, len(meta), fnv(meta), pas, pas, base, span))


def uefi_entries(d):
    i = d.find(b'PIL Reserved\x00')
    if i < 0:
        return []

    def ent(o):
        if o < 0 or o + STRIDE > len(d):
            return None
        raw = d[o:o + 32]
        name = raw.split(b'\x00')[0]
        if not (3 <= len(name) <= 31) or not all(32 <= c < 127 for c in name) or any(raw[len(name):]):
            return None
        a, ln = struct.unpack_from('<QQ', d, o + 32)
        hob, rt, ra, mt, arm = struct.unpack_from('<5I', d, o + 48)
        if ln == 0 or a + ln > 1 << 40:
            return None
        return name.decode(), a, ln, rt, mt, o
    o = i
    while ent(o - STRIDE):
        o -= STRIDE
    out = []
    while ent(o):
        out.append(ent(o))
        o += STRIDE
    return out


def check_uefi(path):
    t = uefi_entries(open(path, 'rb').read())
    res(len(t) > 10, 'UEFI memory map parsed: %d entries' % len(t))
    for k, (base, size, _, _) in REG.items():
        hits = [e for e in t if e[1] < base + size and base < e[1] + e[2]]
        for n, a, ln, rt, mt, off in hits:
            print('info  %s 0x%X+0x%X in %r 0x%X+0x%X ResourceType %d MemoryType %d (offset 0x%X)' % (k, base, size, n, a, ln, rt, mt, off))
        res(len(hits) == 1, '%s overlaps exactly one map entry' % k)
        for n, a, ln, rt, mt, off in hits:
            res(a <= base and base + size <= a + ln, '%s fully inside %r' % (k, n))
            res(rt == 5 and mt == 0, '%s entry %r is Reserved for Windows' % (k, n))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--fw', required=True)
    ap.add_argument('--uefi')
    a = ap.parse_args()
    for k, (base, size, fn, pas) in REG.items():
        if fn:
            p = os.path.join(a.fw, fn)
            if not os.path.exists(p):
                print('bad input: %s' % p)
                return 2
            check_mbn(p, base, size, pas)
    if a.uefi:
        check_uefi(a.uefi)
    print('RESULT %s' % ('OK' if not fails else 'FAIL (%d)' % len(fails)))
    return 1 if fails else 0


if __name__ == '__main__':
    sys.exit(main())
