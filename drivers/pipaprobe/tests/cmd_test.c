// SPDX-License-Identifier: MIT
/* cmd_test.c - host test of PrbPenArm / PrbPenDisarm / PrbPenCmdStep: run.sh cuts the function text out of probe.c, SPI is a stub. */
#include <stdio.h>
#include <string.h>
typedef unsigned char UCHAR; typedef unsigned int ULONG; typedef int NTSTATUS; typedef unsigned char BOOLEAN;
#define VOID void
#define TRUE 1
#define FALSE 0
#define _Inout_
#define _In_
#define NT_SUCCESS(s) ((s) >= 0)
#define NT_EVENT_BUF 0x125800UL
#define NVT_EVB_HOST_CMD 0x50
#define RST_STATE_REK 0xA1
#define RST_STATE_MAX 0xAF
#define HB_EV_PEN 0x200UL
typedef struct { int x; } PRB_SPI;
typedef struct { PRB_SPI Spi; BOOLEAN PenOn, PenAckWait; ULONG PenDue, PenTry, PenArmT0, PenArmWhy, PenArms, PenCmdCnt, PenCmdAck,
    PenCmdFail, PenCmdSpi, PenCmdSkip, PenCmdMs, PenCmdRst, PenCmdLast, PenCmdTries; } PRB_CTX;

static ULONG now_, rst_, writes, reads, pageFail, wrFail, rdFail, kicks; static UCHAR host_; static int ackAfter; static UCHAR w0, w1;
static ULONG MsNow(void) { return now_; }
static void PrbHbKick(PRB_CTX *c, ULONG e) { (void)c; (void)e; kicks++; }
static ULONG FwReadRst(PRB_SPI *s) { (void)s; return rst_; }
static NTSTATUS NvtSetPage(PRB_SPI *s, ULONG a) { (void)s; (void)a; if (pageFail) { pageFail--; return -1; } return 0; }
static NTSTATUS NvtWrRaw(PRB_SPI *s, ULONG a, const UCHAR *d, ULONG n)
{ (void)s; if (a != 0x125850UL || n != 2) return -2; if (wrFail) { wrFail--; return -1; } writes++; w0 = d[0]; w1 = d[1];
  host_ = (ackAfter >= 0 && (int)writes > ackAfter) ? 0 : d[0]; return 0; }
static NTSTATUS NvtReadBytes(PRB_SPI *s, ULONG a, UCHAR *o, ULONG n)
{ (void)s; (void)a; (void)n; reads++; if (rdFail) { rdFail--; return -1; } *o = host_; return 0; }
#include "pen_cmd.inc"

static int fails, checks;
#define CK(x) do { checks++; if (!(x)) { fails++; printf("FAIL line %d: %s\n", __LINE__, #x); } } while (0)
static PRB_CTX c;
static void reset(int ack) { memset(&c, 0, sizeof c); c.PenOn = 1; now_ = 1000; rst_ = 0xA3; writes = reads = pageFail = wrFail = rdFail = kicks = 0; host_ = 0; ackAfter = ack; w0 = w1 = 0; }
/* run the thread loop for ms milliseconds; returns the time the command was closed (PenDue == 0), or 0 */
static ULONG run(ULONG ms) { ULONG e = now_ + ms, t = 0; for (; now_ < e; now_++) { if (c.PenDue && (int)(now_ - c.PenDue) >= 0) PrbPenCmdStep(&c, now_); if (!c.PenDue && !t) t = now_; } return t; }

int main(void)
{
    reset(0); PrbPenArm(&c, PEN_WHY_START); CK(c.PenDue == 1040); run(39); CK(writes == 0); CK(run(200));       /* success on 1st try */
    CK(writes == 1 && w0 == 0x7B && w1 == 1 && c.PenCmdAck == 1 && c.PenCmdSpi == 0 && c.PenCmdFail == 0 && c.PenCmdTries == 1);
    reset(2); PrbPenArm(&c, 1); CK(run(400)); CK(writes == 3 && c.PenCmdAck == 1 && c.PenCmdTries == 3);           /* ack on 3rd try */
    reset(-1); PrbPenArm(&c, 1); CK(run(1000)); CK(writes == 5 && c.PenCmdFail == 1 && c.PenCmdAck == 0);          /* no ack */
    reset(0); wrFail = 1000; PrbPenArm(&c, 1); CK(run(1000));                                                      /* M1: write always fails */
    CK(writes == 0 && c.PenCmdCnt == 5 && c.PenCmdSpi == 5 && c.PenCmdFail == 1 && c.PenCmdAck == 0 && reads == 0);
    reset(0); pageFail = 1000; PrbPenArm(&c, 1); CK(run(1000)); CK(c.PenCmdSpi == 5 && c.PenCmdAck == 0 && c.PenCmdFail == 1);
    reset(0); wrFail = 2; PrbPenArm(&c, 1); CK(run(400)); CK(writes == 1 && c.PenCmdSpi == 2 && c.PenCmdAck == 1 && c.PenCmdTries == 3);
    reset(0); rdFail = 1000; PrbPenArm(&c, 1); CK(run(1000)); CK(writes == 5 && c.PenCmdFail == 1 && c.PenCmdAck == 0);  /* ack cannot be read */
    reset(0); rst_ = 0xFE; PrbPenArm(&c, 1); CK(run(7000)); CK(writes == 0 && c.PenCmdSkip == 1);                  /* FW not running */
    reset(0); rst_ = 0xA0; PrbPenArm(&c, 1); run(900); rst_ = 0xA3; CK(run(400)); CK(writes == 1 && c.PenCmdAck == 1);
    reset(0); PrbPenArm(&c, 1); PrbPenDisarm(&c); run(500); CK(writes == 0 && c.PenDue == 0);                      /* M3: cancelled */
    reset(0); c.PenOn = 0; PrbPenArm(&c, 1); run(500); CK(c.PenDue == 0 && c.PenArms == 0 && writes == 0);         /* disabled: no SPI */
    printf("cmd %s: %d checks, %d failed\n", fails ? "FAIL" : "OK", checks, fails);
    return fails != 0;
}
