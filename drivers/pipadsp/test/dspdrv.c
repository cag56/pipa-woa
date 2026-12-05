/*
 * dspdrv.c -- host test of the pipadsp boot sequence (../pipadsp_run.h -- the SAME file as in the driver) with a HAL model:
 * a registry that survives a "boot", firmware files, a RAM map, MMIO with a log of every mapping/read, faults
 * (flush, map, SEH, RAM). Checks the gates, Pend/auto-kill, "one MMIO bit per boot", the address allow-list and that the
 * SMEM partitions of other hosts are not mapped. Mode 2 (-DDSP_SMC_PROBE=1): a TZ model behind the DspHalSmc HAL (EBUSY, INTERRUPTED with
 * session x6, unavailable calls, a slow TZ, a "crash" in the middle of an SMC via longjmp), an independent copy of the allow-list, a check of
 * Pend/DspSmcProbe on disk BEFORE every SMC, the lock (not nested, released for the sleep), PASSIVE/pinning.
 *   cc -std=gnu99 -O1 -g -Wall -Wextra -Wno-unused-function -fsanitize=address,undefined -o /tmp/dspdrv pipadsp/test/dspdrv.c
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <setjmp.h>

#include "../dspcore.h"

static int gFail, gChecks;
#define CHECK(c, ...) do { gChecks++; if (!(c)) { gFail++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

/* ---- world ---- */
static struct { wchar_t n[40]; unsigned v; int durable; } gReg[256];
static unsigned gRegN;
static int gFlushFail, gMapFail, gRamHit, gRamNone, gSehAt, gFileMissing, gOtherWho, gRdCrashAt, gFlushFailAt, gFlushN;
static int gMaps, gUnmaps, gRd, gRamQ, gFiles, gPendAtMap, gBadMap, gForeignMap, gLive;
static unsigned long long gMapPa[64]; static unsigned gMapLen[64];
static unsigned char *gSmem;                       /* model of 0x80900000 */
static jmp_buf gCrash;
static unsigned gTcsr = 0, gId0 = 87, gSmr[128];

static unsigned *RegF(const wchar_t *n, int add)
{
    unsigned i;
    for (i = 0; i < gRegN; i++) if (wcscmp(gReg[i].n, n) == 0) return &gReg[i].v;
    if (!add) return NULL;
    wcscpy(gReg[gRegN].n, n);
    return &gReg[gRegN++].v;
}
static unsigned RegG(const wchar_t *n) { unsigned *p = RegF(n, 0); return p ? *p : 0xDEADu; }
static void Boot(void)                              /* reboot: only the durable values and the INF parameters remain */
{
    unsigned i, j = 0;
    for (i = 0; i < gRegN; i++) if (gReg[i].durable) gReg[j++] = gReg[i];
    gRegN = j;
    gMaps = gUnmaps = gRd = gRamQ = gFiles = gPendAtMap = gBadMap = gForeignMap = gLive = 0;
}
static void Param(const wchar_t *n, unsigned v) { *RegF(n, 1) = v; gReg[gRegN - 1].durable = 1; { unsigned i; for (i = 0; i < gRegN; i++) if (!wcscmp(gReg[i].n, n)) gReg[i].durable = 1; } }

static int DspHalGet(const wchar_t *n, unsigned *v) { unsigned *p = RegF(n, 0); if (!p) return -1; *v = *p; return 0; }
static void DspHalPut(const wchar_t *n, unsigned v) { unsigned *p = RegF(n, 1); *p = v; }
static int DspHalPutDurable(const wchar_t *n, unsigned v)
{
    unsigned i;
    gFlushN++;
    if (gFlushFail || (gFlushFailAt && gFlushN == gFlushFailAt)) return -1;
    *RegF(n, 1) = v;
    for (i = 0; i < gRegN; i++) if (!wcscmp(gReg[i].n, n)) gReg[i].durable = 1;
    return 0;
}
static int DspHalOtherRisky(unsigned *who) { *who = (unsigned)gOtherWho; return gOtherWho != 0; }

static unsigned char gFw[2][0x6000];
static int DspHalReadHead(unsigned ss, unsigned char *buf, unsigned max, unsigned *got, unsigned long long *fsz)
{
    gFiles++;
    if (gFileMissing || ss > 1) return -1;
    *got = max < sizeof(gFw[ss]) ? max : sizeof(gFw[ss]);
    memcpy(buf, gFw[ss], *got);
    *fsz = 0x2000000;
    return 0;
}
static int DspHalRamHit(unsigned long long pa, unsigned long long len)
{
    gRamQ++;
    if (gRamNone) return -1;
    return gRamHit && DspOverlap(pa, len, 0x80000000ULL, 0x40000000ULL);
}
static void *DspHalMap(unsigned long long pa, unsigned len)
{
    unsigned long long smem0 = DSP_PA_SMEM;
    gMaps++;
    if (gMaps <= 64) { gMapPa[gMaps - 1] = pa; gMapLen[gMaps - 1] = len; }
    if (RegG(L"Dsp_Pend") != 1) gPendAtMap++;                   /* Pend must be on disk BEFORE the mapping */
    if (!DspPaAllowed(pa, len)) gBadMap++;
    if (pa >= smem0 + 0x50000 && pa < smem0 + 0x60000) gForeignMap++;   /* a foreign partition (1,2) of the model */
    if (gMapFail) return NULL;
    gLive++;
    return (void *)(unsigned long)pa;               /* "VA" = PA: the HAL parses it itself */
}
static void DspHalUnmap(void *va, unsigned len) { (void)va; (void)len; gUnmaps++; gLive--; }
static int DspHalRd32(const void *va, unsigned off, unsigned *v)
{
    unsigned long long pa = (unsigned long)va + off;
    gRd++;
    if (gSehAt && gRd == gSehAt) return -1;
    if (gRdCrashAt && gRd == gRdCrashAt) longjmp(gCrash, 1);   /* a "reset" in the middle of an MMIO read */
    if (pa >= DSP_PA_SMEM && pa + 4 <= DSP_PA_SMEM + DSP_SMEM_SIZE) { memcpy(v, gSmem + (pa - DSP_PA_SMEM), 4); return 0; }
    if (pa == DSP_PA_TCSR_LOCK3) { *v = gTcsr; return 0; }
    if (pa == DSP_PA_SMMU_GR0 + DSP_SMMU_ID0) { *v = gId0; return 0; }
    if (pa >= DSP_PA_SMMU_GR0 + 0x800 && pa < DSP_PA_SMMU_GR0 + 0xA00) { *v = gSmr[(pa - DSP_PA_SMMU_GR0 - 0x800) / 4]; return 0; }
    gBadMap += 100;                                  /* anything else -- a forbidden read */
    return -1;
}

