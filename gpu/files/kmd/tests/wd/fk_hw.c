/* fk_hw.c - the Adreno 650 of pipa as far as the driver looks at it: clocks, power domains, GMU with its queues, SMMU, CP, TrustZone,
 * cmd-db, two temperature sensors, the line counter.  What the driver must never write is refused here at once, in every test. */
#include <ntifs.h>
#include <ntstrsafe.h>
#include <dispmprt.h>
#include <d3dkmddi.h>
#include "fk.h"
__declspec(dllimport) PVOID __stdcall VirtualAlloc(PVOID, SIZE_T, ULONG, ULONG);

FK_WRITE g_FkWrites[400000]; ULONG g_FkWriteCount;
FK_SMC g_FkSmc[64]; ULONG g_FkSmcCount;
FK_HFI g_FkHfi[256]; ULONG g_FkHfiCount;
BOOLEAN g_HmCpHangs, g_HmSecure = TRUE; ULONG g_HmTemp[2] = { (1u << 21) | 400, (1u << 21) | 410 }, g_HmFences, g_HmWrites38;

static ULONG g_Gcc[0x20000], g_Gpu[0x10000], g_Gmu[0xC000], g_Smmu[0x8000], g_Rscc[0x4000], g_Pdc[0x4000], g_Ts[2][0x400], g_Intf[0x400];
static const struct { ULONGLONG Pa; ULONG Size; PULONG Reg; BOOLEAN Write; } kBlock[] = {
    { 0x100000, 0x80000, g_Gcc, TRUE }, { 0x3D00000, 0x40000, g_Gpu, TRUE }, { 0x3D6A000, 0x30000, g_Gmu, TRUE }, { 0x3DA0000, 0x20000, g_Smmu, TRUE },
    { 0x3DE0000, 0x10000, g_Rscc, TRUE }, { 0xB290000, 0x10000, g_Pdc, TRUE }, { 0xC263000, 0x1000, g_Ts[0], FALSE }, { 0xC265000, 0x1000, g_Ts[1], FALSE },
    { 0xAE6B800, 0x1000, g_Intf, FALSE } };
#define GCC(o) g_Gcc[(o) / 4]
#define GPU(dw) g_Gpu[dw]
#define GMU(o) g_Gmu[(o) / 4]
#define CC(o) g_Gmu[(0x26000 + (o)) / 4]        /* GPUCC 0x3D90000 lies in the same block */
#define SM(o) g_Smmu[(o) / 4]
static PUCHAR g_CmdDb, g_Zap, g_Fb;
/* disp.c reads the line counter of the panel by a plain pointer, not by READ_REGISTER: so it is a page of memory that HmTick keeps up to date.  Nobody may write there: HmIntfClean */
static DECLSPEC_ALIGN(4096) ULONG g_IntfPage[0x400]; static ULONG Line(VOID) { return (ULONG)(FkNow() % 83333 * 3016 / 83333); }
BOOLEAN HmIntfClean(VOID) { ULONG i; for (i = 0; i < 0x400; i++) if (i != 0xB0 / 4 && g_IntfPage[i] != 0) return FALSE; return TRUE; }
static BOOLEAN g_Aperture, g_ZapAuth, g_GmuRuns, g_Slept, g_GxGone, g_RscSleeps; static ULONG g_Rptr;
/* two switches.  Without CX neither GPU nor GMU nor SMMU is there; without GX the core of the GPU is not (its bus registers 0x3C45, 0x3C46 are): an access hangs the bus of the tablet */
static ULONGLONG g_CxOffAt;
ULONG g_HmFault; VOID (*g_HmNewWrite)(ULONGLONG, ULONG);
static VOID NeedsPower(ULONG b, ULONG o, PCSTR what)
{
    if ((CC(0x106C) >> 31) == 0 && (kBlock[b].Reg == g_Gpu || kBlock[b].Reg == g_Smmu || (kBlock[b].Reg == g_Gmu && o < 0x26000))) FAIL("0x%llx is %s while the GPU has no power (CX): the bus hangs", kBlock[b].Pa + o, what);
    if ((g_Slept || g_GxGone) && kBlock[b].Reg == g_Gpu) FAIL("GPU register 0x%X is %s after %s: GX may be off, the bus hangs", o / 4, what, g_Slept ? "PREP_SLUMBER" : "OOB was released and the GMU left its idle level");
}
static BOOLEAN NewWrite(ULONG b, ULONG o, ULONG v)      /* only the stop with power off does these */
{
    if (kBlock[b].Reg == g_Gcc) return o != 0x52000 && (v & 1) == 0;
    if (kBlock[b].Reg == g_Gpu) return o == 0x3C45 * 4 && v == 2;
    if (kBlock[b].Reg != g_Gmu) return FALSE;
    return (o == 0x14100 && v == 0) || o == 0x24C1C || o == 0x24C40 || o == 0x26000 + 0x100C || o == 0x26000 + 0x1508 || (o == 0x26000 + 0x106C && (v & 1)) ||
           ((o == 0x26000 + 0x1078 || o == 0x26000 + 0x1098 || o == 0x26000 + 0x109C || o == 0x26000 + 0x5000) && (v & 1) == 0);
}

