#!/usr/bin/env python3
"""Check whether a PipaVregDxe PE image contains the L16A vote code.

The vote voltage 3024 mV (0xBD0) is encoded as AArch64 MOVZ Wd/Xd,#0xBD0
(also MOVZ + other halfword shifts are not considered). Independent of
objdump on the runner. Exit 0 if expectation met, 1 otherwise.
"""
import argparse
import struct
import sys

IMM = 0xBD0


def sections(data):
    if data[:2] != b"MZ":
        raise ValueError("not an MZ image")
    pe = struct.unpack_from("<I", data, 0x3C)[0]
    if data[pe:pe + 4] != b"PE\0\0":
        raise ValueError("no PE signature")
    nsec, = struct.unpack_from("<H", data, pe + 6)
    optsz, = struct.unpack_from("<H", data, pe + 20)
    machine, = struct.unpack_from("<H", data, pe + 4)
    if machine != 0xAA64:
        raise ValueError("machine 0x%x is not AArch64" % machine)
    off = pe + 24 + optsz
    for i in range(nsec):
        name, vsize, va, rsize, rptr = struct.unpack_from("<8sIIII", data, off + 40 * i)
        yield name.rstrip(b"\0").decode("latin1"), va, rptr, min(vsize, rsize) if vsize else rsize


def scan(path):
    data = open(path, "rb").read()
    hits = []
    for name, va, rptr, size in sections(data):
        if name != ".text":
            continue
        for o in range(0, size - 3, 4):
            insn, = struct.unpack_from("<I", data, rptr + o)
            # MOVZ (sf=any, opc=10, hw=00, imm16=0xBD0), any Rd
            if (insn & 0x7FFFFFE0) == 0x52800000 | (IMM << 5):
                hits.append((va + o, insn))
    return hits


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("efi")
    ap.add_argument("--expect", choices=("present", "absent"), required=True)
    a = ap.parse_args()
    try:
        hits = scan(a.efi)
    except Exception as e:
        print("ERROR %s: %s" % (a.efi, e))
        return 1
    for rva, insn in hits:
        print("  RVA 0x%x: %08x  MOVZ #0x%x" % (rva, insn, IMM))
    print("%s: %d vote-immediate hit(s), expected %s" % (a.efi, len(hits), a.expect))
    ok = bool(hits) == (a.expect == "present")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
