// SPDX-License-Identifier: MIT
/*
 * pen.h - NT36532 pen packet parser and HID pen state (pipaprobe pen-01; pen-mode: PenMode 0/1/2, Invert/Eraser;
 * D2-2: pen-on-magnet Hall sensor, frame rate, optional b1 = eraser, tilt sign). No WDK dependencies:
 * the same file is compiled into the driver and into the host test (tests/pen_test.c).
 *
 * Sources (tags: XM = OEM Xiaomi pipa-t-oss nt36xxx.c, LX = rr1111/linux-pipa 7.1.7 nt36xxx.c,
 * LN = Lenovo TB710FU NT36532 nt36xxx.c):
 *   packet = 14 bytes point_data[66..79] (XM:1977-2037, LX:1029-1082, LN:2098-2240). point_data[0] = dummy/address,
 *   so in our buffer (data from EVENT_BUF+0) it is buf[65..78]; the driver has read them since v24 (79 bytes) but ignored them.
 *   [0] format: 0x01 data, 0xF0 / 0xF1 pen identifier (skipped, content not stored), 0xFF no pen
 *   [1..2] X BE, [3..4] Y BE, [5..6] pressure BE 0..4095, [7] tilt X int8, [8] tilt Y int8 (-60..60),
 *   [9..10] distance BE (0/1), [11] buttons b0/b1, [12] battery, [13] checksum (the OEM driver does NOT check it).
 */
#ifndef PIPA_PEN_H
#define PIPA_PEN_H

#define PEN_OFS          65      /* offset in the EVENT_BUF buffer */
#define PEN_LEN          14
#define PEN_X_MAX        17999   /* abs_x_max 1800 * 10 - 1 (XM:3194-3196, LX:1420-1422 wgp-stylus) */
#define PEN_Y_MAX        28799
#define PEN_P_MAX        4095
#define PEN_TILT_LIM     60
#define PEN_EDGE_SLACK   100     /* slightly out of range: clamp to edge; further out: garbage, drop the frame */

/* packet kind */
#define PEN_K_NONE       0       /* 0xFF: no pen */
#define PEN_K_DATA       1
#define PEN_K_ID         2       /* 0xF0 / 0xF1 */
#define PEN_K_UNKNOWN    3       /* 0x00, 0x77, 0xFD, 0xFE, ... */
#define PEN_K_RANGE      4       /* coordinates out of range */

/* HID flags */
#define PEN_F_TIP        0x01
#define PEN_F_BARREL     0x02
#define PEN_F_INRANGE    0x04
#define PEN_F_INVERT     0x08    /* pen-mode: declared for HLK (MS "Required HID TLC": Optional, HLK Yes); D2-2: only with PenBtn2=1 */
#define PEN_F_ERASER     0x10    /* Smart Pen 2 has no tail eraser; D2-2: button b1 acts as the "eraser button" only with PenBtn2=1, else 0 */

/* pen-mode: Parameters\PenMode (read once in DeviceAdd). Any other value = 0. */
#define PEN_MODE_OFF     0UL     /* exactly v31: no pen collection, no parsing, no SPI write */
#define PEN_MODE_HID     1UL     /* HID Pen + HOST_CMD 0x7B 0x01 after every firmware load (like pen-01 PenEnable=1) */
#define PEN_MODE_WATCH   2UL     /* Pen_* statistics only, from the 79 bytes already read: no pen collection and NO 0x7B write */

#define RID_PEN          0x02
#define PEN_RPT_LEN      12      /* sizeof(HID_PEN_RPT); checked by C_ASSERT / _Static_assert */

#pragma pack(push,1)
typedef struct {
    UCHAR  reportId;
    UCHAR  flags;                /* PEN_F_* */
    USHORT x, y, pressure;
    SHORT  tiltX, tiltY;         /* 0.01 degree */
} HID_PEN_RPT;
#pragma pack(pop)

typedef struct {
    USHORT x, y, p, dist;
    signed char tx, ty;
    UCHAR btn, bat;
} PEN_FRAME;