static ULONG At(ULONGLONG pa, ULONG bytes, PULONG off)
{
    ULONG i;
    for (i = 0; i < RTL_NUMBER_OF(kBlock); i++) if (pa >= kBlock[i].Pa && pa + bytes <= kBlock[i].Pa + kBlock[i].Size) { *off = (ULONG)(pa - kBlock[i].Pa); return i; }
    FAIL("register 0x%llx is not of the GPU", pa);
}
BOOLEAN HmKnown(ULONGLONG pa, SIZE_T n) { ULONG i; for (i = 0; i < RTL_NUMBER_OF(kBlock); i++) if (pa >= kBlock[i].Pa && pa + n <= kBlock[i].Pa + kBlock[i].Size) return TRUE; return FALSE; }
PVOID HmMemory(ULONGLONG pa, SIZE_T n)
{
    if (pa == 0x80860000 && n <= 0x20000) return g_CmdDb;
    if (pa == 0x8681A000 && n <= 0x2000) return g_Zap;
    if (pa == 0x9C000000 && n <= 7200ull * 2880) return g_Fb;
    if (pa == 0xAE6B800 && n <= 0x1000) return g_IntfPage;
    return NULL;
}
ULONG HmPeek(ULONGLONG pa) { ULONG o, b = At(pa, 4, &o); return kBlock[b].Reg[o / 4]; }
VOID HmPoke(ULONGLONG pa, ULONG v) { ULONG o, b = At(pa, 4, &o); kBlock[b].Reg[o / 4] = v; }
static VOID Hfi(VOID); static ULONGLONG g_HfiDue; BOOLEAN g_HmGmuBusy;
VOID HmTick(VOID) { g_IntfPage[0xB0 / 4] = Line(); if (g_HfiDue != 0 && FkNow() >= g_HfiDue) { g_HfiDue = 0; g_HmGmuBusy = FALSE; Hfi(); } }