/* ---- TZ model and SCM HAL (mode 2) ---- */
static int gIrqlBad, gPinned, gBegins, gEnds, gLock, gLockBad, gSleepLocked, gSmcN, gSmcBad, gAsmRefused, gCrashAt;
static int gTzSelfX1 = 1, gTzBusyN, gTzIntN, gTzBusyAll, gTzIntAll, gTzMsPer, gTzNoAvSup, gTzSupX1 = 1, gTzErrAt, gTzWaitq;
static unsigned gAvailMask = 0x3F;                 /* bit q = IS_CALL_AVAIL answers 1 for tuple q */
static unsigned gNow, gSleeps;
static unsigned long long gLastIn[8], gSess;
static int gInChain;
static unsigned long long gSeenFn[64][3];
static const unsigned long long kWl[8][3] = {     /* an INDEPENDENT copy of the allow-list (not from dspcore.h) */
    { 0x42000601ULL, 1, 0x02000601ULL }, { 0x42000601ULL, 1, 0x02000207ULL }, { 0x42000601ULL, 1, 0x02000201ULL },
    { 0x42000601ULL, 1, 0x02000202ULL }, { 0x42000601ULL, 1, 0x02000205ULL }, { 0x42000601ULL, 1, 0x02000C16ULL },
    { 0x42000207ULL, 1, 1 }, { 0x42000207ULL, 1, 12 },
};
static void ScmFresh(void)
{
    gIrqlBad = gPinned = gBegins = gEnds = gLock = gLockBad = gSleepLocked = gSmcN = gSmcBad = gAsmRefused = gCrashAt = 0;
    gTzSelfX1 = 1; gTzBusyN = gTzIntN = gTzBusyAll = gTzIntAll = gTzMsPer = gTzNoAvSup = gTzErrAt = gTzWaitq = 0; gTzSupX1 = 1;
    gAvailMask = 0x3F; gNow = 1000; gSleeps = 0; gSess = 0; gInChain = 0;
    memset(gSeenFn, 0, sizeof(gSeenFn));
}
static int DspHalScmBegin(void) { gBegins++; if (gIrqlBad) return -1; gPinned = 1; return 0; }
static void DspHalScmEnd(void) { gEnds++; gPinned = 0; }
static void DspHalScmLock(void) { if (gLock) gLockBad++; gLock++; }
static void DspHalScmUnlock(void) { if (gLock != 1) gLockBad++; gLock--; }
static unsigned DspHalMs(void) { return gNow; }
static void DspHalSleepMs(unsigned ms) { if (gLock) gSleepLocked++; gSleeps++; gNow += ms; }
static int DspHalSmc(const DSP_SMC_IN *in, DSP_SMC_OUT *out)
{
    unsigned i, q = 99, *pend = RegF(L"Dsp_Pend", 0), *key = RegF(L"DspSmcProbe", 0);
    /* second line of defence (the same as in dspsmc.asm) */
    if (!(in->X[0] == 0x42000601ULL || in->X[0] == 0x42000207ULL || in->X[0] == 1) || in->X[1] != 1) { gAsmRefused++; return -1; }
    gSmcN++;
    if (gSmcN <= 64) for (i = 0; i < 3; i++) gSeenFn[gSmcN - 1][i] = in->X[i];
    if (!pend || *pend != 1) gSmcBad += 1000;                       /* Pend must be on disk BEFORE the SMC */
    { unsigned j; int dur = 0; for (j = 0; j < gRegN; j++) if (!wcscmp(gReg[j].n, L"Dsp_Pend")) dur = gReg[j].durable; if (!dur) gSmcBad += 1000; }
    if (!key || *key != 0) gSmcBad += 10000;                        /* DspSmcProbe was reset before the SMC */
    if (gLock != 1 || !gPinned) gSmcBad += 100000;
    if (in->X[0] == 1) {                                            /* resume: the same x1..x5, x6 = session */
        if (!gInChain || in->X[6] != gSess) gSmcBad += 1;
        for (i = 1; i <= 5; i++) if (in->X[i] != gLastIn[i]) gSmcBad += 1;
    } else {
        for (i = 0; i < 8; i++) if (in->X[0] == kWl[i][0] && in->X[1] == kWl[i][1] && in->X[2] == kWl[i][2]) q = i;
        if (q == 99 || in->X[3] | in->X[4] | in->X[5] | in->X[6] | in->X[7]) gSmcBad += 1;
        for (i = 0; i < 8; i++) gLastIn[i] = in->X[i];
    }
    if (gCrashAt && gSmcN == gCrashAt) longjmp(gCrash, 1);         /* a "reset" in the middle of an SMC */
    gNow += (unsigned)gTzMsPer;
    out->X0 = 0; out->X1 = 0; out->X2 = 0x2222; out->X3 = 0x3333; out->X6 = 0;
    if (gTzIntAll || gSmcN <= gTzIntN) { out->X0 = 1; out->X6 = gSess = 0x5E550000ULL + (unsigned)gSmcN; gInChain = 1; return 0; }
    gInChain = 0;
    if (gTzBusyAll || gSmcN <= gTzIntN + gTzBusyN) { out->X0 = (unsigned long long)-12LL; return 0; }
    if (gTzWaitq) { out->X0 = 2; return 0; }
    if (gTzErrAt && gSmcN == gTzErrAt) { out->X0 = (unsigned long long)-4LL; return 0; }
    /* TZ answers */
    if (gLastIn[0] == 0x42000601ULL) {
        if (gLastIn[2] == 0x02000601ULL) out->X1 = (unsigned long long)gTzSelfX1;
        else if (gLastIn[2] == 0x02000207ULL) out->X1 = gTzNoAvSup ? 0 : 1;
        else { for (i = 2; i < 6; i++) if (gLastIn[2] == kWl[i][2]) out->X1 = (gAvailMask >> i) & 1; }
    } else if (gLastIn[0] == 0x42000207ULL) out->X1 = (unsigned long long)gTzSupX1;
    return 0;
}

#include "../pipadsp_run.h"

