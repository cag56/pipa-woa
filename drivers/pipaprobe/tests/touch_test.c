// SPDX-License-Identifier: MIT
/* touch_test.c - host test of the touch part of 1.0.0.54. run.sh cuts the real PrbReportOnce, PrbWdLiftAll, PrbWdResetTouch and PrbIdleWait
 * out of probe.c (1.0.0.53 has no PrbIdleWait: two old lines of the loop stand in for it). Red on 1.0.0.53. */
#include <stdio.h>
#include <string.h>
typedef unsigned char UCHAR; typedef unsigned short USHORT; typedef short SHORT; typedef unsigned int ULONG; typedef int LONG;
typedef unsigned char BOOLEAN; typedef unsigned char *PUCHAR; typedef void *PVOID; typedef long long LONGLONG; typedef int NTSTATUS;
typedef struct { LONGLONG QuadPart; } LARGE_INTEGER; typedef int KEVENT;
#define VOID void
#define TRUE 1
#define FALSE 0
#define _Inout_
#define _In_
#define NT_SUCCESS(s) ((s) >= 0)
#define RtlZeroMemory(p, n) memset((p), 0, (n))
#define RtlCopyMemory(d, s, n) memcpy((d), (s), (n))
static size_t RtlCompareMemory(const void *a, const void *b, size_t n)
{ size_t i = 0; while (i < n && ((const UCHAR *)a)[i] == ((const UCHAR *)b)[i]) i++;
  return i; }
#define READ_REGISTER_ULONG(p) (*(p))
#define WRITE_REGISTER_ULONG(p, v) (*(p) = (v))
#define NT_EVENT_BUF 0x125800UL
#define SER_MIN_BAD 10
enum { EV_WDT_BAD = 1, EV_FIRST_FR, HB_EV_FIRST_FR };
#define Executive 0
#define KernelMode 0
#define WaitAny 1
#include "touch_h.inc"       /* touch.h, if present */
#include "touch_rpt.inc"     /* RID_FINGER, report structures */
typedef struct { ULONG Se; } PRB_SPI;
typedef struct { PRB_SPI Spi; BOOLEAN PenOn, PenWatch, LiftPending, WdEsd, TmrHeld;
    UCHAR PrevBuf[48]; ULONG FrameCnt, LastFrMs, Raw0, Raw1, IrqFd, WdEsdMs, WdFdCnt, FePolls, FeFirstMs, BadRun, SerStartMs, SerPreGoodMs, LastGoodMs,
    SerLogged, BadReads, WdtFirstBadMs, WdtPreGoodMs, GoodReads, FirstFrFlashMs, FirstFrDispMs, RdErr, PollCnt, PrevMask, LiftCnt, LiftDrop, TouchCnt, LastTouchMs;
    LONG FrArmFlash, FrArmDisp, LastX, LastY, PrevDown, Stop; USHORT PrevXs[10], PrevYs[10]; PUCHAR G39; ULONG G39Prev;
    ULONG PalmOn, PalmMask, PalmCnt, WMax, OffPollMs, OffWaits; volatile LONG DispState; KEVENT StopEvt, DispEvt; } PRB_CTX;