/* ---- the SMMU: both banks 39 bit, tables of 4 KB ---- */
static BOOLEAN Routed(ULONG stream, ULONG mask, ULONG bank)
{
    ULONG i;
    for (i = 0; i < 5; i++) { ULONG s = SM(0x800 + 4 * i); if ((s >> 31) && (((s ^ stream) & ~((s >> 16 & 0x7FFF) | mask)) & 0x7FFF) == 0) return (SM(0xC00 + 4 * i) & 0x300FF) == bank && (SM(0x8000 + bank * 0x1000) & 1); }
    return FALSE;
}
static PULONG Walk(ULONG bank, ULONG ttbr, ULONGLONG va)
{
    PULONG b = &SM(0x8000 + bank * 0x1000); ULONGLONG t = ((ULONGLONG)b[(ttbr + 4) / 4] << 32 | b[ttbr / 4]) & 0xFFFFFFFFF000ull; ULONG shift;
    if ((b[0] & 1) == 0 || (b[0x30 / 4] & 0x00800080) != 0) {   /* EPD0 / EPD1: the split of the GPU has both off, the GMU only TTBR1 */
        if ((b[0] & 1) == 0 || (b[0x30 / 4] & (ttbr == 0x20 ? 0x80u : 0x00800000u)) != 0) return NULL;
    }
    for (shift = 30; ; shift -= 9) {
        ULONGLONG *table = (ULONGLONG *)FkPaToVa(t), e;
        if (table == NULL) return NULL;
        e = table[va >> shift & 511];
        if ((e & 3) != 3) return NULL;
        t = e & 0xFFFFFFFFF000ull;
        if (shift == 12) break;
    }
    { PUCHAR p = (PUCHAR)FkPaToVa(t); return p == NULL ? NULL : (PULONG)(p + (va & 0xFFC)); }
}

/* ---- the CP: takes the ring up to WPTR, writes fences ---- */
static ULONG Ring(ULONG i)
{
    ULONGLONG base = (ULONGLONG)GPU(0x801) << 32 | GPU(0x800); PULONG p = Walk(0, 0x28, base + 4ull * (i & 8191));
    if (p == NULL) FAIL("the CP cannot read its ring at %llx", base + 4ull * (i & 8191));
    return *p;
}
static VOID Cp(VOID)
{
    ULONG w = GPU(0x807) & 8191, h, n, i, d[128];
    if (g_HmCpHangs || (GPU(0x808) & 3) != 1 || g_Rptr == w) return;
    if (!Routed(0, 0x401, 0) || Walk(0, 0x28, (ULONGLONG)GPU(0x831) << 32 | GPU(0x830)) == NULL) return;
    while (g_Rptr != w) {
        h = Ring(g_Rptr++); g_Rptr &= 8191;
        n = (h >> 28) == 4 ? h & 0x7F : (h >> 28) == 7 ? h & 0x3FFF : 0;
        if ((h >> 28) != 4 && (h >> 28) != 7) FAIL("the CP met %08x at dword %u of the ring", h, g_Rptr - 1);
        for (i = 0; i < n; i++) { if (g_Rptr == w) FAIL("a packet %08x goes beyond WPTR", h); d[i & 127] = Ring(g_Rptr++); g_Rptr &= 8191; }
        if ((h >> 28) == 4) for (i = 0; i < n; i++) {
            ULONG reg = (h >> 8 & 0x3FFFF) + i;
            if (reg >= 0xF000 && reg <= 0xFBFF) FAIL("the ring writes register 0x%X", reg);
            if (reg == 0x38 && d[i] != 0) FAIL("the ring writes the interrupt mask 0x%X", d[i]);
            if (reg < 0x10000) GPU(reg) = d[i];
        } else switch (h >> 16 & 0x7F) {
        case 0x46: if (n >= 4) { PULONG at = Walk(0, 0x28, (ULONGLONG)d[2] << 32 | d[1]); if (at == NULL) FAIL("a fence goes to %08x%08x, which is not mapped", d[2], d[1]); *at = d[3]; g_HmFences++; } break;
        case 0x66: if (d[0] == 0 && g_ZapAuth) { GPU(0xF400) = 0; g_HmSecure = FALSE; } break;
        default: break;
        }
    }
    GPU(0x806) = g_Rptr;
    { PULONG at = Walk(0, 0x28, (ULONGLONG)GPU(0x805) << 32 | GPU(0x804)); if (at != NULL) *at = g_Rptr; }
}

