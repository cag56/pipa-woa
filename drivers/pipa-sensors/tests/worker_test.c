/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* worker_test.c -- real code of pipa-sensors on a virtual clock (tests/run.sh cuts it out): how often the worker wakes, what goes to
 * Windows for bright light, what the log says with RotateEnable=0. Red on 1.0.3.1. */
#include <setjmp.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
typedef unsigned char u8, UCHAR, BOOLEAN; typedef unsigned short u16; typedef unsigned int u32, ULONG; typedef unsigned long long u64;
typedef short s16; typedef int s32, NTSTATUS, LONG; typedef long long s64; typedef void *PVOID; typedef void *VHFHANDLE; typedef void *WDFSPINLOCK;
typedef unsigned char *PUCHAR;
typedef struct { PUCHAR reportBuffer; ULONG reportBufferLen; UCHAR reportId; } HID_XFER_PACKET;
#define VOID void
#define TRUE 1
#define FALSE 0
#define STATUS_SUCCESS 0
#define UNREFERENCED_PARAMETER(x) (void)(x)
#define RtlZeroMemory(p, n) memset((p), 0, (n))
#define QRTR_TYPE_DATA 1u
#define LOCAL_SNS_PORT 60u
#define ELISH_SNS_DEBUG_LOG 0
#include "pipa_sns_switch.h"

static u32 ms_, end_, sleeps, late; static jmp_buf out; static char log_[200000]; static size_t logn;
static volatile BOOLEAN g_StopThread;
static u32 g_StartDelayMs = 5000, g_OffPollMs; static volatile LONG g_Display = -1;
ULONG g_PipaAxisFlags, g_PipaRotate;
static u32 offAt = 0xFFFFFFFFu, maxGap, lastPump, pumps;
static void elish_log(const char *f, ...) { va_list a; va_start(a, f); logn += (size_t)vsnprintf(log_ + logn, sizeof log_ - logn, f, a); va_end(a); }
static void elish_sleep_ms(u32 m)
{
    ms_ += m; sleeps++;
    g_Display = ms_ >= offAt ? 0 : 1;
    if (ms_ >= end_) g_StopThread = TRUE;
}
static void PsTerminateSystemThread(int s) { (void)s; longjmp(out, 1); }
static int pipa_audio_gate_wait(void) { return 1; }
static BOOLEAN pipa_sensors_smmu_route(void) { return TRUE; }
static void elish_sns_init(void) {}
static void elish_sns_on_qrtr(void) {}
static void elish_fastrpc_on_rx(void) {}
static void elish_slpi_set_qrtr_rx(void (*f)(void)) { (void)f; }
static void elish_slpi_set_fastrpc_rx(void (*f)(void)) { (void)f; }
static BOOLEAN elish_slpi_start(void) { return TRUE; }
static void elish_sns_publish_tftp(void) {}
static void elish_slpi_pump(void) { u32 g = ms_ - lastPump; pumps++; if (g > maxGap) maxGap = g; lastPump = ms_; }
static void elish_fastrpc_try_start(void) {}
static void elish_fastrpc_log_stats(void) {}
static BOOLEAN elish_qrtr_send(u32 t, u32 s, u32 n, u32 p, const void *b, u32 l) { (void)t; (void)s; (void)n; (void)p; (void)b; (void)l; return TRUE; }
static u32 g_sns_node = 9, g_sns_port = 12, g_sns_ticks, queries; static BOOLEAN g_sns_queried;
static struct { const char *name; BOOLEAN has_suid; } g_sns[] = { { "", 0 }, { "mag", 0 } };
#define NUM_SNS 2u
static void sns_query_suid(const char *n) { (void)n; queries++; late = ms_; }
#include "tick.inc"
#include "worker.inc"