typedef struct {
    HID_PEN_RPT last;            /* last report built */
    UCHAR active;                /* 1 = Windows considers the pen in range (InRange=1 in last) */
    UCHAR btn2;                  /* D2-2: Parameters\PenBtn2 = 1 -> button b1 = eraser (Invert/Eraser); 0 = b1 ignored (as before) */
    UCHAR tiltFlip;              /* D2-2: Parameters\PenTilt: bit0 = invert X tilt sign, bit1 = Y (sign relative to Windows unverified) */
    UCHAR erasing;               /* D2-2: eraser mode latched at touch-down (MS: the button does not toggle during contact) */
} PEN_STATE;

/* D2-2, gate M4: pen Hall sensor (TLMM GPIO136 = bit0, GPIO138 = bit1; IN read only). Android/Linux disable the pen while on the magnet
 * (XM:1203 !pen_charge_connect; enuma idtp9220_hall3_irq_handler "pen attach"). Polarity on pipa unverified: DTS gives pull-up
 * (sm8250-xiaomi-pipa.dts hall_intr3/4_active), NabuPen treats "on magnet" = (pins & 3) != 3 (nabu-pen-driver.c:468), i.e. LOW. */
#define PEN_DOCK_OBS     0UL     /* Hall_* and Pen_DockFr statistics only; no filter (default) */
#define PEN_DOCK_LOW     1UL     /* on magnet = any pin LOW -> no pen reports */
#define PEN_DOCK_HIGH    2UL     /* inverted polarity: any pin HIGH */
#define PEN_DOCK_MS      50UL    /* level must stay stable this long to change state (magnet bounce) */

typedef struct {
    UCHAR init, raw, stable, docked;
    ULONG rawMs;                 /* when raw last changed */
    ULONG edges;                 /* raw level changes (including bounce) */
    ULONG docks;                 /* transitions to "on magnet" after debounce */
} PEN_DOCK;

/* U2 (review cc81f01): Hall pin CFG is usable for the filter only as GPIO (FUNC bits 2..5 = 0), input (OE bit 9 = 0) and pull-up (PULL 1:0 = 3),
 * as in DTS (bias-pull-up). Without a pull-up the open-drain level floats: no filter, statistics only. */
#define PEN_HALL_CFG_MASK  ((0xFUL << 2) | (1UL << 9) | 3UL)
#define PEN_HALL_CFG_WANT  3UL
static ULONG PenHallCfgOk(ULONG cfg0, ULONG cfg1)
{
    return ((cfg0 & PEN_HALL_CFG_MASK) == PEN_HALL_CFG_WANT && (cfg1 & PEN_HALL_CFG_MASK) == PEN_HALL_CFG_WANT) ? 1UL : 0UL;
}

static ULONG PenDockModeFromReg(ULONG v) { return (v == PEN_DOCK_LOW || v == PEN_DOCK_HIGH) ? v : PEN_DOCK_OBS; }

/* stable bits -> "on magnet". OBS counts by LOW (like NabuPen) so that Hall_Dock in the registry already means something. */
static UCHAR PenDockLevel(UCHAR bits, ULONG mode)
{
    bits &= 3;
    return (UCHAR)((mode == PEN_DOCK_HIGH) ? (bits != 0) : (bits != 3));
}

/* debounce step (every ~10 ms). 1 = stable state changed (the first call too). */
static ULONG PenDockStep(PEN_DOCK *d, UCHAR raw, ULONG mode, ULONG now)
{
    UCHAR nd;
    raw &= 3;
    if (!d->init) {
        d->init = 1; d->raw = raw; d->stable = raw; d->rawMs = now;
        d->docked = PenDockLevel(raw, mode); if (d->docked) d->docks++;
        return 1;
    }
    if (raw != d->raw) { d->raw = raw; d->rawMs = now; d->edges++; return 0; }
    if (raw == d->stable || (now - d->rawMs) < PEN_DOCK_MS) return 0;
    d->stable = raw;
    nd = PenDockLevel(raw, mode);
    if (nd && !d->docked) d->docks++;
    d->docked = nd;
    return 1;
}

/* D2-2: in-range pen frame rate (HLK reference ~133 Hz) and the longest gap inside a stroke.
 * Counts buffer READS with in-range pen data (review Z3): repeats of the same frame on INT timeout count here too. */