/* ---- the GMU: the two queues of HFI ---- */
static PULONG Q(ULONG iova) { PULONG p = Walk(1, 0x20, iova); if (p == NULL) FAIL("the GMU cannot read its queue at %08x", iova); return p; }
ULONG g_HmLineTop = 1, g_HmLines, g_HmLine, g_HmGmu, g_HmGmuFrom, g_HmGmuDelayUs, g_HmGmuCount, g_HmPllTimes = 1, g_HmPllKhz, g_HmPllFrom, g_HmPllCount;
static BOOLEAN In(ULONG n, ULONG from, ULONG count) { return n >= from && (count == 0 || n - from < count); }
static VOID Put(ULONG header, ULONG a, ULONG b)         /* one message into the answer queue, of as many words as its header says */
{
    PULONG q1 = Q(0x60006000) + 18, d = Q(q1[1]); ULONG n = header >> 8 & 0xFF, i, w = q1[11];
    for (i = 0; i < (n + 3 & ~3u); i++) d[(w + i) & 1023] = i == 0 ? header : i == 1 ? a : i == 2 ? b : 0;
    q1[11] = (w + (n + 3 & ~3u)) & 1023;
}
static VOID Answer(ULONG h, ULONG act)
{
    ULONG i; const ULONG ack = 0x00010000u | 4 << 8 | (h & 0xFF), foreign = 4 << 8 | 0x55;
    if (act == GmuSilent) return;
    if (act == GmuForeign || act == GmuForeignOnly) Put(foreign, h, 0);     /* the header of our message in it too: only its type says that it is no answer */
    if (act == GmuForeignLong) Put(0x00020000u | 19 << 8 | 0x55, h, 7);
    if (act == GmuFlood) for (i = 0; i < 40; i++) Put(foreign, i, 0);
    if (act == GmuError || act == GmuErrorAck) Put(0x00010000u | 4 << 8 | 100, h, 0);      /* looks like a good answer but for its number */
    if (act == GmuShort) Put(1 << 8 | 0x55, 0, 0);
    if (act == GmuStale) Put(ack, h - (1u << 20), 0);
    if (act == GmuForeignOnly || act == GmuError) return;
    Put(ack, h, act == GmuNo ? 5 : 0);
}
VOID HmCpGoes(VOID) { g_HmCpHangs = FALSE; Cp(); }
static VOID Hfi(VOID)
{
    PULONG q0 = Q(0x60006000) + 6; FK_HFI *m; ULONG h, i; static ULONG khz[16];
    if (!g_GmuRuns || !Routed(5, 0x400, 1)) return;
    while (q0[10] != q0[11]) {
        PULONG d = Q(q0[1]); h = d[q0[10]];
        if (g_FkHfiCount == RTL_NUMBER_OF(g_FkHfi)) FAIL("too many messages to the GMU");
        m = &g_FkHfi[g_FkHfiCount++]; m->Id = h & 0xFF; m->Words = (h >> 8 & 0xFF) - 1;
        for (i = 0; i < m->Words && i < 160; i++) m->Word[i] = d[(q0[10] + 1 + i) & 1023];
        if (m->Id == 4) { for (i = 0; i < 16; i++) khz[i] = m->Word[4 + 3 * i]; g_HmLines = m->Word[0]; if (g_HmLines < 2 || g_HmLines > g_HmLineTop + 1) FAIL("the GMU is told %u clock lines", g_HmLines); }
        if (m->Id == 30) { if (m->Words != 3 || m->Word[1] == 0 || m->Word[1] >= g_HmLines || m->Word[1] > g_HmLineTop || m->Word[2] != 0) FAIL("a vote for clock line %u and memory line %u goes to the GMU, which knows %u lines", m->Word[1], m->Word[2], g_HmLines); g_HmLine = m->Word[1];
            { ULONG k = g_HmPllTimes * (g_HmPllKhz != 0 && In(g_FkHfiCount - 1, g_HmPllFrom, g_HmPllCount) ? g_HmPllKhz : khz[g_HmLine]); CC(0) = 0xD9000005; CC(4) = k / 19200; CC(0x40) = (ULONG)((k % 19200) * 65536ull / 19200); } }        /* PLL0 is locked, as on the tablet; that it runs at 1 x the clock is an assumption of this model.  PLL1 is off */
        q0[10] = (q0[10] + ((h >> 8 & 0xFF) + 3 & ~3u)) & 1023;
        if (m->Id == 33) {              /* PREP_SLUMBER: GX goes off, also when the answer does not come */
            if (m->Words != 2 || m->Word[0] != 0 || m->Word[1] != 0) FAIL("PREP_SLUMBER with %u words, %u %u", m->Words, m->Word[0], m->Word[1]);
            g_Slept = TRUE; CC(0x100C) &= 0x7FFFFFFF; CC(0x1010) = 1u << 15; if (g_HmFault == HmCxBusy) GMU(0x24C30) = 1u << 23;
            if (GMU(0x14100) & 1) { GMU(0x24C30) = 1u << 23; Answer(h, GmuNo); continue; }     /* its power counter still counts: the GMU is busy and does not go to sleep.  Linux only says "busy"; the answer is an assumption of this model */
        } else if (g_Slept) FAIL("message %u to the GMU after PREP_SLUMBER", m->Id);
        Answer(h, In(g_FkHfiCount - 1, g_HmGmuFrom, g_HmGmuCount) ? g_HmGmu : GmuGood);
    }
}

