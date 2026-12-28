// SPDX-License-Identifier: MIT
/*
 * l3sim.c -- host test of 3.0.0.46: the real pipapep_l3.h with stand-ins for the kernel.
 * The hardware page is an array; the stand-in READ logs the offsets; the stand-ins have no write (WRITE_REGISTER_* in the module = a build error), and the content of the page
 * is compared after every tick. Run by l3mut.py, which turns the wide names of the header into char strings for these stand-ins.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef void VOID; typedef uint32_t ULONG; typedef int32_t LONG, NTSTATUS; typedef int64_t LONG64, LONGLONG; typedef unsigned char BOOLEAN;
typedef const char *PCWSTR; typedef void *WDFKEY; typedef const char *UNICODE_STRING; typedef union { LONGLONG QuadPart; } PHYSICAL_ADDRESS;
#define _In_
#define L(s) s
#define DECLARE_CONST_UNICODE_STRING(v, s) const UNICODE_STRING v = (s)
#define NT_SUCCESS(s) ((NTSTATUS)(s) >= 0)
#define REG_DWORD 4
#define PAGE_READONLY 2u
#define PAGE_READWRITE 4u
#define PAGE_NOCACHE 0x200u
#define EPSS_SRC0_L 15UL
#define EXCEPTION_EXECUTE_HANDLER 1
#define GetExceptionCode() 0xC0000005u
static int gThrow, gThrown;
#define __try if (gThrow == 0 || --gThrow != 0 || !(gThrown = 1))
#define __except(x) else if (x)
static LONG64 gNow, gDrvStart; static LONG gClean, gNoMmio;
static LONG64 KeQueryInterruptTime(void) { return gNow; }
enum { P_ON, P_KILL, P_PEND, NP };
static const char *const gPn[NP] = { "L3Read", "L3_AutoKill", "L3_Pend" };
static long gDisk[NP]; static int gBadType = -1, gPutErr, gPuts;
static int Px(const char *n) { int i; for (i = 0; i < NP; i++) if (strcmp(n, gPn[i]) == 0) return i;
    return -1; }
static ULONG gPage[1024], gCopy[1024], gRds, gMaps, gRoMaps, gOffs[1024]; static int gMapFail, gBareRd, gFail, gChecks;
#define CHECK(c, ...) do { gChecks++; if (!(c)) { gFail++; printf("FAIL %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)
static NTSTATUS WdfRegistryQueryULong(WDFKEY k, const UNICODE_STRING *n, ULONG *v) { int i = Px(*n); (void)k; if (i == gBadType) return (NTSTATUS)0xC0000024;
    if (i < 0 || gDisk[i] < 0) return (NTSTATUS)0xC0000034;
    *v = (ULONG)gDisk[i]; return 0; }
static NTSTATUS PepParamPut(PCWSTR n, ULONG t, const void *b, ULONG l) { int i = Px(n); CHECK(i == P_KILL || i == P_PEND, "writes %s", n); (void)t; (void)l; gPuts++; if (gPutErr) { gPutErr--; return (NTSTATUS)0xC0000001; } if (i >= 0) gDisk[i] = (long)*(const ULONG *)b;
    return 0; }
static void *MmMapIoSpaceEx(PHYSICAL_ADDRESS pa, size_t n, ULONG prot) { gMaps++; if (pa.QuadPart == 0x18590000 && n == 0x1000 && prot == (PAGE_READONLY | PAGE_NOCACHE)) gRoMaps++;
    if (gDisk[P_PEND] != 1) gBareRd++;
    return gMapFail ? NULL : (void *)gPage; }
static ULONG READ_REGISTER_ULONG(volatile ULONG *r) { size_t o = (size_t)(r - gPage); gRds++; CHECK(o < 1024, "offset"); if (gDisk[P_PEND] != 1 && gOffs[8] < 2) gBareRd++;
    if (o < 1024) { gOffs[o]++; return gPage[o]; } return 0; }
static ULONG gVn, gVal[8]; static const char *gVname[16]; static ULONG gBl, gBh[3][40]; static int gBn;
static void PutU(WDFKEY k, PCWSTR n, ULONG v) { (void)k; CHECK(strncmp(n, "L3_", 3) == 0 && Px(n) < 0, "journal %s", n); gVname[gVn & 15] = n; if (gVn < 8) gVal[gVn] = v;
    gVn++; }
static void PutB(WDFKEY k, PCWSTR n, const void *b, ULONG l) { (void)k; CHECK(strncmp(n, "L3_", 3) == 0 && l <= 160 && gBn < 3, "journal %s", n); gBl = l; if (gBn < 3) memcpy(gBh[gBn++], b, l); }
#include "pipapep_l3.h"

static void Boot(long on, long kill, long pend)
{
    gDisk[P_ON] = on; gDisk[P_KILL] = kill; gDisk[P_PEND] = pend; gBadType = -1; gPutErr = gPuts = gMapFail = gThrow = gThrown = 0; gClean = gNoMmio = 0; gDrvStart = 1000; gNow = 1000;
    gL3On = gL3KillPar = gL3PendPrev = gL3Pend = gL3Seh = gL3N = gL3Rows = gL3En = gL3Cur = gL3Req = gL3CurMax = gL3Odd = 0; gL3Why = L3_W_WAIT; gL3Map = NULL;
    memset(gL3Lut, 0, sizeof(gL3Lut)); memset(gL3CurS, 0, sizeof(gL3CurS)); memset(gL3ReqS, 0, sizeof(gL3ReqS)); memset(gOffs, 0, sizeof(gOffs)); gRds = gMaps = gRoMaps = 0; gBareRd = 0;
    L3ReadParameters(NULL);
}
static void Hw(void)                 /* rows: 300 MHz, then L 21..; the end is a repeat. The rest of the page is poison */
{
    unsigned i; for (i = 0; i < 1024; i++) gPage[i] = 0xDEAD0000u | i;
    gPage[0] = 1; gPage[8] = 0x0A1E0000u | 28; gPage[200] = 5; for (i = 0; i < 40; i++) gPage[64 + i] = i == 0 ? 0u : (1u << 30) | (4u << 16) | (i < 18 ? 16 + 3 * i : 16 + 3 * 17);
}
static void Tick(unsigned n) { while (n--) { memcpy(gCopy, gPage, sizeof(gPage)); gNow += 10000000; if (gL3On != 0) L3Tick();
    CHECK(memcmp(gCopy, gPage, sizeof(gPage)) == 0, "the page has changed"); } }
