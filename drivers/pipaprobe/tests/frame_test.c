// SPDX-License-Identifier: MIT
/* frame_test.c - host test of PrbPenFrame (pen-mode): run.sh cuts the function text out of probe.c.
 * Checks: PenMode=2 (PenWatch) only counts Pen_* and sends NO HID report; PenMode=1 sends; 0 in Invert/Eraser. */
#include <stdio.h>
#include <string.h>
typedef unsigned char UCHAR; typedef unsigned short USHORT; typedef short SHORT; typedef unsigned int ULONG; typedef int LONG;
typedef unsigned char BOOLEAN; typedef unsigned char *PUCHAR;
#define VOID void
#define TRUE 1
#define FALSE 0
#define _Inout_
#define _In_
#define _In_reads_(n)
#define RtlZeroMemory(p, n) memset((p), 0, (n))
#define READ_REGISTER_ULONG(p) (hallReads++, *(p))
#include <wchar.h>
typedef const wchar_t *PCWSTR; typedef long long LONGLONG; typedef struct { LONGLONG QuadPart; } PHYSICAL_ADDRESS; typedef int WDFKEY;
#define PAGE_READONLY 0x02
#define PAGE_READWRITE 0x04
#define PAGE_NOCACHE 0x200
#define TLMM_WEST 0x0F100000ULL
#include "../pen.h"
typedef struct { BOOLEAN PenOn, PenWatch; PEN_STATE Pen;
    ULONG PenData, PenNone, PenId, PenUnk, PenUnkFmt, PenRange, PenLastMs;
    ULONG PenCsOk, PenCsBad, PenPtCsOk, PenPtCsBad, PenPMax, PenDMax, PenBtnOr, PenBat, PenRaw[4];
    LONG PenTxMin, PenTxMax, PenTyMin, PenTyMax; ULONG PenScrOff, PenLift; volatile LONG DispState;
    PEN_DOCK Dock; PEN_RATE PenRate; PUCHAR Hall;
    ULONG DockMode, HallCfg0, HallCfg1, HallOk, HallSamples, HallLastMs, PenDockFr, PenDockSup;
    BOOLEAN HallEn, HallPend; ULONG HallSkip; } PRB_CTX;
static ULONG now_ = 5000, sends, hallReads; static HID_PEN_RPT lastSent;
static ULONG MsNow(void) { return now_; }
static void PrbPenSend(PRB_CTX *c, const HID_PEN_RPT *r) { (void)c; sends++; lastSent = *r; }
/* fake 3 pages of TLMM WEST (GPIO136..138): CFG +0x0 / +0x2000, IN = bit0 at offset +0x4 / +0x2004 */
static ULONG tlmm[3 * 0x1000 / 4];
/* U1: registry stubs (Device Parameters\Hall_Pend, Hall_Skip) and mapping stubs */
static ULONG regPend, regSkip, devSets, maps, unmaps, mapProt, mapFail; static unsigned long long mapPa; static int mapBeforePend;
static ULONG PrbDevGet(PRB_CTX *c, PCWSTR n, ULONG def) { (void)c; return wcscmp(n, L"Hall_Pend") == 0 ? regPend : def; }
static VOID PrbDevSet(PRB_CTX *c, PCWSTR n, ULONG v) { (void)c; devSets++; if (wcscmp(n, L"Hall_Pend") == 0) regPend = v; }
static VOID Put(WDFKEY k, PCWSTR n, ULONG v) { (void)k; if (wcscmp(n, L"Hall_Skip") == 0) regSkip = v; }
static void *MmMapIoSpaceEx(PHYSICAL_ADDRESS pa, ULONG len, ULONG prot)
{ maps++; mapPa = (unsigned long long)pa.QuadPart; mapProt = prot; if (!regPend) mapBeforePend = 1; (void)len; return mapFail ? NULL : (void *)tlmm; }
static VOID MmUnmapIoSpace(void *p, ULONG len) { (void)p; (void)len; unmaps++; }
static ULONG Rd(PUCHAR b, ULONG off) { return *(ULONG *)(b + off); }
#include "pen_frame.inc"     /* PrbPenLift, PrbDockSuppress, PrbHallTick, PrbHallStart, PrbHallStop, PrbPenStatsInit, PrbPenFrame */
static void hall(int g136, int g138) { tlmm[0x4 / 4] = (ULONG)g136; tlmm[0x2004 / 4] = (ULONG)g138; }

static int fails, checks;
#define CK(x) do { checks++; if (!(x)) { fails++; printf("FAIL line %d: %s\n", __LINE__, #x); } } while (0)