/* ---- registers ---- */
ULONGLONG g_HmStuckFrom, g_HmStuckTo; ULONG g_HmStuckValue;
ULONGLONG HmRead(ULONGLONG pa, ULONG bytes)
{
    ULONG o, b;
    if (bytes == 8) return HmRead(pa, 4) | HmRead(pa + 4, 4) << 32;
    b = At(pa, 4, &o);
    if (bytes != 4 || (o & 3)) FAIL("a register is read with %u bytes", bytes);
    if (g_HmFault == HmCxBack && g_CxOffAt != 0 && FkNow() - g_CxOffAt > 2 * 10000000ull) { CC(0x106C) |= 1u << 31; CC(0x1540) |= 1u << 31; }   /* somebody switches CX on, 2 s later */
    NeedsPower(b, o, "read");
    if (pa >= g_HmStuckFrom && pa < g_HmStuckTo) return g_HmStuckValue;
    if (kBlock[b].Reg == g_Ts[0]) return o == 0xA0 + 4 * 15 ? g_HmTemp[0] : 0;
    if (kBlock[b].Reg == g_Ts[1]) return o == 0xA0 + 4 * 8 ? g_HmTemp[1] : 0;
    if (kBlock[b].Reg == g_Intf) return Line();
    if (kBlock[b].Reg == g_Gmu && o == 0x14220) return (ULONG)(FkNow() * 192 / 100);
    if (kBlock[b].Reg == g_Gmu && o == 0x14224) return FkNow() * 192 / 100 >> 32;
    if (kBlock[b].Reg == g_Gpu && o == 0x210 * 4) return g_Rptr == (GPU(0x807) & 8191) ? 0 : 1;
    return kBlock[b].Reg[o / 4];
}
static VOID Clock(PULONG r, ULONG v) { *r = (v & 1) ? v & 0x7FFFFFFF : v | 0x80000000; }
VOID HmWrite(ULONGLONG pa, ULONGLONG v64, ULONG bytes)
{
    ULONG o, b, v = (ULONG)v64;
    if (bytes == 8) { HmWrite(pa, v, 4); HmWrite(pa + 4, v64 >> 32, 4); return; }
    b = At(pa, 4, &o);
    if (bytes != 4 || (o & 3)) FAIL("a register is written with %u bytes", bytes);
    if (!kBlock[b].Write) FAIL("0x%X is written to 0x%llx, which is only for reading", v, pa);
    if (g_FkWriteCount == RTL_NUMBER_OF(g_FkWrites)) FAIL("too many writes");
    { FK_WRITE *w = &g_FkWrites[g_FkWriteCount++]; w->Pa = pa; w->Value = v; w->Time = FkNow(); w->Bytes = 4; w->Thread = FkMe(); }
    NeedsPower(b, o, "written");
    if (g_HmNewWrite != NULL && NewWrite(b, o, v)) g_HmNewWrite(pa, v);
    if (kBlock[b].Reg == g_Gcc) {
        if (o == 0x52000) { if (v != (GCC(o) | 0x10000)) FAIL("the clock votes of GCC become 0x%X", v); GCC(o) = v; return; }
        if (o != 0x71004 && o != 0x7100C && o != 0x71018 && o != 0x71154) FAIL("0x%X is written to GCC + 0x%X", v, o);
        Clock(&GCC(o), v); return;
    }
    if (kBlock[b].Reg == g_Gpu) {
        ULONG dw = o / 4;
        if (dw >= 0xF000 && dw <= 0xFBFF) FAIL("0x%X is written to GPU register 0x%X (secure block)", v, dw);
        if (dw == 0x38) { if (v != 0) FAIL("the interrupt mask of the GPU becomes 0x%X", v); g_HmWrites38++; }
        GPU(dw) = v;
        if (dw == 0x3C45) GPU(0x3C46) = v & ~(g_HmFault == HmBusClientsStand ? 1u : g_HmFault == HmBusAllStands ? 2u : 0u);
        if (dw == 0x43 && v == 1) { GPU(0x808) = 0; g_Rptr = 0; GPU(0x806) = 0; }
        if (dw == 0x807 || dw == 0x808) Cp();
        return;
    }
    if (kBlock[b].Reg == g_Smmu) {
        ULONG n = o >> 2 & 0xFF;
        if (o < 0x8000 && !((o >= 0x800 && o < 0x814) || (o >= 0xC00 && o < 0xC14) || (o >= 0x1000 && o < 0x1008) || (o >= 0x1800 && o < 0x1808)))
            FAIL("0x%X is written to the global register 0x%X of the GPU's SMMU (%u)", v, o, n);
        if (o >= 0xA000) FAIL("0x%X is written to bank %u of the GPU's SMMU", v, (o >> 12) - 8);
        SM(o) = v; return;
    }
    if (kBlock[b].Reg == g_Gmu) {
        ULONG c = o - 0x26000;
        if (o >= 0x26000) {
            if (c == 0x106C) {
                if (v & 1) {
                    if (CC(0x100C) >> 31 || (CC(0x1508) & 1) == 0) FAIL("CX goes off before GX and its clamp"); if (!g_RscSleeps) FAIL("CX goes off while the RSC is awake"); if (g_GmuRuns) FAIL("CX goes off under a running GMU");
                    if ((CC(0x5000) | CC(0x1078) | CC(0x1098) | CC(0x109C) | GCC(0x7100C) | GCC(0x71018) | GCC(0x71154)) & 1) FAIL("CX goes off with a clock on");
                    if (g_HmFault == HmCxStays) { CC(c) = v; CC(0x1540) = 0x80000000; return; }
                    g_CxOffAt = FkNow();
                }
                CC(c) = (v & 1) ? v & 0x7FFFFFFF : v | 0x80000000; CC(0x1540) = g_HmFault == HmNoSign ? 0 : CC(c) & 0x80000000; return;
            }
            if (c == 0x100C) {
                if ((v & 1) == 0 || g_GmuRuns || !g_Slept) FAIL("0x%X is written to GX", v);
                CC(c) = g_HmFault == HmGxStays ? v | 0x80000000 : v & 0x7FFFFFFF; CC(0x1010) = g_HmFault == HmGxStays ? 1u << 16 : 1u << 15; return;
            }
            if (c == 0x1508) { if ((v & 1) == 0 || CC(0x100C) >> 31) FAIL("the clamp 0x%X", v); CC(c) = v; return; }
            if (c == 0x1120) { CC(c) = v & ~1u; return; }
            if (c == 0x5000 || c == 0x107C || c == 0x1078 || c == 0x1004 || c == 0x109C || c == 0x1098) { Clock(&CC(c), v); return; }
            if (c != 0x1124) FAIL("0x%X is written to GPUCC + 0x%X", v, c);
            CC(c) = v; return;
        }
        if (o == 0x14650) {
            if ((v & 1) && g_HmGmuDelayUs != 0 && g_FkHfiCount >= g_HmGmuFrom) { g_HfiDue = FkNow() + 10ull * g_HmGmuDelayUs; g_HmGmuBusy = TRUE; } else if (v & 1) Hfi();
            if (v & 1u << 30) { GMU(0x14648) |= 1u << 31; CC(0x100C) |= 1u << 31; CC(0x1010) = 1u << 16; }
            if (v & 1u << 31) { if (g_HmFault == HmGmuNotIdle) { GMU(0x143B0) = 1; g_GxGone = TRUE; CC(0x1010) = 1u << 15; } }     /* the request is taken back; at idle level "active" GX stays on */
            return;
        }
        if (o == 0x14644) { GMU(0x14648) &= ~v; return; }
        GMU(o) = v;
        if (o == 0x24C1C) {             /* the first start asks nothing of the RSC; the stop with power off sends it to sleep */
            if (v > 1 || !g_Slept) FAIL("0x%X is asked of the RSC", v);
            if (v == 1 && g_HmFault != HmRscAwake) { g_RscSleeps = TRUE; g_Rscc[0x10 / 4] |= 1u << 16; }
        }
        if (((o >= 0x3000 && o < 0x7000) || (o >= 0x7000 && o < 0xB000)) && (GMU(0x143C4) != 1 || GMU(0x143C0) != 1 || GMU(0x14730) != 1))
            FAIL("firmware goes into the GMU (0x%X) before 0x143C4, 0x143C0 and 0x14730 are 1", o);
        if (o == 0x14618 && (v & 1)) GMU(0x14600) = 1;
        if (o == 0x14000) { g_GmuRuns = (v & 1) == 0; if (g_GmuRuns && Routed(5, 0x400, 1)) GMU(0x14070) = 0xBABEFACE; }
        return;
    }
    kBlock[b].Reg[o / 4] = v;
}