static void WdfSpinLockAcquire(void *l) { (void)l; }
static void WdfSpinLockRelease(void *l) { (void)l; }
static u8 rep[7][32]; static u32 nrep[7];
static NTSTATUS VhfReadReportSubmit(void *h, HID_XFER_PACKET *p) { (void)h; memcpy(rep[p->reportId], p->reportBuffer, p->reportBufferLen); nrep[p->reportId]++; return 0; }
#include "hid.inc"

static int fails, checks;
#define CK(x) do { checks++; if (!(x)) { fails++; printf("FAIL line %d: %s\n", __LINE__, #x); } } while (0)
static void run(u32 off, u32 end, u32 offPoll)
{
    ms_ = 0; end_ = end; offAt = off; g_OffPollMs = offPoll; g_StopThread = FALSE; g_sns_ticks = 0; g_sns_queried = FALSE;
    queries = 0; maxGap = 0; lastPump = 0; pumps = 0; late = 0; g_Display = -1;
    if (!setjmp(out)) SensorWorkerThread(NULL);
}
static u32 lux(void) { u32 v; memcpy(&v, rep[4] + 3, 4); return v; }

int main(void)
{
    u32 a, q, l;
    run(0xFFFFFFFFu, 300000, 100); a = pumps; q = queries; l = late;
    CK(maxGap <= 5000);                                      /* the start delay is the only long gap */
    run(100000, 160000, 100); a = pumps;                      /* sixty seconds on ... */
    run(100000, 220000, 100); a = pumps - a;                  /* ... and sixty more with the display off */
    printf("display off 60 s: %u wakeups\n", a);
    CK(a <= 610); CK(a >= 590);
    run(0, 300000, 100); CK(queries == q && late >= l && late <= l + 200);     /* display off from the start: the search is not slower */
    run(100000, 160000, 0); a = pumps; run(100000, 220000, 0); CK(pumps - a == 6000);   /* switch 0 = 1.0.3.1 */

    g_Vhf = (void *)1; g_HidLock = (void *)1;
    elish_hid_submit_sensor(4, 250000, 0, 0); CK(lux() == 250);
    elish_hid_submit_sensor(4, 999, 0, 0); CK(lux() == 0);
    elish_hid_submit_sensor(4, -5, 0, 0); CK(lux() == 0);
    elish_hid_submit_sensor(4, 131071000, 0, 0); CK(lux() == 131071);
    elish_hid_submit_sensor(4, 200000000, 0, 0); CK(lux() == 131071);      /* bright sun: inside the descriptor (0x1FFFF) */
    elish_hid_submit_sensor(4, 999999999, 0, 0); CK(lux() == 131071);
    logn = 0; log_[0] = 0; g_PipaRotate = 0; elish_hid_submit_sensor(1, -425, -199, 10265);
    CK(nrep[1] == 0 && !strstr(log_, "first submit kind=1"));               /* the log does not name a report that never went out */
    g_PipaRotate = 1; elish_hid_submit_sensor(1, 0, 9807, 0); CK(nrep[1] == 1);
    { s16 v[3]; memcpy(v, rep[1] + 3, 6); CK(v[0] == 0 && v[1] == -1000 && v[2] == 0); }   /* standing upright: y = -1000 mG, as Windows wants */
#ifdef PIPA_SNS_POLL_MS
    CK(pipa_sns_off_poll(PIPA_SNS_REG_MISSING) == 0 && pipa_sns_off_poll(0) == 0 && pipa_sns_off_poll(3) == 10 && pipa_sns_off_poll(100) == 100 && pipa_sns_off_poll(5000) == 200);
    CK(pipa_sns_pump_ms(0, 1, 100) == 100 && pipa_sns_pump_ms(0, 0, 100) == 10 && pipa_sns_pump_ms(1, 1, 100) == 10 && pipa_sns_pump_ms(2, 1, 100) == 10
       && pipa_sns_pump_ms(-1, 1, 100) == 10 && pipa_sns_pump_ms(0, 1, 0) == 10);
#endif
    printf("worker_test: %d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