#define PEN_RATE_GAP_MS  250UL   /* longer gap = new stroke: rate restarts, not counted in GapMax */
typedef struct { ULONG lastMs, secMs, cnt, hz, hzMax, gapMax; } PEN_RATE;

static void PenRateStep(PEN_RATE *r, ULONG now)
{
    ULONG g = now - r->lastMs;
    if (r->lastMs != 0 && g < PEN_RATE_GAP_MS) {
        if (g > r->gapMax) r->gapMax = g;
    } else {
        r->secMs = now; r->cnt = 0;              /* new stroke */
    }
    r->lastMs = now; if (r->lastMs == 0) r->lastMs = 1;
    if ((now - r->secMs) >= 1000UL) {
        r->hz = r->cnt; if (r->cnt > r->hzMax) r->hzMax = r->cnt;
        r->secMs = now; r->cnt = 0;
    }
    r->cnt++;
}

/* second top-level collection: Digitizer/Pen. Comes AFTER the unchanged touch collection; all global items are set explicitly. */
#define PEN_REPORT_DESC \
    0x05,0x0D, 0x09,0x02, 0xA1,0x01,                         /* Digitizer / Pen / App */ \
      0x85,RID_PEN, \
      0x09,0x20, 0xA1,0x00,                                  /* Stylus / Physical */ \
        0x15,0x00, 0x25,0x01, 0x75,0x01, 0x95,0x05, \
        0x09,0x42, 0x09,0x44, 0x09,0x32, 0x09,0x3C, 0x09,0x45, 0x81,0x02,   /* Tip, Barrel, In Range, Invert, Eraser */ \
        0x95,0x03, 0x81,0x03,                                /* 3 padding bits */ \
        0x05,0x01, 0x75,0x10, 0x95,0x01, \
        0x55,0x0E, 0x65,0x11, 0x35,0x00,                     /* 0.01 cm */ \
        0x09,0x30, 0x26,0x4F,0x46, 0x46,0xC8,0x05, 0x81,0x02,   /* X 0..17999, 14.80 cm */ \
        0x09,0x31, 0x26,0x7F,0x70, 0x46,0x42,0x09, 0x81,0x02,   /* Y 0..28799, 23.70 cm */ \
        0x55,0x00, 0x65,0x00, 0x45,0x00, \
        0x05,0x0D, 0x09,0x30, 0x26,0xFF,0x0F, 0x81,0x02,        /* Tip Pressure 0..4095 */ \
        0x65,0x14, 0x16,0x90,0xE8, 0x26,0x70,0x17, 0x35,0xC4, 0x45,0x3C, \
        0x09,0x3D, 0x81,0x02, 0x09,0x3E, 0x81,0x02,             /* X/Y Tilt: -6000..6000 = -60..60 deg */ \
        0x65,0x00, 0x15,0x00, 0x35,0x00, 0x45,0x00, \
      0xC0, \
    0xC0

/* registry value -> mode; unknown = off (safe side) */
static ULONG PenModeFromReg(ULONG v)
{
    return (v == PEN_MODE_HID || v == PEN_MODE_WATCH) ? v : PEN_MODE_OFF;
}

/* pen-sprint (1.0.0.53): Parameters\PenEnable is the main switch above PenMode. Value absent -> 1 (PenMode decides).
 * 0 or anything else but 1 -> off (exactly v31: no pen collection, no reports, no 0x7B). Takes effect after restart-device. */
#define PEN_ENABLE_DEF   1UL
static ULONG PenModeEffective(ULONG enable, ULONG mode)
{
    return (enable == 1UL) ? PenModeFromReg(mode) : PEN_MODE_OFF;
}

static USHORT PenBe16(const UCHAR *b) { return (USHORT)(((USHORT)b[0] << 8) | b[1]); }

static signed char PenTilt(UCHAR v)
{
    int t = (v & 0x80) ? (int)v - 256 : (int)v;
    if (t > PEN_TILT_LIM) t = PEN_TILT_LIM;
    if (t < -PEN_TILT_LIM) t = -PEN_TILT_LIM;
    return (signed char)t;
}