/* ---- TrustZone ---- */
ULONG g_HmSmcNo;
VOID A740SmcCall(ULONGLONG r[8])
{
    FK_SMC *s = &g_FkSmc[g_FkSmcCount++]; ULONG i;
    if (g_FkSmcCount > RTL_NUMBER_OF(g_FkSmc)) FAIL("too many calls to TrustZone");
    for (i = 0; i < 8; i++) s->Regs[i] = r[i];
    s->WritesBefore = g_FkWriteCount;
    if (g_FkSmcCount == g_HmSmcNo) { r[0] = (ULONGLONG)-4; r[1] = 0; return; }
    switch ((ULONG)r[0]) {
    case 0x42000601: if (r[2] != 0x02000C1B) FAIL("TrustZone is asked about call %llx", r[2]); r[0] = 0; r[1] = 1; return;
    case 0x42000C1B: if (!Routed(0, 0x401, 0) || r[2] != 0xFFFF0000) FAIL("the aperture call with %llx, before the GPU has bank 0", r[2]); g_Aperture = TRUE; r[0] = r[1] = 0; return;
    case 0x42000201: if (r[2] != 13 || FkPaToVa(r[3]) == NULL) FAIL("PAS_INIT %llx %llx", r[2], r[3]); r[0] = r[1] = 0; return;
    case 0x42000202: if (r[2] != 13 || r[3] != 0x8681A000 || r[4] == 0 || r[4] > 0x2000) FAIL("PAS_MEM %llx %llx %llx", r[2], r[3], r[4]); r[0] = r[1] = 0; return;
    case 0x42000205: if (r[2] != 13) FAIL("PAS_AUTH %llx", r[2]); g_ZapAuth = g_Aperture; r[0] = r[1] = 0; return;
    default: FAIL("call %llx to TrustZone", r[0]);
    }
}