static double ms_; static ULONG wakes, multi; static LONG res_;          /* simulated time, wakeups, holds of the 1 ms timer */
static unsigned long long KeQueryInterruptTime(void) { return (unsigned long long)(ms_ * 10000); }
static ULONG MsNow(void) { return (ULONG)ms_; }
static ULONG ExSetTimerResolution(ULONG t, BOOLEAN set) { (void)t; res_ += set ? 1 : -1; return 0; }
static NTSTATUS KeWaitForSingleObject(void *o, int a, int m, int al, LARGE_INTEGER *d) { (void)o; (void)a; (void)m; (void)al; wakes++; ms_ += (double)-d->QuadPart / 10000; return 0; }
static NTSTATUS KeWaitForMultipleObjects(ULONG n, PVOID *o, int w, int a, int m, int al, LARGE_INTEGER *d, void *b)
{ (void)w; (void)a; (void)m; (void)al; (void)b; multi += (n != 2 || o[0] == o[1]) ? 1000000 : 1; wakes++; ms_ += (double)-d->QuadPart / 10000; return 0; }
static LONG InterlockedExchange(LONG *p, LONG v) { LONG o = *p; *p = v; return o; }
static void SleepMs(ULONG m) { ms_ += m; }
static void PrbEv(PRB_CTX *c, ULONG a, ULONG b, ULONG d) { (void)c; (void)a; (void)b; (void)d; }
static void PrbHbKick(PRB_CTX *c, ULONG a) { (void)c; (void)a; }
static void PrbPenFrame(PRB_CTX *c, const UCHAR *b) { (void)c; (void)b; }
static void PrbPenDisarm(PRB_CTX *c) { (void)c; }
static void PrbPenLift(PRB_CTX *c) { (void)c; }
static UCHAR chip[80]; static int spiBad, noRead; static HID_TOUCH_RPT got; static ULONG sent;
static NTSTATUS SpiReadLong(PRB_SPI *s, unsigned long a, UCHAR *o, ULONG n) { (void)s; (void)a; memcpy(o, chip, n); return spiBad ? -1 : 0; }
static BOOLEAN PrbCompleteRead(PRB_CTX *c, HID_TOUCH_RPT *r) { (void)c;
  if (noRead) return FALSE;
  got = *r; sent++; return TRUE; }
#include "touch_code.inc"

static int fails, checks;
#define CK(x) do { checks++; if (!(x)) { fails++; printf("FAIL line %d: %s\n", __LINE__, #x); } } while (0)
static void none(void) { memset(chip, 0xFF, sizeof chip); }
static void put(int slot, int id, int x, int y, int w)
{ UCHAR *p = chip + 6 * slot; p[0] = (UCHAR)(id << 3 | 2); p[1] = (UCHAR)(x >> 8); p[2] = (UCHAR)x; p[3] = (UCHAR)(y >> 8); p[4] = (UCHAR)y; p[5] = (UCHAR)w; }

