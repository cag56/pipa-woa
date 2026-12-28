// SPDX-License-Identifier: MIT
/* pen_test.c - host test of pen.h on synthetic frames. Build and run: tests/run.sh */
#include <stdio.h>
#include <string.h>
typedef unsigned char UCHAR; typedef unsigned short USHORT; typedef short SHORT; typedef unsigned int ULONG;
#include "../pen.h"
_Static_assert(sizeof(HID_PEN_RPT) == PEN_RPT_LEN, "HID_PEN_RPT size");

static int fails, checks;
#define CK(c) do { checks++; if (!(c)) { fails++; printf("FAIL line %d: %s\n", __LINE__, #c); } } while (0)

static void mk(UCHAR *b, int x, int y, int p, int tx, int ty, int d, int btn, int bat)
{
    ULONG i; UCHAR s = 0;
    b[0] = 0x01; b[1] = x >> 8; b[2] = x; b[3] = y >> 8; b[4] = y; b[5] = p >> 8; b[6] = p;
    b[7] = (UCHAR)tx; b[8] = (UCHAR)ty; b[9] = d >> 8; b[10] = d; b[11] = btn; b[12] = bat;
    for (i = 0; i < 13; i++) s += b[i];
    b[13] = (UCHAR)(~s + 1);
}

#include "touch_desc.inc"      /* RID_FINGER..gRpt, cut out of probe.c by run.sh */

/* minimal HID descriptor parser: collection balance, bits of each Input report per report id */
static int hid(const UCHAR *d, ULONG n, unsigned *bits, int *tlc)
{
    ULONG i = 0; int depth = 0, rid = 0; unsigned sz = 0, cnt = 0;
    while (i < n) {
        UCHAR h = d[i++]; int l = h & 3, k, v = 0; if (l == 3) l = 4;
        if (i + l > n) return -1;
        for (k = 0; k < l; k++) v |= (int)((unsigned)d[i + k] << (8 * k));
        i += l;
        switch (h & 0xFC) {
        case 0xA0: if (depth++ == 0) (*tlc)++; break;
        case 0xC0: if (--depth < 0) return -2; break;
        case 0x84: rid = v; break;
        case 0x74: sz = v; break;
        case 0x94: cnt = v; break;
        case 0x80: if (rid < 0 || rid > 15) return -3; bits[rid] += sz * cnt; break;
        }
    }
    return depth;
}

