#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""rpmh_read.py -- decoder of the Rpmh_* values of the pipapep 3.0.0.25 cmd-db module. Reads files only.

    python3 -I pipapep/tools/rpmh_read.py rpmh.reg     # reg export / hivexregedit --export of the "Device Parameters" key
    python3 -I pipapep/tools/rpmh_read.py DIR          # Rpmh_Hdr.bin, Rpmh_Stat.bin, Rpmh_Want.bin, Rpmh_Tab.bin
Exit code: 0 -- success criteria met, 1 -- not met, 2 -- no data.
"""
import os
import re
import struct
import sys

STAT = ("Rc Version Magic HdrN HdrErr SlvRep Total Arc Vrm Bcm Other VrmF DupSame DupDiff BadEnt WantOk WantMiss WantBad "
        "MaxOff Rsv").split()
FLAGS = ((1, "DUP-same"), (2, "DUP-DIFFERENT"), (4, "name"), (8, "address"), (16, "aux"))
SLV = {3: "ARC", 4: "VRM", 5: "BCM"}
# PipaVregStatus (D2) and D3: addresses returned by CmdDbDxe on THIS tablet
KNOWN = {"smpa4": 0x40000, "smpa5": 0x40100, "smpa6": 0x40200, "smpc8": 0x40400, "ldoa16": 0x40B00,
         "ldoa5": 0x41800, "ldoa9": 0x41B00}


def load(path):
    out = {}
    if os.path.isdir(path):
        for f in os.listdir(path):
            if f.startswith("Rpmh_") and f.endswith(".bin"):
                with open(os.path.join(path, f), "rb") as h:
                    out[f[:-4]] = h.read()
        return out
    with open(path, "rb") as h:
        raw = h.read()
    text = raw.decode("utf-16" if raw[:2] in (b"\xff\xfe", b"\xfe\xff") else "utf-8", "replace")
    text = re.sub(r"\\\r?\n\s*", "", text)
    for m in re.finditer(r'^"(Rpmh_\w+)"=(?:dword:([0-9a-fA-F]+)|hex(?:\(\w+\))?:([0-9a-fA-F, ]*))', text, re.M):
        out[m[1]] = struct.pack("<I", int(m[2], 16)) if m[2] else bytes.fromhex(re.sub(r"[, ]", "", m[3]))
    return out


def name(b):
    return "".join(chr(c) if 0x20 < c < 0x7F else "?" for c in b.rstrip(b"\0"))


def flags(f):
    return ",".join(t for bit, t in FLAGS if f & bit) or "-"


def main():
    if len(sys.argv) != 2:
        print(__doc__)
        return 2
    v = load(sys.argv[1])
    dw = {k: struct.unpack("<I", b)[0] for k, b in v.items() if len(b) == 4}
    for k in sorted(dw):
        print("%-18s 0x%08x" % (k, dw[k]))
    if len(v.get("Rpmh_RunUtc", b"")) == 8 and struct.unpack("<Q", v["Rpmh_RunUtc"])[0] == 0:
        print("Rpmh_RunUtc = 0: not read in this boot yet; the table below may be from a previous boot")
        return 1
    if len(v.get("Rpmh_Stat", b"")) != 80:
        print("Rpmh_Stat missing or not 80 bytes")
        return 2
    st = dict(zip(STAT, struct.unpack("<20I", v["Rpmh_Stat"])))
    print("Stat:", " ".join("%s=%s" % (k, hex(st[k]) if k in ("Magic", "HdrErr", "SlvRep", "MaxOff") else st[k]) for k in STAT[:-1]))
    if len(v.get("Rpmh_Hdr", b"")) == 144:
        for h in range(8):
            s, eo, do, cnt, ver = struct.unpack_from("<5H", v["Rpmh_Hdr"], 8 + 16 * h)
            if s:
                print("  hdr %d: slv %d %s ent +0x%x aux +0x%x cnt %d ver %d.%d" % (h, s, SLV.get(s, "?"), eo, do, cnt, ver >> 8, ver & 255))
    ok = st["Rc"] == 0 and dw.get("Rpmh_Rc", st["Rc"]) == 0 and dw.get("Rpmh_VoteAllowed", 0) == 0
    print("Requested resources (address; N -- how many times in cmd-db):")
    w = v.get("Rpmh_Want", b"")
    for o in range(0, len(w) - len(w) % 52, 52):
        n, addr, cnt, fl, alen, us = struct.unpack_from("<8sI4H", w, o)
        n, aux, note = name(n), w[o + 20:o + 52][:min(alen, 32)], ""
        if n in KNOWN:
            good = us and addr == KNOWN[n]
            note = "  = UEFI D2/D3" if good else "  STOP: expected usable 0x%05x (UEFI)" % KNOWN[n]
            ok = ok and good
        if n.endswith(".lvl") and aux:
            note += "  levels %s" % list(struct.unpack("<%dH" % (len(aux) // 2), aux[:len(aux) // 2 * 2]))
        elif aux:
            note += "  aux %s" % aux.hex()
        print("  %-8s %s N=%d %s %s%s" % (n, "0x%05x" % addr if cnt else "MISSING ", cnt, "usable" if us else "NO", flags(fl), note))
    print("PM8009 (smpfN/ldofN): %s" % ("%d entries" % st["VrmF"] if st["VrmF"] else "MISSING in cmd-db"))
    t = v.get("Rpmh_Tab", b"")
    print("Whole table (%d entries):" % (len(t) // 28))
    for o in range(0, len(t) - len(t) % 28, 28):
        n, addr, h, s, fl, alen, aoff, aux = struct.unpack_from("<8sIBB3H8s", t, o)
        print("  h%d %-3s %-8s 0x%05x len %-3d %s%s" % (h, SLV.get(s, s), name(n), addr, alen, aux[:min(alen, 8)].hex(),
                                                       "  [%s]" % flags(fl) if fl else ""))
    print("SUMMARY:", "success criteria met" if ok else "STOP: criteria NOT met")
    return 0 if ok else 1


sys.exit(main())