/* ---- data models ---- */
static void w32(unsigned char *p, unsigned v) { p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24; }
static void w16(unsigned char *p, unsigned v) { p[0] = v; p[1] = v >> 8; }
static void MkFw(unsigned char *b, unsigned pa, unsigned span)
{
    unsigned ph = 52;
    memset(b, 0, 0x6000);
    memcpy(b, "\x7f" "ELF", 4); b[4] = 1; b[5] = 1; w16(b + 18, 164); w32(b + 28, ph); w16(b + 42, 32); w16(b + 44, 4);
    w32(b + ph + 16, 52 + 4 * 32); w32(b + ph + 24, 0x07000000u);
    w32(b + ph + 32 + 4, 0x1000); w32(b + ph + 32 + 16, 0x200); w32(b + ph + 32 + 24, 0x02200000u); b[0x1000] = 0x5A;
    w32(b + ph + 64, 1); w32(b + ph + 64 + 4, 0x3000); w32(b + ph + 64 + 12, pa); w32(b + ph + 64 + 16, 0x100); w32(b + ph + 64 + 20, 0x1000);
    w32(b + ph + 64 + 24, 0x08000005u);
    w32(b + ph + 96, 1); w32(b + ph + 96 + 12, pa + 0x1000); w32(b + ph + 96 + 20, span - 0x1000); w32(b + ph + 96 + 24, 0x08000006u);
}
static void MkSmem(void)
{
    unsigned char *t = gSmem + DSP_SMEM_TOC_OFF;
    unsigned i;
    memset(gSmem, 0, DSP_SMEM_SIZE);
    w32(gSmem + 92, 0x000C0000u); w32(gSmem + 192, 1);
    memcpy(t, "$TOC", 4); w32(t + 4, 1); w32(t + 8, 4);
    struct { unsigned off, size, h0, h1; } p[4] = { { 0x10000, 0x20000, 0xFFFE, 0xFFFE }, { 0x30000, 0x10000, 0, 2 },
                                                    { 0x40000, 0x10000, 0, 3 }, { 0x50000, 0x10000, 1, 2 } };
    for (i = 0; i < 4; i++) {
        unsigned char *e = t + 32 + 48 * i, *h = gSmem + p[i].off;
        w32(e, p[i].off); w32(e + 4, p[i].size); w16(e + 12, p[i].h0); w16(e + 14, p[i].h1); w32(e + 16, 0x40);
        memcpy(h, "$PRT", 4); w16(h + 4, p[i].h0); w16(h + 6, p[i].h1); w32(h + 8, p[i].size); w32(h + 12, 32); w32(h + 16, p[i].size);
    }
    /* global: socinfo 137 (fmt, id 356); (0,2): out 429 + 478 */
    { unsigned char *h = gSmem + 0x10000; w16(h + 32, 0xA5A5); w16(h + 34, 137); w32(h + 36, 0x40); w32(h + 48 + 4, 356); w32(h + 12, 32 + 16 + 0x40); }
    { unsigned char *h = gSmem + 0x30000; w16(h + 32, 0xA5A5); w16(h + 34, 429); w32(h + 36, 0xB0);
      w16(h + 32 + 16 + 0xB0, 0xA5A5); w16(h + 32 + 16 + 0xB0 + 2, 478); w32(h + 32 + 16 + 0xB0 + 4, 32);
      w32(h + 12, 32 + 16 + 0xB0 + 16 + 32); }
}
static void Fresh(void)
{
    gRegN = 0; gFlushFail = gMapFail = gRamHit = gRamNone = gSehAt = gFileMissing = gOtherWho = gRdCrashAt = gFlushFailAt = gFlushN = 0;
    Boot();
    MkFw(gFw[0], 0x89500000u, 0x2500000u);
    MkFw(gFw[1], 0x88000000u, 0x2F00000u);
    MkSmem();
    gTcsr = 0; gId0 = 87; memset(gSmr, 0, sizeof(gSmr)); gSmr[5] = 0x80000541u; gSmr[9] = 0x80001801u;
}
static unsigned Run(void) { static unsigned char buf[DSP_HEAD_MAX]; static DSP_PHDR ph[DSP_ELF_MAXPH]; return DspRun(buf, ph); }

#if DSP_SMC_PROBE
static unsigned Arm(unsigned rd)                   /* boot D5: DspMode 2, DspSmcProbe 1 */
{
    Fresh(); ScmFresh(); Param(L"DspMode", 2); Param(L"DspRd", rd); Param(L"DspSmcProbe", 1);
    return 0;
}
static int ScmClean(void) { return gSmcBad == 0 && gLockBad == 0 && gLock == 0 && gSleepLocked == 0 && gAsmRefused == 0 && gBegins == gEnds; }