int main(void)
{
    UCHAR b[14]; PEN_FRAME f; PEN_STATE s; HID_PEN_RPT r;
    static const UCHAR desc[] = { PEN_REPORT_DESC };
    unsigned bits[16] = { 0 }; int tlc = 0, i;
    memset(&s, 0, sizeof s); memset(&f, 0, sizeof f);

    /* descriptor: closed, one top-level collection, report length = struct size */
    CK(hid(desc, sizeof desc, bits, &tlc) == 0); CK(tlc == 1);
    CK(bits[RID_PEN] == 8 * (PEN_RPT_LEN - 1));

    /* pen-mode: required (MS: X, Y, Tip, In Range, Barrel) and HLK-optional (Invert, Eraser, Tip Pressure) usages are present */
    {
        static const UCHAR u[][2] = { {0x09,0x30}, {0x09,0x31}, {0x09,0x42}, {0x09,0x32}, {0x09,0x44}, {0x09,0x3C}, {0x09,0x45}, {0x09,0x3D}, {0x09,0x3E} };
        ULONG k, j, hit;
        for (k = 0; k < sizeof u / sizeof u[0]; k++) {
            for (hit = 0, j = 0; j + 1 < sizeof desc; j++) if (desc[j] == u[k][0] && desc[j + 1] == u[k][1]) hit = 1;
            CK(hit);
        }
        CK(PEN_F_INVERT == 0x08 && PEN_F_ERASER == 0x10);       /* usage order: Tip b0, Barrel b1, InRange b2, Invert b3, Eraser b4 */
        CK(PenModeFromReg(1) == PEN_MODE_HID && PenModeFromReg(7) == PEN_MODE_OFF);
        /* pen-sprint: PenEnable above PenMode; only 1 lets PenMode decide, 0 and junk = off */
        CK(PEN_ENABLE_DEF == 1UL);
        CK(PenModeEffective(1, 1) == PEN_MODE_HID && PenModeEffective(1, 2) == PEN_MODE_WATCH && PenModeEffective(1, 0) == PEN_MODE_OFF);
        CK(PenModeEffective(0, 1) == PEN_MODE_OFF && PenModeEffective(0, 2) == PEN_MODE_OFF);
        CK(PenModeEffective(2, 1) == PEN_MODE_OFF && PenModeEffective(0xFFFFFFFFUL, 1) == PEN_MODE_OFF);
    }

    /* combined descriptor as in PrbEvtDeviceAdd: touch collection + pen collection; touch report = 62 bytes */
    {
        static UCHAR both[sizeof(gRpt) + sizeof(desc)]; unsigned b1[16] = { 0 }, b2[16] = { 0 }; int t1 = 0, t2 = 0;
        memcpy(both, gRpt, sizeof gRpt); memcpy(both + sizeof gRpt, desc, sizeof desc);
        CK(hid(gRpt, sizeof gRpt, b1, &t1) == 0 && t1 == 1 && b1[RID_FINGER] == 8 * 61);
        CK(hid(both, sizeof both, b2, &t2) == 0 && t2 == 2);
        CK(b2[RID_FINGER] == b1[RID_FINGER] && b2[RID_PEN] == 8 * (PEN_RPT_LEN - 1));
        CK(RID_PEN != RID_FINGER && RID_PEN != RID_DEVCAPS);
        printf("touch desc %u bytes, pen desc %u bytes\n", (unsigned)sizeof gRpt, (unsigned)sizeof desc);
    }

    /* no pen -> send nothing */
    memset(b, 0xFF, 14);
    CK(PenParse(b, &f) == PEN_K_NONE); CK(PenApply(&s, PEN_K_NONE, &f, &r) == 0);

    /* hover */
    mk(b, 9000, 14400, 0, 10, -20, 1, 0, 77);
    CK(PenCsOk(b, 14)); CK(PenParse(b, &f) == PEN_K_DATA);
    CK(f.x == 9000 && f.y == 14400 && f.p == 0 && f.tx == 10 && f.ty == -20 && f.dist == 1 && f.btn == 0 && f.bat == 77);
    CK(PenApply(&s, PEN_K_DATA, &f, &r) == 1); CK(s.active);
    CK(r.reportId == 2 && r.flags == PEN_F_INRANGE && r.x == 9000 && r.y == 14400 && r.pressure == 0);
    CK(r.tiltX == 1000 && r.tiltY == -2000);

    /* contact with pressure and button 1; button 2 does not go to Barrel */
    mk(b, 9001, 14401, 4095, -60, 60, 1, 1, 77); PenParse(b, &f); PenApply(&s, PEN_K_DATA, &f, &r);
    CK(r.flags == (PEN_F_INRANGE | PEN_F_TIP | PEN_F_BARREL) && r.pressure == 4095 && r.tiltX == -6000 && r.tiltY == 6000);
    mk(b, 9001, 14401, 5, 0, 0, 0, 2, 77); PenParse(b, &f); CK(PenApply(&s, PEN_K_DATA, &f, &r) == 1);
    CK(r.flags == (PEN_F_INRANGE | PEN_F_TIP) && f.btn == 2);      /* distance 0 but pressure present -> in range */

    /* ID, unknown formats, bad coordinates: state unchanged, no report */
    { static const UCHAR k[] = { 0xF0, 0xF1 }; for (i = 0; i < 2; i++) { memset(b, 0x5A, 14); b[0] = k[i]; CK(PenParse(b, &f) == PEN_K_ID); CK(!PenApply(&s, PEN_K_ID, &f, &r)); } }
    { static const UCHAR k[] = { 0x00, 0x77, 0xFD, 0xFE, 0xCC, 0x02 }; for (i = 0; i < 6; i++) { memset(b, k[i], 14); CK(PenParse(b, &f) == PEN_K_UNKNOWN); CK(!PenApply(&s, PEN_K_UNKNOWN, &f, &r)); } }
    mk(b, 18200, 100, 0, 0, 0, 1, 0, 0); CK(PenParse(b, &f) == PEN_K_RANGE); CK(!PenApply(&s, PEN_K_RANGE, &f, &r));
    mk(b, 100, 0xFFFF, 0, 0, 0, 1, 0, 0); CK(PenParse(b, &f) == PEN_K_RANGE);
    CK(s.active);

    /* gone: exactly one report 0 with the last coordinates, then silence */
    CK(PenApply(&s, PEN_K_NONE, &f, &r) == 1); CK(r.flags == 0 && r.pressure == 0 && r.x == 9001 && r.y == 14401 && r.reportId == 2);
    CK(PenApply(&s, PEN_K_NONE, &f, &r) == 0); CK(PenRelease(&s, &r) == 0);

    /* format 0x01 but distance = 0 and pressure = 0 -> not in range */
    mk(b, 50, 50, 0, 0, 0, 0, 0, 0); PenParse(b, &f); CK(PenApply(&s, PEN_K_DATA, &f, &r) == 0);
    mk(b, 50, 50, 0, 0, 0, 1, 0, 0); PenParse(b, &f); CK(PenApply(&s, PEN_K_DATA, &f, &r) == 1);
    mk(b, 60, 60, 0, 0, 0, 0, 0, 0); PenParse(b, &f); CK(PenApply(&s, PEN_K_DATA, &f, &r) == 1);
    CK(r.flags == 0 && r.x == 50 && r.y == 50);

    /* limits: edge is clamped, pressure and tilt are clipped */
    mk(b, 18000, 28850, 5000, 127, -128, 1, 3, 255); CK(PenParse(b, &f) == PEN_K_DATA);
    CK(f.x == 17999 && f.y == 28799 && f.p == 4095 && f.tx == 60 && f.ty == -60 && f.btn == 3);

    /* checksum */
    b[13] ^= 1; CK(!PenCsOk(b, 14));
    memset(b, 0xFF, 14); CK(!PenCsOk(b, 14));

    /* D2-2: PenBtn2 = 0 (default): b1 ignored, Invert/Eraser 0 in any state */
    memset(&s, 0, sizeof s);
    mk(b, 100, 100, 0, 0, 0, 1, 2, 0); PenParse(b, &f); PenApply(&s, PEN_K_DATA, &f, &r); CK(r.flags == PEN_F_INRANGE);
    mk(b, 100, 100, 900, 0, 0, 1, 2, 0); PenParse(b, &f); PenApply(&s, PEN_K_DATA, &f, &r); CK(r.flags == (PEN_F_INRANGE | PEN_F_TIP));
    /* PenBtn2 = 1: b1 in range = Invert; contact with b1 = Eraser instead of Tip (MS "eraser button"); latched at touch-down */
    memset(&s, 0, sizeof s); s.btn2 = 1;
    mk(b, 100, 100, 0, 0, 0, 1, 2, 0); PenParse(b, &f); PenApply(&s, PEN_K_DATA, &f, &r); CK(r.flags == (PEN_F_INRANGE | PEN_F_INVERT));
    mk(b, 100, 100, 900, 0, 0, 1, 2, 0); PenParse(b, &f); PenApply(&s, PEN_K_DATA, &f, &r);
    CK(r.flags == (PEN_F_INRANGE | PEN_F_INVERT | PEN_F_ERASER) && r.pressure == 900);
    mk(b, 101, 100, 900, 0, 0, 1, 0, 0); PenParse(b, &f); PenApply(&s, PEN_K_DATA, &f, &r);   /* button released during contact */
    CK(r.flags == (PEN_F_INRANGE | PEN_F_INVERT | PEN_F_ERASER));
    mk(b, 102, 100, 0, 0, 0, 1, 0, 0); PenParse(b, &f); PenApply(&s, PEN_K_DATA, &f, &r); CK(r.flags == PEN_F_INRANGE);
    mk(b, 103, 100, 700, 0, 0, 1, 0, 0); PenParse(b, &f); PenApply(&s, PEN_K_DATA, &f, &r); CK(r.flags == (PEN_F_INRANGE | PEN_F_TIP));
    mk(b, 104, 100, 700, 0, 0, 1, 3, 0); PenParse(b, &f); PenApply(&s, PEN_K_DATA, &f, &r);   /* pressed during contact: stays Tip */
    CK(r.flags == (PEN_F_INRANGE | PEN_F_TIP | PEN_F_BARREL));
    mk(b, 104, 100, 700, 0, 0, 1, 2, 0); PenParse(b, &f); PenApply(&s, PEN_K_DATA, &f, &r); PenRelease(&s, &r);
    CK(r.flags == 0 && !s.erasing);
    /* PenTilt: bit0 inverts X, bit1 inverts Y */
    memset(&s, 0, sizeof s); s.tiltFlip = 1;
    mk(b, 1, 1, 0, 20, -30, 1, 0, 0); PenParse(b, &f); PenApply(&s, PEN_K_DATA, &f, &r); CK(r.tiltX == -2000 && r.tiltY == -3000);
    s.tiltFlip = 3; PenApply(&s, PEN_K_DATA, &f, &r); CK(r.tiltX == -2000 && r.tiltY == 3000);
    s.tiltFlip = 2; PenApply(&s, PEN_K_DATA, &f, &r); CK(r.tiltX == 2000 && r.tiltY == 3000);

    /* D2-2: Hall debounce: first call = state at once; change only after 50 ms of stability */
    {
        PEN_DOCK d; memset(&d, 0, sizeof d);
        CK(PenDockStep(&d, 3, PEN_DOCK_LOW, 100) == 1 && !d.docked && d.docks == 0);
        CK(PenDockStep(&d, 2, PEN_DOCK_LOW, 110) == 0 && !d.docked);
        CK(PenDockStep(&d, 2, PEN_DOCK_LOW, 159) == 0 && !d.docked);
        CK(PenDockStep(&d, 2, PEN_DOCK_LOW, 160) == 1 && d.docked && d.docks == 1);
        CK(PenDockStep(&d, 3, PEN_DOCK_LOW, 170) == 0 && PenDockStep(&d, 2, PEN_DOCK_LOW, 180) == 0 && d.edges == 3);
        CK(PenDockStep(&d, 2, PEN_DOCK_LOW, 400) == 0 && d.docked && d.docks == 1);        /* returned to stable: no change */
        memset(&d, 0, sizeof d);
        CK(PenDockStep(&d, 0, PEN_DOCK_HIGH, 5) == 1 && !d.docked);                        /* polarity HIGH */
        CK(PenDockStep(&d, 0xFD, PEN_DOCK_HIGH, 6) == 0 && d.raw == 1);                    /* upper bits are discarded */
        CK(PenDockStep(&d, 1, PEN_DOCK_HIGH, 60) == 1 && d.docked);
        memset(&d, 0, sizeof d);
        CK(PenDockStep(&d, 0, PEN_DOCK_OBS, 5) == 1 && d.docked && d.docks == 1);          /* already on magnet at start */
    }
    /* D2-2: rate: 1 frame/ms for 2 s = 1000/s; a 249 ms gap goes to GapMax, 250 does not */
    {
        PEN_RATE q; ULONG t; memset(&q, 0, sizeof q);
        for (t = 1000; t < 3001; t++) PenRateStep(&q, t);
        CK(q.hzMax == 1000 && q.gapMax == 1);
        PenRateStep(&q, 3249); CK(q.gapMax == 249);
        PenRateStep(&q, 3499); CK(q.gapMax == 249 && q.cnt == 1);         /* exactly 250 ms = new stroke */
        memset(&q, 0, sizeof q); PenRateStep(&q, 0); CK(q.lastMs == 1 && q.cnt == 1);       /* time 0 does not lose the "previous frame" */
    }
    CK(PenDockModeFromReg(2) == PEN_DOCK_HIGH && PenDockModeFromReg(0x10) == PEN_DOCK_OBS);
    /* U2: Hall CFG is usable only as GPIO input with pull-up on BOTH pins; drive strength (bits 6..8) does not matter */
    CK(PenHallCfgOk(0x3, 0x3) && PenHallCfgOk(0x3 | (2u << 6), 0x3 | (7u << 6)));
    CK(!PenHallCfgOk(0x0, 0x3) && !PenHallCfgOk(0x3, 0x1) && !PenHallCfgOk(0x3, 0x2));     /* no pull, pull-down, keeper */
    CK(!PenHallCfgOk(0x3 | (1u << 2), 0x3) && !PenHallCfgOk(0x3, 0x3 | (1u << 9)));        /* not GPIO; output */

    /* buffer offset: point_data[66] (with dummy) = buf[65]; the whole packet fits in the 79-byte read */
    CK(PEN_OFS == 66 - 1); CK(PEN_OFS + PEN_LEN == 79);

    printf("%s: %d checks, %d failed\n", fails ? "FAIL" : "OK", checks, fails);
    return fails != 0;
}