/* b = 14 bytes of the pen packet (buf + PEN_OFS). f is filled only for PEN_K_DATA. */
static ULONG PenParse(const UCHAR *b, PEN_FRAME *f)
{
    if (b[0] == 0xFF) return PEN_K_NONE;
    if (b[0] == 0xF0 || b[0] == 0xF1) return PEN_K_ID;
    if (b[0] != 0x01) return PEN_K_UNKNOWN;
    f->x = PenBe16(b + 1);
    f->y = PenBe16(b + 3);
    if (f->x > PEN_X_MAX + PEN_EDGE_SLACK || f->y > PEN_Y_MAX + PEN_EDGE_SLACK) return PEN_K_RANGE;
    if (f->x > PEN_X_MAX) f->x = PEN_X_MAX;
    if (f->y > PEN_Y_MAX) f->y = PEN_Y_MAX;
    f->p = PenBe16(b + 5);
    if (f->p > PEN_P_MAX) f->p = PEN_P_MAX;
    f->tx = PenTilt(b[7]);
    f->ty = PenTilt(b[8]);
    f->dist = PenBe16(b + 9);
    f->btn = (UCHAR)(b[11] & 0x03);
    f->bat = b[12];
    return PEN_K_DATA;
}

/* NovaTek checksum: sum of n-1 bytes, two's complement, compare with the last one (XM:1612-1637, 1698-1725) */
static ULONG PenCsOk(const UCHAR *b, ULONG n)
{
    ULONG i;
    UCHAR s = 0;
    for (i = 0; i + 1 < n; i++) s = (UCHAR)(s + b[i]);
    return ((UCHAR)(~s + 1) == b[n - 1]) ? 1UL : 0UL;
}

/* pen gone (0xFF, silence, pause, firmware load): one InRange=0/Tip=0 report with the last X/Y (MS HID pen requirement).
 * 1 = *out must be sent. */
static ULONG PenRelease(PEN_STATE *s, HID_PEN_RPT *out)
{
    if (!s->active) return 0;
    s->active = 0;
    s->erasing = 0;
    s->last.flags = 0;
    s->last.pressure = 0;
    *out = s->last;
    return 1;
}

/* frame -> HID report. 1 = *out must be sent. ID / unknown / out of range do not change state (like OEM goto XFER_ERROR). */
static ULONG PenApply(PEN_STATE *s, ULONG kind, const PEN_FRAME *f, HID_PEN_RPT *out)
{
    UCHAR fl = 0, b2;
    SHORT tx, ty;
    if (kind == PEN_K_NONE) return PenRelease(s, out);
    if (kind != PEN_K_DATA) return 0;
    if (f->dist == 0 && f->p == 0) return PenRelease(s, out);   /* BTN_TOOL_PEN = !!distance || !!pressure */
    fl = PEN_F_INRANGE;
    b2 = (UCHAR)((s->btn2 && (f->btn & 0x02)) ? 1 : 0);
    if (f->p != 0) {                                            /* BTN_TOUCH = !!pressure */
        if (!s->active || !(s->last.flags & (PEN_F_TIP | PEN_F_ERASER))) s->erasing = b2;   /* only at touch-down */
        fl = (UCHAR)(fl | (s->erasing ? (PEN_F_ERASER | PEN_F_INVERT) : PEN_F_TIP));        /* MS: Eraser instead of Tip */
    } else {
        s->erasing = 0;
        if (b2) fl |= PEN_F_INVERT;                             /* eraser button in range = Invert */
    }
    if (f->btn & 0x01) fl |= PEN_F_BARREL;
    tx = (SHORT)(f->tx * 100); ty = (SHORT)(f->ty * 100);
    if (s->tiltFlip & 1) tx = (SHORT)-tx;
    if (s->tiltFlip & 2) ty = (SHORT)-ty;
    s->active = 1;
    s->last.reportId = RID_PEN;
    s->last.flags = fl;
    s->last.x = f->x;
    s->last.y = f->y;
    s->last.pressure = f->p;
    s->last.tiltX = tx;
    s->last.tiltY = ty;
    *out = s->last;
    return 1;
}

#endif