static void TestScm(void)
{
    unsigned w, i;

    /* S1. normal TZ: 8 SMCs by the allow-list, in table order; MMIO bits ignored; Pend 0, key 0 afterwards */
    Arm(0xF);
    w = Run();
    CHECK(w == DSP_W_ON && gSmcN == 8 && ScmClean() && gMaps == 0 && gFiles == 2, "probe ok (why %u smc %d bad %d)", w, gSmcN, gSmcBad);
    for (i = 0; i < 8; i++) CHECK(gSeenFn[i][0] == kWl[i][0] && gSeenFn[i][2] == kWl[i][2], "order %u", i);
    CHECK(RegG(L"Dsp_Mode") == 2 && (RegG(L"Dsp_Rej") & DSP_REJ_MMIO2) && RegG(L"Dsp_Bit") == 0, "mode 2, mmio ignored");
    CHECK(RegG(L"Dsp_Scm_Why") == 0 && RegG(L"Dsp_Scm_Avail") == 0xFF && RegG(L"Dsp_Scm_Done") == 0xFF && RegG(L"Dsp_Scm_Smc") == 8 &&
          RegG(L"Dsp_Scm_Self") == 1 && RegG(L"Dsp_Scm_Sup1") == 1 && RegG(L"Dsp_Scm_Sup12") == 1 && RegG(L"Dsp_Scm_AvAssign") == 1,
          "results");
    CHECK(RegG(L"Dsp_Pend") == 0 && RegG(L"DspSmcProbe") == 0 && RegG(L"Dsp_AutoKill") == 0xDEADu, "pend 0, key consumed, no kill");
    CHECK((RegG(L"Dsp_A_PilWhy") & 0xFF) == DSP_W_PEPIF && (RegG(L"Dsp_S_PilWhy") & 0xFF) == DSP_W_PEPIF &&
          (RegG(L"Dsp_A_PilWhy") >> 8) == DSP_W_BUILD, "shadow PIL: next blocker = pep interface, PIL compiled out");
    /* next boot: the key is consumed => mode 1, no SMC */
    Boot(); ScmFresh(); w = Run();
    CHECK(gSmcN == 0 && RegG(L"Dsp_Mode") == 1 && (RegG(L"Dsp_Rej") & DSP_REJ_KEY), "one probe per human arm");

    /* S2. no key / key != 1 */
    Fresh(); ScmFresh(); Param(L"DspMode", 2); Param(L"DspRd", 1);
    Run();
    CHECK(gSmcN == 0 && gBegins == 0 && RegG(L"Dsp_Mode") == 1 && (RegG(L"Dsp_Rej") & DSP_REJ_KEY), "no key");
    Fresh(); ScmFresh(); Param(L"DspMode", 2); Param(L"DspRd", 1); Param(L"DspSmcProbe", 2);
    Run();
    CHECK(gSmcN == 0 && RegG(L"Dsp_Mode") == 1, "key 2");

    /* S3. gates: kill, Pend of the previous boot, another module, flush */
    Arm(1); Param(L"Dsp_AutoKill", 1);
    w = Run(); CHECK(w == DSP_W_KILL && gSmcN == 0 && gBegins == 0 && RegG(L"DspSmcProbe") == 0, "kill (key consumed anyway)");
    Arm(1); Param(L"Dsp_Pend", 1);
    w = Run(); CHECK(w == DSP_W_PENDPREV && gSmcN == 0 && RegG(L"Dsp_AutoKill") == 1 && RegG(L"Dsp_Fails") == 1, "pend from previous boot");
    for (i = 1; i <= 8; i <<= 1) {
        Arm(1); gOtherWho = (int)i;
        w = Run(); CHECK(w == DSP_W_ONE && gSmcN == 0 && RegG(L"Dsp_Other") == i && RegG(L"DspSmcProbe") == 0, "other risky %u", i);
    }
    gOtherWho = 0; Boot(); ScmFresh(); w = Run();
    CHECK(gSmcN == 0 && RegG(L"Dsp_Mode") == 1, "refused arm is not deferred to the next boot");
    Arm(1); gFlushFail = 1;
    w = Run(); CHECK(w == DSP_W_KEYW && gSmcN == 0, "flush fail");
    Arm(1); gOtherWho = 1; gFlushFail = 1;
    w = Run(); CHECK(w == DSP_W_ONE && gSmcN == 0, "flush fail + other: gate reason wins, no smc");

    /* S4. not PASSIVE / not pinned */
    Arm(1); gIrqlBad = 1;
    w = Run(); CHECK(w == DSP_W_SCMIRQL && gSmcN == 0 && gEnds == 0 && RegG(L"Dsp_Pend") == 0 && RegG(L"Dsp_Scm_Self") == 0xFFFFFFFFu, "irql");

    /* S5. self-check failed => 1 SMC */
    Arm(1); gTzSelfX1 = 0;
    w = Run(); CHECK(w == DSP_W_SCMSELF && gSmcN == 1 && ScmClean() && RegG(L"Dsp_Scm_Self") == 0 && RegG(L"Dsp_Scm_AvSup") == 0xFFFFFFFFu, "self");

    /* S6. PAS_IS_SUPPORTED unavailable => we do not call it (6 SMCs) */
    Arm(1); gTzNoAvSup = 1;
    w = Run(); CHECK(w == DSP_W_ON && gSmcN == 6 && ScmClean() && RegG(L"Dsp_Scm_Sup1") == 0xFFFFFFFFu && RegG(L"Dsp_Scm_Avail") == 0x3D,
                     "no is_supported (smc %d avail %x)", gSmcN, RegG(L"Dsp_Scm_Avail"));
    CHECK((RegG(L"Dsp_A_PilWhy") & 0xFF) == DSP_W_SCM, "shadow: scm not confirmed");
    Arm(1); gTzSupX1 = 0;
    w = Run(); CHECK(w == DSP_W_ON && gSmcN == 8 && RegG(L"Dsp_Scm_Avail") == 0x3F && (RegG(L"Dsp_S_PilWhy") & 0xFF) == DSP_W_SCM, "pas 0");

    /* S7. EBUSY 3 times, then ok: the lock is released for the sleep, 3 x 30 ms */
    Arm(1); gTzBusyN = 3;
    w = Run(); CHECK(w == DSP_W_ON && gSmcN == 11 && gSleeps == 3 && ScmClean() && RegG(L"Dsp_Scm_Busy") == 3, "ebusy x3");
    /* S8. EBUSY forever: 21 attempts, 20 sleeps, FAIL; kill is NOT set (there is no session) */
    Arm(1); gTzBusyAll = 1;
    w = Run(); CHECK(w == DSP_W_SCMFAIL && gSmcN == 21 && gSleeps == 20 && ScmClean() && RegG(L"Dsp_AutoKill") == 0xDEADu &&
                     RegG(L"Dsp_Pend") == 0 && RegG(L"Dsp_Scm_Self") == 0xFFF40000u, "ebusy forever (smc %d)", gSmcN);

    /* S9. INTERRUPTED 5 times: x0 = 1, the same x1..x5, x6 = session; the lock is not released */
    Arm(1); gTzIntN = 5;
    w = Run(); CHECK(w == DSP_W_ON && gSmcN == 13 && ScmClean() && RegG(L"Dsp_Scm_Resume") == 5 && gSleeps == 0, "interrupted x5");
    /* S10. INTERRUPTED forever: 2001 SMCs, the session is abandoned => AutoKill */
    Arm(1); gTzIntAll = 1;
    w = Run(); CHECK(w == DSP_W_SCMABAND && gSmcN == 2001 && ScmClean() && RegG(L"Dsp_AutoKill") == 1 && RegG(L"Dsp_Pend") == 0 &&
                     RegG(L"Dsp_Fails") == 1, "interrupted forever -> kill (smc %d)", gSmcN);
    Boot(); ScmFresh(); Param(L"DspSmcProbe", 1); w = Run();
    CHECK(w == DSP_W_KILL && gSmcN == 0, "after abandon: next boot no smc even with key");

    /* S11. 0.1.0.3: WAITQ_SLEEP => the session is abandoned => AutoKill (as INTERRUPTED beyond the limit); error -4 => an answer */
    Arm(1); gTzWaitq = 1;
    w = Run(); CHECK(w == DSP_W_SCMABAND && gSmcN == 1 && ScmClean() && RegG(L"Dsp_AutoKill") == 1 && RegG(L"Dsp_Pend") == 0 &&
                     RegG(L"Dsp_Fails") == 1, "waitq -> abandon, kill");
    Boot(); ScmFresh(); Param(L"DspSmcProbe", 1); w = Run();
    CHECK(w == DSP_W_KILL && gSmcN == 0, "after waitq: next boot no smc even with key");
    Arm(1); gTzErrAt = 3;
    w = Run(); CHECK(w == DSP_W_ON && gSmcN == 8 && RegG(L"Dsp_Scm_AvInit") == 0xFFFC0000u && !(RegG(L"Dsp_Scm_Avail") & 4) &&
                     (RegG(L"Dsp_Scm_Done") & 4), "error code is an answer, not a stop");

    /* S12. slow TZ: 1 s per SMC => 3 s timeout, no new attempt starts */
    Arm(1); gTzMsPer = 1000;
    w = Run(); CHECK(w == DSP_W_SCMTIME && gSmcN == 4 && ScmClean() && RegG(L"Dsp_Pend") == 0 && RegG(L"Dsp_AutoKill") == 0xDEADu,
                     "timeout (smc %d)", gSmcN);
    /* EBUSY + slow: the timeout also bounds the sleeps */
    Arm(1); gTzBusyAll = 1; gTzMsPer = 200;
    w = Run(); CHECK(w == DSP_W_SCMTIME && gSmcN < 21 && ScmClean(), "busy + slow -> timeout (smc %d)", gSmcN);

    /* S13. a "reset" in the middle of the 3rd SMC: Pend stayed 1 => the next boot AutoKill, no SMC, the key is already 0 */
    Arm(1); gCrashAt = 3;
    if (setjmp(gCrash) == 0) { Run(); CHECK(0, "crash model did not fire"); }
    CHECK(RegG(L"Dsp_Pend") == 1 && RegG(L"DspSmcProbe") == 0, "crash leaves pend 1, key 0");
    Boot(); ScmFresh(); Param(L"DspSmcProbe", 1); w = Run();
    CHECK(w == DSP_W_PENDPREV && gSmcN == 0 && RegG(L"Dsp_AutoKill") == 1, "after crash: auto-kill, no smc");
    Boot(); ScmFresh(); Param(L"DspSmcProbe", 1); w = Run();
    CHECK(w == DSP_W_KILL && gSmcN == 0, "kill persists");

    /* S14. random TZ answers: always only the allow-list, the lock is balanced, Pend 0 or kill, SMC <= the limit */
    for (i = 0; i < 3000; i++) {
        unsigned r = (i * 2654435761u) ^ (i >> 3);
        Arm(1 | ((r >> 20) & 0xE));
        gTzSelfX1 = (r & 7) != 0; gTzBusyN = (int)((r >> 3) & 31); gTzIntN = (int)((r >> 8) & 7); gTzNoAvSup = (r >> 11) & 1;
        gTzSupX1 = (r >> 12) & 1; gAvailMask = (r >> 13) & 0x3F; gTzErrAt = (int)((r >> 19) & 15); gTzMsPer = (int)((r >> 24) & 0x7F);
        w = Run();
        CHECK(ScmClean() && gMaps == 0 && gSmcN <= 8 * 22 + 8 && RegG(L"Dsp_Pend") == 0 && RegG(L"DspSmcProbe") == 0, "fuzz %u (why %u smc %d bad %d)",
              i, w, gSmcN, gSmcBad);
    }
}
#endif