static UCHAR buf[79];
static void frame(int fmt, int x, int y, int p, int tx, int ty, int d, int btn)
{
    UCHAR *b = buf + PEN_OFS; ULONG i; UCHAR s = 0;
    memset(buf, 0, sizeof buf);
    b[0] = (UCHAR)fmt; b[1] = x >> 8; b[2] = x; b[3] = y >> 8; b[4] = y; b[5] = p >> 8; b[6] = p;
    b[7] = (UCHAR)tx; b[8] = (UCHAR)ty; b[9] = d >> 8; b[10] = d; b[11] = btn; b[12] = 50;
    for (i = 0; i < 13; i++) s += b[i];
    b[13] = (UCHAR)(~s + 1);
    if (fmt == 0xFF) memset(b, 0xFF, PEN_LEN);
}
static void stream(PRB_CTX *c)
{
    frame(0x01, 100, 200, 0, 5, -5, 1, 0);   PrbPenFrame(c, buf);   /* hover */
    frame(0x01, 110, 210, 3000, 30, -30, 1, 3); PrbPenFrame(c, buf); /* contact, both buttons */
    frame(0xF0, 0, 0, 0, 0, 0, 0, 0);       PrbPenFrame(c, buf);   /* ID */
    frame(0x77, 0, 0, 0, 0, 0, 0, 0);       PrbPenFrame(c, buf);   /* unknown */
    frame(0xFF, 0, 0, 0, 0, 0, 0, 0);       PrbPenFrame(c, buf);   /* gone */
}

