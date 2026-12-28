#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""pep18read.py — офлайн-читання значень pipapep 3.0.0.18 з копії хайва SYSTEM (NOTES.md §10.18.5–10.18.6).

Лише читання (hivex, write=False). Використання:
    python3 -I pipapep/test/pep18read.py /шлях/до/SYSTEM [ControlSet001]
Розкладки: Pep_Sum = 45 DWORD (PEP_SUM v1), Pep_ThrRing = 64 x 12 байт {u32 UpS, s16 T, u8 cap0..2, u8 reason, u16 rsv}.
"""
import struct
import sys

import hivex

SUM_FIELDS = (["Ver", "Size", "Build", "BootSeq", "UpS", "Clean", "TmaxDC", "Tlast", "ThrSoftCnt", "ThrHardCnt",
               "ThrRev", "ThrCapS", "ThrHardS"] + ["CapMin%d" % i for i in range(3)] +
              ["LmhDiffCnt", "LmhMaxDiff", "FbThr", "FailSafe", "FailSrc", "SysStateCnt"] +
              ["TBand%d" % i for i in range(8)] + ["ResTop%d" % i for i in range(3)] +
              ["ThrMode", "E2Was", "TsXBad", "TsBad"] + ["CapDn%d" % i for i in range(3)] +
              ["CapUp%d" % i for i in range(3)] + ["FailMs", "Rsv"])
SUM_FMT = "<6I2i37I"
assert len(SUM_FIELDS) == 45 and struct.calcsize(SUM_FMT) == 180
RING_FMT = "<IhBBBBH"
assert struct.calcsize(RING_FMT) == 12
REASON = {1: "dn1 85-88", 2: "dn2 88-92", 3: "dn3 92-95", 4: "HARD", 5: "hard-exit", 6: "up", 8: "legacy"}
BANDS = ["<60", "60-70", "70-75", "75-80", "80-85", "85-90", "90-95", ">=95"]


def node(h, path):
    n = h.root()
    for part in path.split("\\"):
        c = h.node_get_child(n, part)
        if c is None:
            return None
        n = c
    return n


def values(h, n):
    out = {}
    for v in h.node_values(n):
        t, data = h.value_value(v)
        out[h.value_key(v)] = (t, data)
    return out


def dw(vals, name):
    if name not in vals:
        return None
    t, d = vals[name]
    return struct.unpack("<I", d[:4])[0] if t == 4 and len(d) >= 4 else None


def sdc(v):
    """°C*10 зі знаком => рядок."""
    if v is None:
        return "-"
    if v >= 0x80000000:
        v -= 1 << 32
    return "n/a" if v == -0x80000000 else "%.1f" % (v / 10.0)


def show_sum(title, raw):
    if raw is None or len(raw) != 180:
        print("%s: немає / розмір %s" % (title, None if raw is None else len(raw)))
        return
    s = dict(zip(SUM_FIELDS, struct.unpack(SUM_FMT, raw)))
    print("%s: build=0x%X bootseq=%d up=%ds clean=%d Tmax=%s Tlast=%s soft=%d hard=%d rev=%d capS=%d hardS=%d "
          "capMin=%d/%d/%d lmhDiff=%d lmhMax=%d fbThr=%d failSafe=0x%X failSrc=0x%X sys=%d mode=%d e2=%d tsXBad=%d "
          "tsBad=%d dn=%d/%d/%d up=%d/%d/%d resTop=%d/%d/%d" % (
              title, s["Build"], s["BootSeq"], s["UpS"], s["Clean"], sdc(s["TmaxDC"] & 0xFFFFFFFF),
              sdc(s["Tlast"] & 0xFFFFFFFF), s["ThrSoftCnt"], s["ThrHardCnt"], s["ThrRev"], s["ThrCapS"],
              s["ThrHardS"], s["CapMin0"], s["CapMin1"], s["CapMin2"], s["LmhDiffCnt"], s["LmhMaxDiff"], s["FbThr"],
              s["FailSafe"], s["FailSrc"], s["SysStateCnt"], s["ThrMode"], s["E2Was"], s["TsXBad"], s["TsBad"],
              s["CapDn0"], s["CapDn1"], s["CapDn2"], s["CapUp0"], s["CapUp1"], s["CapUp2"],
              s["ResTop0"], s["ResTop1"], s["ResTop2"]))
    print("   TBand (с): " + "  ".join("%s:%d" % (b, s["TBand%d" % i]) for i, b in enumerate(BANDS)))


def show_ring(title, raw, pos):
    if raw is None or len(raw) != 64 * 12:
        print("%s: немає" % title)
        return
    pos = pos or 0
    n = min(pos, 64)
    print("%s: подій усього %d, показано %d (від найстарішої)" % (title, pos, n))
    for k in range(pos - n, pos):
        ups, t, c0, c1, c2, why, rsv = struct.unpack_from(RING_FMT, raw, (k % 64) * 12)
        print("   #%-4d t=%6ds T=%5.1f cap=%3d/%3d/%3d %-10s state=%d" % (k, ups, t / 10.0, c0, c1, c2,
                                                                         REASON.get(why, str(why)), rsv & 0xFF))


def main():
    if len(sys.argv) < 2:
        print(__doc__)
        return 2
    cs = sys.argv[2] if len(sys.argv) > 2 else "ControlSet001"
    h = hivex.Hivex(sys.argv[1], write=False)
    base = node(h, cs + "\\Enum\\ACPI\\PIPA0002")
    if base is None:
        print("немає %s\\Enum\\ACPI\\PIPA0002" % cs)
        return 1
    for inst in h.node_children(base):
        dp = h.node_get_child(inst, "Device Parameters")
        if dp is None:
            continue
        v = values(h, dp)
        raw = lambda n: v[n][1] if n in v else None  # noqa: E731
        print("== %s\\%s  Pep_Build=0x%X Pep_BootSeq=%s Pep_RotSt=%s Pep_Clean=%s Pep_TmaxEver=%s" % (
            cs, h.node_name(inst), dw(v, "Pep_Build") or 0, dw(v, "Pep_BootSeq"), dw(v, "Pep_RotSt"),
            dw(v, "Pep_Clean"), sdc(dw(v, "Pep_TmaxEver"))))
        print("   prev (плоскі): bootseq=%s build=%s up=%s clean=%s Tmax=%s soft=%s hard=%s rev=%s lmhDiff=%s "
              "lmhMax=%s failSafe=%s" % tuple(dw(v, n) if n not in ("Pep_TmaxPrev",) else sdc(dw(v, n)) for n in (
                  "Pep_PrevBootSeq", "Pep_PrevBuild", "Pep_PrevUpS", "Pep_PrevClean", "Pep_TmaxPrev",
                  "Pep_ThrSoftPrev", "Pep_ThrHardPrev", "Pep_ThrRevPrev", "Pep_LmhDiffPrev", "Pep_LmhMaxPrev",
                  "Pep_FailSafePrev")))
        show_sum("Pep_Sum     ", raw("Pep_Sum"))
        for i in (1, 2, 3):
            show_sum("Pep_SumPrev%d" % i, raw("Pep_SumPrev%d" % i))
        show_ring("Pep_ThrRing", raw("Pep_ThrRing"), dw(v, "Pep_ThrRingPos"))
        show_ring("Pep_ThrRingPrev", raw("Pep_ThrRingPrev"), dw(v, "Pep_ThrRingPosPrev"))
        for d in range(3):
            r = raw("Pep_D%d_ResS" % d)
            if r:
                arr = struct.unpack("<%dI" % (len(r) // 4), r)
                tot = sum(arr) or 1
                print("   D%d ResS (с на рядку LUT за L): %s  mis=%s" % (
                    d, " ".join("%d:%d" % (i, x) for i, x in enumerate(arr) if x), dw(v, "Pep_D%d_ResIdxMis" % d)))
                acc, med = 0, 0
                for i, x in enumerate(arr):
                    acc += x
                    if acc * 2 >= tot:
                        med = i
                        break
                print("      медіана рядка = %d" % med)
            print("   D%d CapMin=%s CapDn=%s CapUp=%s FloorEff=%s Cap=%s LastIdx=%s" % (
                (d,) + tuple(dw(v, "Pep_D%d_%s" % (d, k)) for k in ("CapMin", "CapDn", "CapUp", "FloorEff", "Cap",
                                                                    "LastIdx"))))
        tb = raw("Pep_ThrTBand")
        if tb and len(tb) == 32:
            print("   Pep_ThrTBand (с): " + "  ".join("%s:%d" % (b, x) for b, x in zip(BANDS, struct.unpack("<8I", tb))))
        td = raw("Pep_TsDom")
        if td and len(td) == 12:
            print("   Pep_TsDom: " + "/".join(sdc(x) for x in struct.unpack("<3I", td)) +
                  "  Tlast=%s TlastOld=%s TsXBad=%s" % (sdc(dw(v, "Pep_Tlast")), sdc(dw(v, "Pep_TlastOld")),
                                                       dw(v, "Pep_TsXBad")))
    return 0


if __name__ == "__main__":
    sys.exit(main())