int main(void)
{
    unsigned w, i;
    gSmem = malloc(DSP_SMEM_SIZE);

    /* 1. mode 0: registry only */
    Fresh(); Param(L"DspMode", 0); Param(L"DspRd", 0xF);
    w = Run();
    CHECK(w == DSP_W_OFF && gFiles == 0 && gRamQ == 0 && gMaps == 0 && RegG(L"Dsp_Err") == 0 && RegG(L"Dsp_Ver") == DSP_VER,
          "mode 0: nothing (files %d ram %d maps %d)", gFiles, gRamQ, gMaps);

    /* 2. mode 1, FW only: files + a RAM query, no MMIO */
    Fresh(); Param(L"DspMode", 1); Param(L"DspRd", 1);
    w = Run();
    CHECK(w == DSP_W_OFF && gMaps == 0 && gFiles == 2 && gRamQ == 3, "fw only: no mmio (maps %d ram %d)", gMaps, gRamQ);
    CHECK(RegG(L"Dsp_A_Err") == 0 && RegG(L"Dsp_S_Err") == 0 && RegG(L"Dsp_A_Span") == 0x2500000u && RegG(L"Dsp_S_Span") == 0x2F00000u &&
          RegG(L"Dsp_A_Ram") == 0 && RegG(L"Dsp_SmemRam") == 0, "fw results");
    CHECK((RegG(L"Dsp_A_PilWhy") >> 8) == DSP_W_BUILD && (RegG(L"Dsp_A_PilWhy") & 0xFF) == DSP_W_SCM, "shadow pil: build / scm");
    CHECK(RegG(L"Dsp_Pend") == 0xDEADu, "fw only never writes Pend");

    /* 3. FW: span larger than the carveout, and a RAM overlap */
    Fresh(); Param(L"DspMode", 1); Param(L"DspRd", 1); MkFw(gFw[0], 0x89500000u, 0x2600000u); gRamHit = 1;
    Run();
    CHECK(RegG(L"Dsp_A_Err") == DSP_E_SPAN && RegG(L"Dsp_A_Ram") == 1 && RegG(L"Dsp_SmemRam") == 1 && RegG(L"Dsp_S_Ram") == 1, "span/ram");
    CHECK((RegG(L"Dsp_A_PilWhy") & 0xFF) == DSP_W_FW, "shadow fw");
    Fresh(); Param(L"DspMode", 1); Param(L"DspRd", 1); gFileMissing = 1;
    Run();
    CHECK(RegG(L"Dsp_A_Err") == DSP_E_FILE && gMaps == 0, "no file");

    /* 4. SMEM: windows, a foreign partition, results, Pend */
    Fresh(); Param(L"DspMode", 1); Param(L"DspRd", 2);
    w = Run();
    CHECK(w == DSP_W_ON && RegG(L"Dsp_RdErr") == 0, "smem on (why %u err %x)", w, RegG(L"Dsp_RdErr"));
    CHECK(gBadMap == 0 && gForeignMap == 0 && gPendAtMap == 0 && gLive == 0 && gMaps == gUnmaps, "smem windows ok (bad %d foreign %d pend %d live %d)",
          gBadMap, gForeignMap, gPendAtMap, gLive);
    CHECK(gMaps == 5 && gMapPa[0] == DSP_PA_SMEM && gMapLen[0] == 0x1000 && gMapPa[1] == DSP_PA_SMEM + DSP_SMEM_TOC_OFF, "map order");
    CHECK(RegG(L"Dsp_SmemVer") == 0x000C0000u && RegG(L"Dsp_SmemParts") == 3 && RegG(L"Dsp_SmemApps") == 3 && RegG(L"Dsp_SocId") == 356 &&
          RegG(L"Dsp_TocSkipHost") == 1, "smem results (0.1.0.5: parts = APPS/global only, foreign (1,2) skipped)");
    CHECK(RegG(L"Dsp_TocPa") == 0x80AFF000u && RegG(L"Dsp_SmemSize") == 0x200000u && RegG(L"Dsp_TocM0") == 0x434F5424u &&
          RegG(L"Dsp_TocM1") == 1 && RegG(L"Dsp_TocM2") == 4 && RegG(L"Dsp_TocNum") == 4 && RegG(L"Dsp_TocBad") == 0 &&
          RegG(L"Dsp_TocBadIdx") == 0xFFFFFFFFu && RegG(L"Dsp_TocBadW0") == 0xDEADu && RegG(L"Dsp_TocN1O") == 0x30000 &&
          RegG(L"Dsp_TocN1S") == 0x10000 && RegG(L"Dsp_TocN1H") == (2u << 16) && RegG(L"Dsp_TocN3H") == (2u << 16 | 1u) &&
          RegG(L"Dsp_TocN4O") == 0xDEADu, "toc diag (0.1.0.4)");
    CHECK(RegG(L"Dsp_A_Items") == (1u | 4u) && RegG(L"Dsp_S_Items") == 0, "items a=%x s=%x", RegG(L"Dsp_A_Items"), RegG(L"Dsp_S_Items"));
    CHECK(RegG(L"Dsp_Pend") == 0 && RegG(L"Dsp_AutoKill") == 0xDEADu, "pend cleared");

    /* 5. 0.1.0.3: SMR not together with others (0xF => SMEM + TCSR, SMR rejected) */
    Fresh(); Param(L"DspMode", 1); Param(L"DspRd", 0xF);
    Run();
    CHECK(RegG(L"Dsp_Bit") == (DSP_RD_SMEM | DSP_RD_TCSR) && (RegG(L"Dsp_Rej") & DSP_REJ_MULTI), "0xF -> smem + tcsr, smr dropped");
    for (i = 0; i < (unsigned)gMaps && i < 64; i++)
        CHECK((gMapPa[i] >= DSP_PA_SMEM && gMapPa[i] < DSP_PA_SMEM + DSP_SMEM_SIZE) || gMapPa[i] == DSP_PA_TCSR_LOCK3, "no smr mapped");

    /* 5a. boot S1-A: DspRd 7 = FW + SMEM + TCSR in one boot, in turn, one Pend, RdStep on disk before each region */
    Fresh(); Param(L"DspMode", 1); Param(L"DspRd", 7); gTcsr = 0;
    w = Run();
    CHECK(w == DSP_W_ON && RegG(L"Dsp_Bit") == 6 && RegG(L"Dsp_Rej") == 0 && RegG(L"Dsp_RdDone") == 6 && RegG(L"Dsp_RdTried") == 6 &&
          RegG(L"Dsp_RdErr") == 0 && RegG(L"Dsp_RdErrBit") == 0, "S1-A all read (why %u done %x err %x)", w, RegG(L"Dsp_RdDone"), RegG(L"Dsp_RdErr"));
    CHECK(gMaps == 6 && gMapPa[0] == DSP_PA_SMEM && gMapPa[5] == DSP_PA_TCSR_LOCK3 && gBadMap == 0 && gForeignMap == 0 && gPendAtMap == 0 &&
          gLive == 0 && gMaps == gUnmaps, "S1-A maps (maps %d bad %d)", gMaps, gBadMap);
    CHECK(gFiles == 2 && gRamQ == 3 + 2 && RegG(L"Dsp_A_Err") == 0 && RegG(L"Dsp_SocId") == 356 && RegG(L"Dsp_Lock3") == 0 &&
          RegG(L"Dsp_A_Items") == (1u | 4u), "S1-A results (ram %d)", gRamQ);
    CHECK(RegG(L"Dsp_Pend") == 0 && RegG(L"Dsp_RdStep") == 0 && RegG(L"Dsp_AutoKill") == 0xDEADu, "S1-A pend/step cleared");
    /* 5b. a "reset" in the middle of TCSR: Pend 1 and RdStep 4 on disk; the next boot -- auto-kill, no MMIO, RdStep stays */
    Fresh(); Param(L"DspMode", 1); Param(L"DspRd", 7); gRdCrashAt = 0;
    Run(); i = (unsigned)gRd;                                    /* how many reads in the full set (the last one -- TCSR) */
    Fresh(); Param(L"DspMode", 1); Param(L"DspRd", 7); gRdCrashAt = (int)i;
    if (setjmp(gCrash) == 0) { Run(); CHECK(0, "rd crash model did not fire"); }
    CHECK(RegG(L"Dsp_Pend") == 1 && RegG(L"Dsp_RdStep") == DSP_RD_TCSR, "crash in tcsr: pend 1, step 4 (step %x)", RegG(L"Dsp_RdStep"));
    gRdCrashAt = 0; Boot(); w = Run();
    CHECK(w == DSP_W_PENDPREV && gMaps == 0 && RegG(L"Dsp_AutoKill") == 1 && RegG(L"Dsp_RdStep") == DSP_RD_TCSR, "after crash: kill, step kept");
    /* 5c. a "reset" in the middle of SMEM: RdStep 2 */
    Fresh(); Param(L"DspMode", 1); Param(L"DspRd", 7); gRdCrashAt = 5;
    if (setjmp(gCrash) == 0) { Run(); CHECK(0, "rd crash model did not fire"); }
    CHECK(RegG(L"Dsp_Pend") == 1 && RegG(L"Dsp_RdStep") == DSP_RD_SMEM, "crash in smem: step 2");
    /* 5d. SEH in SMEM: auto-kill, TCSR is no longer read */
    Fresh(); Param(L"DspMode", 1); Param(L"DspRd", 7); gSehAt = 30;
    w = Run();
    CHECK(w == 0x20u && RegG(L"Dsp_AutoKill") == 1 && RegG(L"Dsp_RdTried") == DSP_RD_SMEM && RegG(L"Dsp_RdErrBit") == DSP_RD_SMEM &&
          RegG(L"Dsp_Lock3") == 0xDEADu && gLive == 0 && RegG(L"Dsp_Pend") == 0, "seh in smem stops the set");
    /* 5e. a RAM overlap of SMEM => no region at all (TCSR too) */
    Fresh(); Param(L"DspMode", 1); Param(L"DspRd", 6); gRamHit = 1;
    w = Run();
    CHECK(w == DSP_W_RAM && gMaps == 0 && RegG(L"Dsp_Pend") == 0xDEADu, "ram hit on one region -> nothing mapped");
    /* 5f. the SMEM map failed: an error, not SEH -- TCSR is read all the same, the first error = SMEM */
    Fresh(); Param(L"DspMode", 1); Param(L"DspRd", 6); gMapFail = 1;
    w = Run();
    CHECK(w == DSP_W_ON && RegG(L"Dsp_RdTried") == 6 && RegG(L"Dsp_RdDone") == 0 && RegG(L"Dsp_RdErrBit") == DSP_RD_SMEM &&
          RegG(L"Dsp_RdErr") == (0x100u | DSP_W_MAP) && gMaps == 2 && RegG(L"Dsp_Pend") == 0, "map fail continues (maps %d)", gMaps);
    /* 5g. the RdStep marker was not written before TCSR => TCSR is not read (flush: Pend=1 #1, Step=2 #2, Step=4 #3) */
    Fresh(); Param(L"DspMode", 1); Param(L"DspRd", 6); gFlushFailAt = 3;
    w = Run();
    CHECK(w == DSP_W_PEND && RegG(L"Dsp_RdTried") == DSP_RD_SMEM && gMaps == 5, "step flush fail -> stop (maps %d)", gMaps);

    /* 6. TCSR and SMR */
    Fresh(); Param(L"DspMode", 1); Param(L"DspRd", 4); gTcsr = 0;
    w = Run();
    CHECK(w == DSP_W_ON && gMaps == 1 && gMapPa[0] == DSP_PA_TCSR_LOCK3 && RegG(L"Dsp_Lock3") == 0 && gRd == 1, "tcsr");
    Fresh(); Param(L"DspMode", 1); Param(L"DspRd", 8);
    w = Run();
    CHECK(w == DSP_W_ON && gMaps == 1 && gMapPa[0] == DSP_PA_SMMU_GR0 && gRd == 1 + 87, "smr reads %d", gRd);
    CHECK(RegG(L"Dsp_Smr541") == 6 && RegG(L"Dsp_Smr1801") == 10 && RegG(L"Dsp_Smr542") == 0 && RegG(L"Dsp_SmrValid") == 2, "smr results");
    Fresh(); Param(L"DspMode", 1); Param(L"DspRd", 8); gId0 = 0xFFFFFFFFu;
    Run();
    CHECK(RegG(L"Dsp_RdErr") == 0x300u && gRd == 1, "bad ID0 -> stop after ID0");

    /* 7. Pend of the previous boot -> auto-kill, no MMIO in this boot; the next boot too (kill) */
    Fresh(); Param(L"DspMode", 1); Param(L"DspRd", 2); Param(L"Dsp_Pend", 1);
    w = Run();
    CHECK(w == DSP_W_PENDPREV && gMaps == 0 && RegG(L"Dsp_AutoKill") == 1 && RegG(L"Dsp_Fails") == 1 && RegG(L"Dsp_Pend") == 0, "pendprev");
    Boot(); w = Run();
    CHECK(w == DSP_W_KILL && gMaps == 0, "kill persists across boots");
    Param(L"Dsp_AutoKill", 0); Boot(); w = Run();
    CHECK(w == DSP_W_ON && gMaps > 0, "human cleared kill -> runs");

    /* 8. "crash in the middle of MMIO": Pend stayed 1 after the boot */
    Fresh(); Param(L"DspMode", 1); Param(L"DspRd", 2);
    gSehAt = 0;
    { unsigned *p; Run(); p = RegF(L"Dsp_Pend", 0); CHECK(p && *p == 0, "pend 0 after run"); *p = 1; }   /* simulation: crashed before Pend=0 */
    Boot(); w = Run();
    CHECK(w == DSP_W_PENDPREV && gMaps == 0, "crash mid-read -> next boot no mmio");

    /* 9. flush failed -> no MMIO */
    Fresh(); Param(L"DspMode", 1); Param(L"DspRd", 2); gFlushFail = 1;
    w = Run();
    CHECK(w == DSP_W_PEND && gMaps == 0, "flush fail");

    /* 10. RAM overlap / no map -> no MMIO */
    Fresh(); Param(L"DspMode", 1); Param(L"DspRd", 2); gRamHit = 1;
    w = Run();
    CHECK(w == DSP_W_RAM && gMaps == 0, "ram hit");
    Fresh(); Param(L"DspMode", 1); Param(L"DspRd", 4); gRamNone = 1;
    w = Run();
    CHECK(w == DSP_W_RAM && gMaps == 0, "no ram map -> refuse");

    /* 11. SEH -> auto-kill at once, Pend 0, everything mapped is released */
    Fresh(); Param(L"DspMode", 1); Param(L"DspRd", 2); gSehAt = 30;
    w = Run();
    CHECK(w == 0x20u && RegG(L"Dsp_AutoKill") == 1 && RegG(L"Dsp_Pend") == 0 && gLive == 0, "seh smem (live %d)", gLive);
    Fresh(); Param(L"DspMode", 1); Param(L"DspRd", 8); gSehAt = 3;
    w = Run();
    CHECK(w == 0x20u && RegG(L"Dsp_AutoKill") == 1 && gLive == 0, "seh smr");

    /* 12. another risky module -> no MMIO, FW is there */
    Fresh(); Param(L"DspMode", 1); Param(L"DspRd", 3); gOtherWho = 1;
    w = Run();
    CHECK(w == DSP_W_ONE && gMaps == 0 && gFiles == 2 && RegG(L"Dsp_Other") == 1, "other risky");

    /* 13. map NULL */
    Fresh(); Param(L"DspMode", 1); Param(L"DspRd", 2); gMapFail = 1;
    w = Run();
    CHECK(w == DSP_W_ON && RegG(L"Dsp_RdErr") == (0x100u | DSP_W_MAP) && RegG(L"Dsp_Pend") == 0 && gMaps == 1, "map null");

    /* 14. modes 3..4 in this build = 1 (and 2 without DSP_SMC_PROBE), no SMC; 9 = 0 */
    for (i = 2; i <= 4; i++) {
        Fresh(); ScmFresh(); Param(L"DspMode", i); Param(L"DspRd", 1); Param(L"DspSmcProbe", i == 2 ? 0 : 1);
        Run();
        CHECK(RegG(L"Dsp_Mode") == 1 && (RegG(L"Dsp_Rej") & (i == 2 && DSP_SMC_PROBE ? DSP_REJ_KEY : DSP_REJ_BUILD)) && gMaps == 0 &&
              gSmcN == 0 && gBegins == 0, "mode %u refused", i);
    }
#if !DSP_SMC_PROBE
    Fresh(); ScmFresh(); Param(L"DspMode", 2); Param(L"DspRd", 1); Param(L"DspSmcProbe", 1);
    Run();
    CHECK(RegG(L"Dsp_Mode") == 1 && (RegG(L"Dsp_Rej") & DSP_REJ_BUILD) && gSmcN == 0 && gBegins == 0 && RegG(L"DspSmcProbe") == 1,
          "no-probe build: mode 2 + key refused, key untouched");
#endif
    Fresh(); Param(L"DspMode", 9); Param(L"DspRd", 3);
    w = Run();
    CHECK(w == DSP_W_OFF && gFiles == 0 && gMaps == 0 && (RegG(L"Dsp_Rej") & DSP_REJ_MODE), "mode 9 -> off");

    /* 15. the PIL start guard from the previous boot is visible in the shadow gates */
    Fresh(); Param(L"DspMode", 1); Param(L"DspRd", 1); Param(L"SlpiStartPending", 1);
    Run();
    CHECK((RegG(L"Dsp_S_PilWhy") & 0xFF) == DSP_W_SPEND && (RegG(L"Dsp_A_PilWhy") & 0xFF) == DSP_W_SCM, "start pending shadow");

    /* 16. a corrupted TOC: stop without reading outside the windows */
    Fresh(); Param(L"DspMode", 1); Param(L"DspRd", 2); w32(gSmem + DSP_SMEM_TOC_OFF + 32 + 48, 0x1FF000);
    w = Run();
    /* 0.1.0.4: entry 1 (APPS-ADSP) skipped, the global and APPS-SLPI ones read; the raw entry is in Dsp_TocBadW* */
    CHECK(w == DSP_W_ON && RegG(L"Dsp_RdErr") == DSP_SE_ENTRY && RegG(L"Dsp_RdDone") == 0 && gBadMap == 0 && gForeignMap == 0 &&
          gMaps == 4 && gLive == 0 && RegG(L"Dsp_Pend") == 0, "bad toc: skip one (maps %d bad %d)", gMaps, gBadMap);
    CHECK(RegG(L"Dsp_TocBad") == 1 && RegG(L"Dsp_TocBadIdx") == 1 && RegG(L"Dsp_TocBadWhy") == 0x30u && RegG(L"Dsp_SmemParts") == 2 &&
          RegG(L"Dsp_TocSkipHost") == 1 &&
          RegG(L"Dsp_TocBadW0") == 0x1FF000u && RegG(L"Dsp_TocBadW1") == 0x10000u && RegG(L"Dsp_TocBadW3") == (2u << 16) &&
          RegG(L"Dsp_TocBadW4") == 0x40 && RegG(L"Dsp_TocN1O") == 0x1FF000u && RegG(L"Dsp_SocId") == 356 &&
          RegG(L"Dsp_A_Items") == 0xFFu && RegG(L"Dsp_S_Items") == 0, "bad toc diag (why %x soc %x)", RegG(L"Dsp_TocBadWhy"), RegG(L"Dsp_SocId"));
    /* 16a. reproduction of S1-A (hypothesis H1): entry 0 (global) ends at the end of SMEM -> skipped; the APPS partitions are read */
    Fresh(); Param(L"DspMode", 1); Param(L"DspRd", 2); w32(gSmem + DSP_SMEM_TOC_OFF + 32, 0x1F0000); w32(gSmem + DSP_SMEM_TOC_OFF + 32 + 4, 0x10000);
    w = Run();
    CHECK(w == DSP_W_ON && RegG(L"Dsp_RdErr") == DSP_SE_ENTRY && RegG(L"Dsp_TocBadIdx") == 0 && RegG(L"Dsp_TocBadWhy") == 0x10u &&
          RegG(L"Dsp_SocId") == 0xFFFFFFFFu && RegG(L"Dsp_A_Items") == (1u | 4u) && RegG(L"Dsp_SmemGlob") == 0 &&
          gMaps == 4 && gBadMap == 0 && gForeignMap == 0 && gLive == 0, "S1-A replay (maps %d)", gMaps);
    /* 16c. 0.1.0.5: exact reproduction of S1-A2: 11 TOC entries from the registry; entry 0 = the TOC page itself
     * (0x1FF000/0x1000, hosts 0xFFFF/0xFFFF, flags 1) -- skipped by host BEFORE the bounds, as Linux does. We expect TocBad 0, SkipHost 4
     * (0, 4, 6, 8; entry 10 with off 0 is empty), SmemParts 6, SocId 0x164, A_Items 0 (the APPS-ADSP partition is empty until PAS),
     * Dsp_RdErr 0; only the header page, the TOC page and the 6 allowed partitions are mapped. */
    { static const unsigned a2[11][4] = {
          { 0x1FF000, 0x1000, 0xFFFF, 0xFFFF }, { 0x1CF000, 0x30000, 0, 2 }, { 0x1AF000, 0x20000, 0, 5 },
          { 0x17F000, 0x30000, 0, 3 }, { 0x173000, 0xC000, 2, 3 }, { 0x16B000, 0x8000, 0, 8 }, { 0x167000, 0x4000, 7, 0xB },
          { 0x157000, 0x10000, 0, 0xA }, { 0x147000, 0x10000, 0xA, 5 }, { 0x1000, 0x146000, 0xFFFE, 0xFFFE },
          { 0, 0x1000, 0xFFFF, 0xFFFF } };
      unsigned char *t = gSmem + DSP_SMEM_TOC_OFF;
      unsigned j, k, okMap = 1;
      Fresh(); Param(L"DspMode", 1); Param(L"DspRd", 2);
      memset(gSmem, 0, DSP_SMEM_SIZE);
      w32(gSmem + 92, 0x000C0000u); w32(gSmem + 192, 1);
      memcpy(t, "$TOC", 4); w32(t + 4, 1); w32(t + 8, 11);
      for (j = 0; j < 11; j++) {
          unsigned char *e = t + 32 + 48 * j;
          w32(e, a2[j][0]); w32(e + 4, a2[j][1]); w16(e + 12, a2[j][2]); w16(e + 14, a2[j][3]); w32(e + 16, j == 0 ? 0 : 0x40);
          if (j == 0) w32(e + 8, 1);
          if (DspSmemPartAllowed(a2[j][2], a2[j][3]) && a2[j][0] != 0) {
              unsigned char *h = gSmem + a2[j][0];
              memcpy(h, "$PRT", 4); w16(h + 4, a2[j][2]); w16(h + 6, a2[j][3]); w32(h + 8, a2[j][1]); w32(h + 12, 32); w32(h + 16, a2[j][1]);
          } else if (a2[j][0] != 0 && a2[j][0] != DSP_SMEM_TOC_OFF) {
              memset(gSmem + a2[j][0], 0xEE, 64);              /* a foreign partition: garbage, must not be read */
          }
      }
      { unsigned char *h = gSmem + 0x1000; w16(h + 32, 0xA5A5); w16(h + 34, 137); w32(h + 36, 0x40); w32(h + 48 + 4, 0x164);
        w32(h + 12, 32 + 16 + 0x40); }
      w = Run();
      for (k = 0; k < (unsigned)gMaps && k < 64; k++) {
          unsigned long long o = gMapPa[k] - DSP_PA_SMEM; int hit = (o == 0 || o == DSP_SMEM_TOC_OFF) && gMapLen[k] == DSP_PAGE;
          for (j = 0; j < 11; j++)
              if (DspSmemPartAllowed(a2[j][2], a2[j][3]) && a2[j][0] != 0 && o == a2[j][0] && gMapLen[k] == a2[j][1]) hit = 1;
          if (!hit) okMap = 0;
      }
      CHECK(w == DSP_W_ON && RegG(L"Dsp_RdErr") == 0 && RegG(L"Dsp_RdDone") == DSP_RD_SMEM && RegG(L"Dsp_TocNum") == 11 &&
            RegG(L"Dsp_TocBad") == 0 && RegG(L"Dsp_TocBadIdx") == 0xFFFFFFFFu && RegG(L"Dsp_TocBadWhy") == 0 &&
            RegG(L"Dsp_TocBadW0") == 0xDEADu && RegG(L"Dsp_TocSkipHost") == 4 && RegG(L"Dsp_SmemParts") == 6 &&
            RegG(L"Dsp_SmemApps") == 6 && RegG(L"Dsp_SocId") == 0x164 && RegG(L"Dsp_A_Items") == 0 && RegG(L"Dsp_S_Items") == 0 &&
            RegG(L"Dsp_TocN0O") == 0x1FF000u && RegG(L"Dsp_TocN0H") == 0xFFFFFFFFu && RegG(L"Dsp_TocNAO") == 0,
            "S1-A2 replay (why %u err %x bad %x skip %x parts %x soc %x a %x)", w, RegG(L"Dsp_RdErr"), RegG(L"Dsp_TocBad"),
            RegG(L"Dsp_TocSkipHost"), RegG(L"Dsp_SmemParts"), RegG(L"Dsp_SocId"), RegG(L"Dsp_A_Items"));
      CHECK(gMaps == 8 && okMap && gBadMap == 0 && gLive == 0 && gMaps == gUnmaps && RegG(L"Dsp_Pend") == 0,
            "S1-A2 maps: hdr + toc + 6 allowed only (maps %d ok %d bad %d)", gMaps, okMap, gBadMap);
    }
    /* 16b. wrong magic: the first 16 bytes of the TOC page are in the registry all the same; no partitions are mapped */
    Fresh(); Param(L"DspMode", 1); Param(L"DspRd", 2); memcpy(gSmem + DSP_SMEM_TOC_OFF, "$TOX", 4);
    w = Run();
    CHECK(RegG(L"Dsp_RdErr") == DSP_SE_TOCMAGIC && RegG(L"Dsp_TocM0") == 0x584F5424u && RegG(L"Dsp_TocM1") == 1 &&
          RegG(L"Dsp_TocNum") == 0 && gMaps == 2 && gBadMap == 0, "bad magic: raw hdr");

#if DSP_SMC_PROBE
    TestScm();
#endif
    printf("dspdrv%s: %d checks, %d failed\n", DSP_SMC_PROBE ? " (probe)" : "", gChecks, gFail);
    free(gSmem);
    return gFail != 0;
}