int main(void)
{
    PRB_CTX c; int i;
    /* --- palm --- */
    memset(&c, 0, sizeof c); c.PalmOn = 1;
    none(); put(0, 1, 100, 200, 30); PrbReportOnce(&c);
    CK(got.contactCount == 1 && got.c[0].flags == 0x07 && got.c[0].contactId == 0 && got.c[0].x == 100 && got.c[0].y == 200);
    put(1, 2, 5000, 6000, 255); PrbReportOnce(&c);
    CK(got.contactCount == 2 && got.c[0].flags == 0x07);
    CK(got.c[1].flags == 0x03 && got.c[1].contactId == 1);                /* palm: touch present, no confidence */
    put(1, 2, 5000, 6000, 40); PrbReportOnce(&c);
    CK(got.c[1].flags == 0x03);                                          /* a palm stays a palm although the width shrank */
    put(1, 2, 5000, 6000, 255); PrbReportOnce(&c);
    CK(c.PalmCnt == 1 && c.WMax == 30);                                  /* one contact counts once; width of fingers only, never 255 */
    none(); put(0, 1, 100, 200, 30); noRead = 1; PrbReportOnce(&c); noRead = 0;
    CK(c.LiftPending && c.LiftDrop == 1);
    PrbReportOnce(&c);
    CK(got.contactCount == 2 && got.c[1].flags == 0x00 && got.c[1].contactId == 1);   /* the release is repeated, also without confidence */
    put(1, 2, 300, 400, 20); PrbReportOnce(&c);
    CK(got.c[1].flags == 0x07 && got.c[1].x == 300);                     /* the same number after the release is a finger again */
    put(1, 2, 300, 400, 255); PrbReportOnce(&c); CK(PrbWdLiftAll(&c));
    CK(got.contactCount == 2 && got.c[0].flags == 0x04 && got.c[1].flags == 0x00 && c.PrevMask == 0);
    put(1, 2, 300, 400, 20); PrbReportOnce(&c); CK(got.c[1].flags == 0x07);
    put(1, 2, 300, 400, 255); PrbReportOnce(&c); PrbWdResetTouch(&c); put(1, 2, 300, 400, 20); PrbReportOnce(&c); CK(got.c[1].flags == 0x07);
    put(1, 2, 300, 400, 255); PrbReportOnce(&c); spiBad = 1; i = (int)sent; PrbReportOnce(&c); spiBad = 0; CK((int)sent == i && c.RdErr == 1);
    /* PalmReject 0 = exactly 1.0.0.53, but the counter runs */
    memset(&c, 0, sizeof c); none(); put(0, 3, 1, 2, 255); PrbReportOnce(&c); CK(got.c[0].flags == 0x07 && got.c[0].contactId == 2 && c.PalmCnt == 1);
    none(); PrbReportOnce(&c); CK(got.contactCount == 1 && got.c[0].flags == 0x04 && c.PalmMask == 0);
    /* ten contacts, all palms */
    memset(&c, 0, sizeof c); c.PalmOn = 1; none(); for (i = 0; i < 10; i++) put(i, i + 1, i, i, 255);
    PrbReportOnce(&c); CK(got.contactCount == 10 && c.PalmCnt == 10); for (i = 0; i < 10; i++) CK(got.c[i].flags == 0x03);
    none(); PrbReportOnce(&c); CK(got.contactCount == 10); for (i = 0; i < 10; i++) CK(got.c[i].flags == 0x00);

    /* --- polling: 60 s with the display off --- */
    memset(&c, 0, sizeof c); c.OffPollMs = 50; c.DispState = 1; res_ = 1; c.TmrHeld = TRUE;
    ms_ = 0; wakes = 0; while (ms_ < 1000) PrbIdleWait(&c, TRUE);
    CK(wakes == 1000 && res_ == 1 && c.OffWaits == 0);                   /* display on: 1 ms, as before */
    c.DispState = 0; ms_ = 0; wakes = 0; while (ms_ < 60000) PrbIdleWait(&c, TRUE);
    printf("display off 60 s: %u wakeups, 1 ms timer held: %d\n", wakes, res_);
    CK(wakes <= 60 * 20); CK(res_ == 0 && !c.TmrHeld); CK(multi == wakes);   /* 20 times a second, timer released, DispEvt interrupts */
    c.DispState = 1; ms_ = 0; wakes = 0; while (ms_ < 100) PrbIdleWait(&c, TRUE);
    CK(wakes == 100 && res_ == 1 && c.TmrHeld);                          /* display on again: 1 ms */
    c.DispState = 2; PrbIdleWait(&c, TRUE); CK(res_ == 1);               /* dimmed = on */
    c.DispState = -1; ms_ = 0; PrbIdleWait(&c, TRUE); CK(ms_ == 1);      /* state unknown = as before */
    c.DispState = 0; c.OffPollMs = 0; ms_ = 0; PrbIdleWait(&c, TRUE); CK(ms_ == 1 && res_ == 1);   /* the switch */
    c.OffPollMs = 50; c.TmrHeld = FALSE; res_ = 0; ms_ = 0; PrbIdleWait(&c, FALSE); CK(ms_ == 10 && res_ == 0);   /* no GPIO39: 10 ms */
#ifdef PIPA_TOUCH_H
    CK(TchOffPoll(0) == 0 && TchOffPoll(1) == 10 && TchOffPoll(50) == 50 && TchOffPoll(200) == 200 && TchOffPoll(0xFFFFFFFFU) == 200);
#endif
    printf("touch_test: %d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