static void Log(void) { gVn = 0; gBn = 0; if (gL3On != 0) L3Flush(NULL); }
#define DEAD(w) do { ULONG m_ = gMaps, r_ = gRds; Tick(300); CHECK(gMaps == m_ && gRds == r_, w ": then nothing"); } while (0)

int main(void)
{
    static const long off[6] = { -1, 0, 2, 3, 0x101, 0x7FFFFFFF }; unsigned i, n;
    Hw();
    for (i = 0; i < 7; i++) {        /* off: no mapping, no reads, no log, no writes to the registry -- also when a marker was left */
        Boot(i < 6 ? off[i] : 1, i & 1 ? 1 : -1, i & 2 ? 1 : -1); if (i == 6) { gBadType = P_ON; gL3On = gL3KillPar = gL3PendPrev = 0; L3ReadParameters(NULL); }
        Tick(300); L3Tick(); Log(); L3Flush(NULL); CHECK(gL3On == 0 && gMaps == 0 && gRds == 0 && gVn == 0 && gBn == 0 && gPuts == 0, "off %u: maps %u reads %u", i, gMaps, gRds);
    }
    Boot(1, -1, -1); Tick(59); CHECK(gMaps == 0 && gPuts == 0, "on: nothing before 60 s"); Log(); CHECK(gVal[0] == L3_W_WAIT && gVn == 3, "waits"); Tick(1);
    CHECK(gMaps == 1 && gRoMaps == 1 && gL3Rows == 18 && gRds == 20 && gOffs[8] == 0 && gOffs[200] == 0 && gDisk[P_PEND] == 1 && gL3Why == L3_W_OK, "first pass: %u maps %u reads %u rows", gMaps, gRds, gL3Rows);
    Tick(2); CHECK(gDisk[P_PEND] == 1 && gL3N == 2, "the marker stays for two passes"); Tick(1); CHECK(gDisk[P_PEND] == 0 && gPuts == 2 && gL3N == 3, "then goes");
    gPage[8] = 67; gPage[200] = 17; Tick(5); gPage[8] = 23; Tick(4); gPage[8] = 0x0F0F0F11; gPage[200] = 18; Tick(3); gPage[200] = 0xFFFFFFFFu; Tick(1);
    CHECK(gMaps == 1 && gRds == 20 + 2 * 16 && gBareRd == 0 && gPuts == 2, "one mapping, two reads a second"); for (i = 0; i < 1024; i++) CHECK(gOffs[i] == (i == 0 ? 1u : i == 8 || i == 200 ? 16u : i >= 64 && i <= 82 ? 1u : 0u), "offset 0x%x read %u times", i * 4, gOffs[i]);
    Log(); CHECK(gVn == 6 && gBn == 3 && gBl == 72 && gVal[0] == L3_W_OK && gVal[1] == 16 && gVal[2] == 0x0F0F0F11 && gVal[3] == 0xFFFFFFFFu && gVal[4] == 67 && gVal[5] == 8, "journal: n %u max %u odd %u", gVal[1], gVal[4], gVal[5]);
    CHECK(gBh[1][4] == 3 && gBh[1][17] == 5 && gBh[2][5] == 3 && gBh[2][17] == 9 && gBh[0][1] == gPage[65], "rows: %u %u %u %u", gBh[1][4], gBh[1][17], gBh[2][5], gBh[2][17]);
    for (n = 0, i = 0; i < 18; i++) n += gBh[1][i];
    CHECK(n + gL3Odd == gL3N, "every second is counted once");
    gPage[8] = 15; Tick(1); CHECK(gL3CurS[0] == 1, "300 MHz row = L 15");
    n = gRds; gNoMmio = 2; Tick(50); CHECK(gRds == n, "asleep: no read"); gNoMmio = 0; gClean = 1; Tick(50); CHECK(gRds == n, "after D0Exit: no read"); gClean = 0; Tick(1); CHECK(gRds == n + 2 && gMaps == 1, "awake: goes on");
    Hw(); Boot(1, -1, -1); gNoMmio = 1; Tick(100); CHECK(gMaps == 0 && gPuts == 0, "asleep before the first pass");
    Boot(1, 1, -1); Tick(100); CHECK(gL3Why == L3_W_KILL && gPuts == 0, "killed"); DEAD("killed");
    Boot(1, -1, 1); Tick(1); CHECK(gDisk[P_KILL] == 1 && gDisk[P_PEND] == 0 && gL3Why == L3_W_KILL, "a crash before = AutoKill"); DEAD("crash");
    Boot(1, -1, 1); gPutErr = 3; Tick(2); CHECK(gDisk[P_PEND] == 1, "not on the disk yet"); Tick(9); CHECK(gDisk[P_KILL] == 1 && gDisk[P_PEND] == 0 && gMaps == 0 && gPuts == 5, "tries again (%d)", gPuts); DEAD("crash2");
    Boot(1, -1, -1); gPutErr = 5; Tick(64); CHECK(gMaps == 0 && gRds == 0 && gL3Why == L3_W_PEND, "no marker, no read"); Tick(5); CHECK(gMaps == 1 && gL3N > 0 && gBareRd == 0, "later with it");
    Boot(1, -1, -1); gMapFail = 1; Tick(62); CHECK(gL3Why == L3_W_MAP && gMaps == 1 && gRds == 0 && gDisk[P_PEND] == 0 && gDisk[P_KILL] < 0, "no mapping"); DEAD("map");
    gPage[0] = 0xFFFFFFFE; Boot(1, -1, -1); Tick(62); CHECK(gL3Why == L3_W_OFF && gRds == 1 && gDisk[P_PEND] == 0, "block is off: one read"); DEAD("off"); Log(); CHECK(gVal[2] == 0xFFFFFFFE, "off: the word is in the journal"); Hw();
    for (i = 64; i < 104; i++) gPage[i] = 0;
    Boot(1, -1, -1); Tick(62); CHECK(gL3Why == L3_W_TABLE && gRds == 3 && gL3Rows == 0 && gDisk[P_PEND] == 0, "empty table"); DEAD("table");
    for (i = 64; i < 104; i++) gPage[i] = (1u << 30) | i;
    Boot(1, -1, -1); Tick(62); CHECK(gL3Why == L3_W_TABLE && gRds == 41, "a table without an end"); DEAD("table2"); Hw();
    for (i = 1; i <= 24; i++) { Boot(1, -1, -1); gThrow = (int)i; Tick(80); CHECK(gThrown && gL3Why == L3_W_ERR && gDisk[P_KILL] == 1 && gDisk[P_PEND] == 0 && gRds == i - 1, "exception at read %u: why %u reads %u", i, gL3Why, gRds); DEAD("exception"); }
    printf("l3sim: %d checks, %d failed\n", gChecks, gFail); return gFail ? 1 : 0;
}