/* ---- at the start ---- */
static ULONG g_DbEntries, g_DbData;
static VOID Db(PCSTR name, ULONG addr, const VOID *data, USHORT bytes)
{
    PUCHAR e = g_CmdDb + 144 + 24 * g_DbEntries++; ULONG i;
    for (i = 0; i < 8 && name[i] != 0; i++) e[i] = (UCHAR)name[i];
    *(PULONG)(e + 16) = addr; *(PUSHORT)(e + 20) = bytes; *(PUSHORT)(e + 22) = (USHORT)g_DbData;
    RtlCopyMemory(g_CmdDb + 144 + 0x1000 + g_DbData, data, bytes); g_DbData += bytes;
}
VOID HmBoot(VOID)
{
    static const USHORT gfx[16] = { 0, 48, 64, 128, 144, 192, 224, 256, 320, 384, 416 }, cx[16] = { 0, 16, 64, 128, 192, 256, 320, 384, 416 }, mx[16] = { 0, 16, 128, 192, 224, 256, 320, 384, 416 };
    static const UCHAR bcm[8] = { 0, 9, 0x3D, 0, 0x40, 0, 1, 0 }; ULONG i;
    g_CmdDb = (PUCHAR)VirtualAlloc(NULL, 0x20000, 0x3000, PAGE_READWRITE); g_Zap = (PUCHAR)VirtualAlloc(NULL, 0x2000, 0x3000, PAGE_READWRITE); g_Fb = (PUCHAR)VirtualAlloc(NULL, 7200 * 2880, 0x3000, PAGE_READWRITE);
    if (g_CmdDb == NULL || g_Zap == NULL || g_Fb == NULL) FAIL("no memory");
    for (i = 0; i < 7200 * 2880 / 4; i++) ((PULONG)g_Fb)[i] = 0xFF204060;
    g_CmdDb[4] = 0xDB; g_CmdDb[5] = 0x30; g_CmdDb[6] = 0x03; g_CmdDb[7] = 0x0C;
    Db("cx.lvl", 0x30000, cx, 32); Db("mx.lvl", 0x30010, mx, 32); Db("gfx.lvl", 0x30050, gfx, 32);
    Db("MC0", 0x50000, bcm, 8); Db("SH0", 0x50004, bcm, 8); Db("ACV", 0x5007C, bcm, 8); Db("SN11", 0x500A4, bcm, 8);
    *(PUSHORT)(g_CmdDb + 8) = 3; *(PUSHORT)(g_CmdDb + 10) = 0; *(PUSHORT)(g_CmdDb + 12) = 0x1000; *(PUSHORT)(g_CmdDb + 14) = (USHORT)g_DbEntries;
    GCC(0) = 0xC0000000; GCC(0x71004) = GCC(0x7100C) = GCC(0x71018) = GCC(0x71154) = 0x80000000; GCC(0x52000) = 0x02004001;
    CC(0x106C) = 1; CC(0x5000) = CC(0x107C) = CC(0x1078) = CC(0x1004) = CC(0x109C) = CC(0x1098) = 0x80000000; CC(0x10) = CC(0x110) = 0x805;     /* USER_CTL_U of both PLLs, as the tablet showed it */
    SM(0) = 0x00200406; SM(0x20) = 5; SM(0x24) = 0x20000006; GMU(0x14000) = 1; GPU(0xF400) = 1; GPU(0xF810) = 0;
    g_Rscc[0x346] = g_Rscc[0x3EE] = g_Rscc[0x496] = g_Rscc[0x53E] = 1;     /* no vote of the GMU under way */
}