int main(void)
{
    PRB_CTX c;
    /* PenMode = 2: statistics yes, no reports, HID state untouched */
    memset(&c, 0, sizeof c); c.PenWatch = 1; c.DispState = 1; PrbPenStatsInit(&c); sends = 0; stream(&c);
    CK(sends == 0); CK(c.Pen.active == 0);
    CK(c.PenData == 2 && c.PenId == 1 && c.PenUnk == 1 && c.PenUnkFmt == 0x77 && c.PenNone == 1);
    CK(c.PenPMax == 3000 && c.PenDMax == 1 && c.PenBtnOr == 3 && c.PenBat == 50 && c.PenTxMin == 5 && c.PenTxMax == 30);
    CK(c.PenTyMin == -30 && c.PenTyMax == -5);                     /* Z2: real limits, not 0 */
    CK(c.PenCsOk == 2 && c.PenCsBad == 0 && c.PenLastMs == now_);

    /* PenMode = 1: the same frames -> 3 reports (hover, contact, release); Invert/Eraser never 1 */
    memset(&c, 0, sizeof c); c.PenOn = 1; c.DispState = 1; PrbPenStatsInit(&c); sends = 0; stream(&c);
    CK(sends == 3); CK(lastSent.flags == 0 && lastSent.x == 110 && lastSent.y == 210);
    CK(c.PenData == 2);
    frame(0x01, 120, 220, 4095, 0, 0, 1, 3); PrbPenFrame(&c, buf);
    CK(sends == 4 && (lastSent.flags & (PEN_F_INVERT | PEN_F_ERASER)) == 0 && lastSent.flags == (PEN_F_TIP | PEN_F_BARREL | PEN_F_INRANGE));

    /* Z2: before the first data frame limits = +127/-127 ("no data yet" marker); one frame -> min = max = value */
    memset(&c, 0, sizeof c); c.PenWatch = 1; PrbPenStatsInit(&c);
    CK(c.PenTxMin == 127 && c.PenTxMax == -127 && c.PenTyMin == 127 && c.PenTyMax == -127);
    frame(0x01, 1, 1, 0, -12, 40, 1, 0); PrbPenFrame(&c, buf);
    CK(c.PenTxMin == -12 && c.PenTxMax == -12 && c.PenTyMin == 40 && c.PenTyMax == 40);

    /* Z1: mode 1, display off (DispState 0): pen not in range -> no report; statistics continue */
    memset(&c, 0, sizeof c); c.PenOn = 1; c.DispState = 0; PrbPenStatsInit(&c); sends = 0; stream(&c);
    CK(sends == 0 && c.Pen.active == 0 && c.PenScrOff == 5 && c.PenData == 2);
    /* Z1: pen in range, display turns off -> exactly one release with the last X/Y, then silence; display on -> reports again */
    memset(&c, 0, sizeof c); c.PenOn = 1; c.DispState = 1; PrbPenStatsInit(&c); sends = 0;
    frame(0x01, 300, 400, 2000, 0, 0, 1, 0); PrbPenFrame(&c, buf); CK(sends == 1 && c.Pen.active);
    c.DispState = 0;
    frame(0x01, 310, 410, 2000, 0, 0, 1, 0); PrbPenFrame(&c, buf);
    CK(sends == 2 && lastSent.flags == 0 && lastSent.pressure == 0 && lastSent.x == 300 && lastSent.y == 400 && c.PenLift == 1);
    PrbPenFrame(&c, buf); PrbPenFrame(&c, buf); CK(sends == 2 && c.PenScrOff == 3);
    c.DispState = 2;                                                /* dimmed = display lit: reports allowed */
    PrbPenFrame(&c, buf); CK(sends == 3 && (lastSent.flags & PEN_F_TIP) && lastSent.x == 310);

    /* D2-2 M4, PenDock = 0 (statistics): Hall LOW = "on magnet" for statistics, frames counted in Pen_DockFr, reports ARE sent */
    memset(&c, 0, sizeof c); c.PenOn = 1; c.DispState = 1; c.Hall = (PUCHAR)tlmm; c.HallOk = 1; PrbPenStatsInit(&c); sends = 0;
    hall(1, 1); now_ = 10000; PrbHallTick(&c); CK(c.Dock.init && !c.Dock.docked && c.HallSamples == 1 && hallReads == 2);
    hall(0, 1); now_ += 10; PrbHallTick(&c); CK(!c.Dock.docked && c.Dock.edges == 1);        /* bounce: < 50 ms */
    now_ += 5; PrbHallTick(&c); CK(c.HallSamples == 2);                                      /* < 10 ms: no read */
    now_ += 50; PrbHallTick(&c); CK(c.Dock.docked && c.Dock.docks == 1 && c.Dock.stable == 2);
    frame(0x01, 17990, 100, 0, 0, 0, 1, 0); PrbPenFrame(&c, buf);
    CK(sends == 1 && c.PenDockFr == 1 && c.PenDockSup == 0);
    /* PenDock = 1: on magnet: one release, then silence; Pen_DockSup counts */
    c.DockMode = PEN_DOCK_LOW;
    PrbPenFrame(&c, buf); CK(sends == 2 && lastSent.flags == 0 && lastSent.x == 17990 && c.PenDockSup == 1);
    PrbPenFrame(&c, buf); PrbPenFrame(&c, buf); CK(sends == 2 && c.PenDockSup == 3 && c.PenDockFr == 4);
    /* Hall_Ok = 0 (pin is not a GPIO input): no filter even with PenDock = 1 */
    c.HallOk = 0; PrbPenFrame(&c, buf); CK(sends == 3 && (lastSent.flags & PEN_F_INRANGE) && c.PenDockFr == 4);
    c.HallOk = 1;
    /* taken off the magnet (both HIGH for 50 ms) -> reports again */
    hall(1, 1); now_ += 10; PrbHallTick(&c); now_ += 60; PrbHallTick(&c); CK(!c.Dock.docked && c.Dock.docks == 1);
    frame(0x01, 9000, 9000, 1000, 0, 0, 1, 0); PrbPenFrame(&c, buf); CK(sends == 4 && (lastSent.flags & PEN_F_TIP));
    /* pen in range, put on the magnet (PenDock 1): PrbHallTick releases by itself without waiting for a frame */
    hall(1, 0); now_ += 10; PrbHallTick(&c); now_ += 60; PrbHallTick(&c);
    CK(c.Dock.docked && sends == 5 && lastSent.flags == 0 && lastSent.x == 9000 && !c.Pen.active);
    /* PenDock = 2 (polarity HIGH): the same LOW bits = not on magnet */
    CK(PenDockLevel(1, PEN_DOCK_HIGH) == 1 && PenDockLevel(0, PEN_DOCK_HIGH) == 0 && PenDockLevel(3, PEN_DOCK_LOW) == 0 && PenDockLevel(2, PEN_DOCK_OBS) == 1);
    CK(PenDockModeFromReg(1) == PEN_DOCK_LOW && PenDockModeFromReg(2) == PEN_DOCK_HIGH && PenDockModeFromReg(3) == PEN_DOCK_OBS);
    /* Hall not mapped: no reads */
    memset(&c, 0, sizeof c); hallReads = 0; PrbHallTick(&c); CK(hallReads == 0 && !c.Dock.init);

    /* U1: PenHall = 0 (default): TLMM WEST is not mapped at all, no marker written */
    memset(&c, 0, sizeof c); c.PenOn = 1; regPend = 0; devSets = maps = 0;
    PrbHallStart(&c, 0); CK(maps == 0 && devSets == 0 && c.Hall == NULL);
    c.PenOn = 0; c.HallEn = 1; PrbHallStart(&c, 0); CK(maps == 0 && devSets == 0);           /* PenMode 0 */
    /* PenHall = 1: marker BEFORE mapping, read-only mapping, CFG with pull-up -> Hall_Ok 1; marker cleared after the first IN read */
    memset(&c, 0, sizeof c); c.PenWatch = 1; c.HallEn = 1; mapBeforePend = 0; maps = 0;
    tlmm[0] = 0x3; tlmm[0x2000 / 4] = 0x3 | (2u << 6);                                      /* GPIO, input, pull-up (+ drive) */
    PrbHallStart(&c, 0);
    CK(maps == 1 && !mapBeforePend && mapProt == (PAGE_READONLY | PAGE_NOCACHE) && mapPa == 0x0F188000ULL);
    CK(c.Hall != NULL && regPend == 1 && c.HallPend && c.HallOk == 1 && c.HallCfg1 == (0x3u | (2u << 6)));
    PrbHallStart(&c, 0); CK(maps == 1);                                                     /* already mapped: not a second time */
    hall(1, 1); now_ = 50000; PrbHallTick(&c); CK(regPend == 0 && !c.HallPend);
    devSets = 0; now_ += 20; PrbHallTick(&c); CK(devSets == 0);                              /* marker is cleared once */
    unmaps = 0; PrbHallStop(&c); CK(unmaps == 1 && c.Hall == NULL && devSets == 0);
    PrbHallStop(&c); CK(unmaps == 1);
    /* stop before the first IN read (no crash): marker is cleared too */
    memset(&c, 0, sizeof c); c.PenOn = 1; c.HallEn = 1; PrbHallStart(&c, 0); CK(regPend == 1);
    PrbHallStop(&c); CK(regPend == 0 && !c.HallPend);
    /* marker left from last time (crash during read) -> Hall_Skip 1, no mapping, until cleared manually */
    memset(&c, 0, sizeof c); c.PenOn = 1; c.HallEn = 1; regPend = 1; regSkip = 0; maps = 0;
    PrbHallStart(&c, 0); CK(maps == 0 && c.HallSkip == 1 && regSkip == 1 && c.Hall == NULL && regPend == 1);
    PrbHallStart(&c, 0); CK(maps == 0);
    /* mapping failed: marker cleared, nothing read */
    memset(&c, 0, sizeof c); c.PenOn = 1; c.HallEn = 1; regPend = 0; mapFail = 1;
    PrbHallStart(&c, 0); CK(c.Hall == NULL && regPend == 0 && !c.HallPend && c.HallOk == 0); mapFail = 0;
    /* U2: no pull-up (PULL 1:0 != 3) -> Hall_Ok 0: no filter */
    memset(&c, 0, sizeof c); c.PenOn = 1; c.HallEn = 1; regPend = 0; tlmm[0] = 0x1;            /* pull-down */
    PrbHallStart(&c, 0); CK(c.Hall != NULL && c.HallOk == 0); PrbHallStop(&c);
    tlmm[0] = 0x3;

    /* D2-2: rate and gap: 100 in-range frames 5 ms apart = 200/s, GapMax 5; out-of-range frames are not counted */
    memset(&c, 0, sizeof c); c.PenWatch = 1; PrbPenStatsInit(&c); now_ = 20000;
    { int k; for (k = 0; k < 300; k++) { now_ += 5; frame(0x01, 10, 10, 0, 0, 0, 1, 0); PrbPenFrame(&c, buf); } }
    CK(c.PenRate.hzMax == 200 && c.PenRate.hz == 200 && c.PenRate.gapMax == 5);
    now_ += 300; frame(0x01, 10, 10, 0, 0, 0, 1, 0); PrbPenFrame(&c, buf);   /* gap > 250 ms = new stroke, not counted in GapMax */
    CK(c.PenRate.gapMax == 5);
    now_ += 40; frame(0x01, 10, 10, 0, 0, 0, 0, 0); PrbPenFrame(&c, buf);    /* not in range */
    CK(c.PenRate.gapMax == 5 && c.PenData == 302);

    /* PenMode = 0 (both switches 0): PrbReportOnce does not call the function; checked in run.sh with grep */
    CK(PenModeFromReg(0) == PEN_MODE_OFF && PenModeFromReg(1) == PEN_MODE_HID && PenModeFromReg(2) == PEN_MODE_WATCH);
    CK(PenModeEffective(PEN_ENABLE_DEF, 1) == PEN_MODE_HID && PenModeEffective(0, 1) == PEN_MODE_OFF);   /* pen-sprint */
    CK(PenModeFromReg(3) == PEN_MODE_OFF && PenModeFromReg(0xFFFFFFFFu) == PEN_MODE_OFF && PenModeFromReg(0x101) == PEN_MODE_OFF);
    printf("frame %s: %d checks, %d failed\n", fails ? "FAIL" : "OK", checks, fails);
    return fails != 0;
}
