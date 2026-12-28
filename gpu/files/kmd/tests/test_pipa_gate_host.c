/* test_pipa_gate_host.c - src/pipa.c and src/pipa_policy.h as they are, against pipa_fake_kernel.h.
 * Every expected number is written here a second time, from plans/thirdstack-writes-20261224.md and Linux, not read from the driver. */
#include "pipa_fake_kernel.h"
#include "../src/pipa_policy.h"

/* The firmware is not in git.  pipa.c gets the lengths of the real files and the sums of three made-up ones (from hashlib). */
static const PIPA_FILE g_TestFiles[3] = {
    { L"a650_gmu.bin", 41548u, { 0x41, 0x94, 0x15, 0x34, 0xad, 0x9d, 0x6a, 0xe9, 0x30, 0xb3, 0x13, 0xfd, 0xf5, 0x42, 0x2e, 0x6b, 0xfe, 0x99, 0x5d, 0xfb, 0x11, 0xf0, 0x7f, 0xf8, 0xe0, 0xb6, 0x55, 0xa0, 0x22, 0xe7, 0x3a, 0x84 } },
    { L"a650_sqe.fw", 31964u, { 0x04, 0x36, 0x53, 0x36, 0x1d, 0x71, 0x51, 0x54, 0xb6, 0x30, 0x4e, 0x7f, 0xca, 0x23, 0x83, 0xcc, 0x67, 0x84, 0x45, 0x7d, 0x4d, 0xab, 0x49, 0x27, 0x05, 0xef, 0xdc, 0x2d, 0x1e, 0x3d, 0x44, 0x6e } },
    { L"a650_zap.elf", 13964u, { 0x61, 0x68, 0x65, 0x1d, 0x0c, 0x6a, 0x94, 0x82, 0xf1, 0x2c, 0xea, 0x71, 0xb8, 0xe3, 0x28, 0x1f, 0x90, 0x09, 0xfe, 0x45, 0x9f, 0x00, 0xe5, 0xb6, 0x4a, 0xbd, 0x93, 0x37, 0x2f, 0xe9, 0x7d, 0xef } },
};
#define g_PipaFiles g_TestFiles
#include "../src/pipa.c"
#undef g_PipaFiles

#define SERVICE L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\Adreno650"
#define PARAMS SERVICE L"\\Parameters"
#define ELISH L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Services\\elishrgpu"
#define NT L"\\Registry\\Machine\\SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion"
#define FOLDER L"\\SystemRoot\\System32\\DriverStore\\FileRepository\\adreno650.inf_arm64_0123456789abcdef\\"
#define STEPS L"\\SystemRoot\\adreno650-step.txt"
#define ARMED 0x54503101u
#define APERTURE 0x42000C1Bu
#define NOBODY 0xFFFFFFFFu

static UNICODE_STRING g_Path;
static UCHAR g_Buffer[65536];

static UCHAR FileByte(unsigned which, unsigned i) { return (UCHAR)(i * 31 + (i >> 8) * 7 + which * 13); }

/* a tablet that is ready for one start: driver installed, permission given, on the disk */
static void Fresh(const char *name)
{
    snprintf(g_Case, sizeof(g_Case), "%s", name);
    for (int i = 0; i < FkFiles; i++) g_File[i].There = 0;
    memset(&g_Memory, 0, sizeof(g_Memory));
    FK_KEY *k = FkNewKey(&g_Memory, SERVICE);
    FkPutDword(k, L"Start", 3);
    static const WCHAR image[] = L"System32\\DriverStore\\FileRepository\\adreno650.inf_arm64_0123456789abcdef\\Adreno650.sys";
    FkPut(k, L"ImagePath", REG_EXPAND_SZ, image, sizeof(image));
    k = FkNewKey(&g_Memory, PARAMS);
    FkPutDword(k, L"Armed", ARMED); FkPutDword(k, L"Aperture", APERTURE); FkPutDword(k, L"LoadStatus", 0);     /* 0: of a start before */
    FkNewKey(&g_Memory, NT);
    FkFlush();
    for (unsigned w = 0; w < 3; w++) {
        WCHAR p[200]; RtlStringCbPrintfW(p, sizeof(p), L"%ws%ws", FOLDER, g_TestFiles[w].Name);
        FK_FILE *f = FkNewFile(p); f->Size = g_TestFiles[w].Length;
        for (unsigned i = 0; i < f->Size; i++) f->Data[i] = FileByte(w, i);
    }
    g_Call = g_FailAt = g_CutAt = 0; g_FlushFails = g_NoRam = g_Unflushed = 0; g_LieName = g_NoWriteName = NULL;
    g_MapCount = g_SmcCount = g_SmcInterrupts = 0; g_SmcAnswer = 0; memset(&g_Object, 0, sizeof(g_Object));
    g_Now = 200ull * 10000000ull;
    memset(g_Ram, 0, sizeof(g_Ram));
    g_Ram[0].BaseAddress.QuadPart = 0x80C00000ll; g_Ram[0].NumberOfBytes.QuadPart = 0x05000000ll;
    g_Ram[1].BaseAddress.QuadPart = 0xA0000000ll; g_Ram[1].NumberOfBytes.QuadPart = 0x100000000ll;
    if (g_StepText) free(g_StepText);
    g_StepText = NULL; g_StepUsed = g_StepCount = 0; g_Handles = g_Pools = 0;       /* the image is new in memory */
    g_Allowed = g_Aperture = g_Claimed = FALSE; g_DeadWhy = 0; memset(g_Service, 0, sizeof(g_Service));
    RtlInitUnicodeString(&g_Path, SERVICE);
}
static BOOLEAN Load(void) { return PipaLoadGuard(&g_Path); }
static ULONG Mem(const WCHAR *path, const WCHAR *name) { return FkDword(&g_Memory, path, name); }
static ULONG Dsk(const WCHAR *path, const WCHAR *name) { return FkDword(&g_Disk, path, name); }
static void UsedUp(void)
{
    CHECK(Dsk(SERVICE, L"Start") == 4);
    CHECK(Dsk(PARAMS, L"Armed") == 0);
    CHECK(Dsk(PARAMS, L"Aperture") == 0);
}
static PVOID Map(ULONGLONG pa, SIZE_T size) { PHYSICAL_ADDRESS a; a.QuadPart = (LONGLONG)pa; return PipaMap(a, size, PAGE_READWRITE | PAGE_NOCACHE); }
static BOOLEAN Smc(ULONGLONG fid, ULONGLONG info, ULONGLONG a0, ULONGLONG a1, ULONGLONG a2)
{
    ULONGLONG r[8] = { fid, info, a0, a1, a2, 0, 0, 0 };
    return PipaSmc(r);
}
/* what a refused load must not be able to do */
static void NothingPossible(void)
{
    unsigned maps = g_MapCount, calls = g_SmcCount;
    CHECK(!PipaGpuClaim() && !PipaMayHaveAperture() && !PipaStage(PipaStStart));
    CHECK(Map(0x03D00000, 0x1000) == NULL && PipaMapGcc() == NULL && !Smc(0x42000C1B, 4, 0xFFFF0000, 0, 0) && !Smc(0x42000205, 1, 13, 0, 0));
    CHECK(g_MapCount == maps && g_SmcCount == calls && FkKey(&g_Memory, SERVICE L"\\GpuStartedThisBoot") == NULL);
}

/* ---- the tables ---- */
static const struct { ULONGLONG From, To; int Access; } g_Want[] = {
    { 0x00100000, 0x00180000, 3 }, { 0x03D00000, 0x03D40000, 2 }, { 0x03D6A000, 0x03D9A000, 2 }, { 0x03DA0000, 0x03DC0000, 2 },
    { 0x03DE0000, 0x03DF0000, 2 }, { 0x0B290000, 0x0B2A0000, 2 }, { 0x8681A000, 0x8681C000, 2 }, { 0x9C000000, 0x9E400000, 2 },
    { 0x80860000, 0x80880000, 1 }, { 0x0C263000, 0x0C264000, 1 }, { 0x0C265000, 0x0C266000, 1 }, { 0x0AE6B800, 0x0AE6C800, 1 },
};
static int WantAccess(ULONGLONG from, ULONGLONG to)
{
    for (unsigned i = 0; i < sizeof(g_Want) / sizeof(g_Want[0]); i++) if (from >= g_Want[i].From && to <= g_Want[i].To) return g_Want[i].Access;
    return 0;
}
static void Addresses(void)
{
    static const ULONGLONG never[] = { 0x15000000, 0x18220000, 0x18591000, 0x18592000, 0x18593000, 0x17A00000, 0x0AE00000, 0x0AE94000, 0x0AF00000,
                                       0x00A80000, 0x25000000, 0x088E8000, 0x0C440000, 0x18321000, 0x80000000, 0xA0000000 };
    snprintf(g_Case, sizeof(g_Case), "addresses");
    for (ULONGLONG pa = 0; pa < 0x100000000ull; pa += 0x800) {
        CHECK(PipaAccessOf(pa, 0x800) == WantAccess(pa, pa + 0x800));
        CHECK(PipaAccessOf(pa, 0x1000) == WantAccess(pa, pa + 0x1000));
    }
    for (unsigned i = 0; i < sizeof(g_Want) / sizeof(g_Want[0]); i++) {
        ULONGLONG from = g_Want[i].From, size = g_Want[i].To - from;
        CHECK(PipaAccessOf(from, size) == g_Want[i].Access && PipaAccessOf(from + size - 1, 1) == g_Want[i].Access);
        CHECK(!PipaAccessOf(from, size + 1) && !PipaAccessOf(from - 1, 2) && !PipaAccessOf(from - 1, size) && !PipaAccessOf(from + size - 1, 2));
        CHECK(!PipaAccessOf(from, 0) && !PipaAccessOf(from + size, 0) && !PipaAccessOf(from + 1, size) && !PipaAccessOf(from, ~0ull));
        CHECK(!PipaAccessOf(from + 0x100000000ull, 4) && !PipaAccessOf(from + 4, 0ull - 4));
    }
    for (unsigned i = 0; i < sizeof(never) / sizeof(never[0]); i++) CHECK(!PipaAccessOf(never[i], 4) && !PipaAccessOf(never[i], 0x1000));
    CHECK(!PipaAccessOf(~0ull - 0xFFF, 0x1000) && !PipaAccessOf(~0ull - 0xFFF, 0x2000) && !PipaAccessOf(0, ~0ull));
}
static void Calls(void)
{
    snprintf(g_Case, sizeof(g_Case), "calls to TrustZone");
    for (ULONGLONG low = 0; low < 0x10000; low++) {
        ULONGLONG fid = 0x42000000 + low; int any = 0;
        static const ULONGLONG a0[] = { 0, 13, 0xFFFF0000, 0x02000C1B, 0x42000C1B, 1, 0xFFFF0001, 14 };
        for (unsigned i = 0; i < 8; i++) any |= PipaSmcAllowed(fid, a0[i], 0x8681A000, 0x2000);
        CHECK(any == (fid == 0x42000C1B || fid == 0x42000201 || fid == 0x42000202 || fid == 0x42000205 || fid == 0x42000601));
        CHECK(!PipaSmcAllowed(0xC2000000 + low, 13, 0x8681A000, 0x2000) && !PipaSmcAllowed(0x02000000 + low, 13, 0x8681A000, 0x2000));
        CHECK(!PipaSmcAllowed(0x142000000 + low, 13, 0x8681A000, 0x2000));
    }
    for (ULONGLONG a = 0; a < 64; a++) {
        CHECK(PipaSmcAllowed(0x42000205, a, 0, 0) == (a == 13) && PipaSmcAllowed(0x42000201, a, 0x90000000, 0) == (a == 13));
        CHECK(PipaSmcAllowed(0x42000202, a, 0x8681A000, 0x2000) == (a == 13));
        CHECK(!PipaSmcAllowed(0x42000C1B, a, 0, 0) && !PipaSmcAllowed(0x42000C1B, 0xFFFF0000 + a + 1, 0, 0) && !PipaSmcAllowed(0x42000601, a, 0, 0));
    }
    CHECK(PipaSmcAllowed(0x42000C1B, 0xFFFF0000, 0, 0) && PipaSmcAllowed(0x42000601, 0x02000C1B, 0, 0));
    CHECK(!PipaSmcAllowed(0x42000C1B, 0x1FFFF0000, 0, 0) && !PipaSmcAllowed(0x42000601, 0x42000C1B, 0, 0) && !PipaSmcAllowed(0x42000601, 0x02000206, 0, 0));
    CHECK(!PipaSmcAllowed(0x42000201, 13, 0, 0));
    CHECK(PipaSmcAllowed(0x42000202, 13, 0x8681A000, 1) && !PipaSmcAllowed(0x42000202, 13, 0x8681A000, 0) && !PipaSmcAllowed(0x42000202, 13, 0x8681A000, 0x2001));
    CHECK(!PipaSmcAllowed(0x42000202, 13, 0x8681B000, 0x1000) && !PipaSmcAllowed(0x42000202, 13, 0x86819000, 0x1000) && !PipaSmcAllowed(0x42000202, 13, 0, 0x2000));
}
static unsigned Rnd(void) { static unsigned x = 12345; x ^= x << 13; x ^= x >> 17; x ^= x << 5; return x; }
static int Meets(unsigned smr, unsigned id, unsigned mask)          /* is there one stream that both would match? */
{
    if (!(smr >> 31)) return 0;
    for (unsigned s = 0; s < 0x8000; s++) if (!((s ^ id) & ~mask & 0x7FFF) && !((s ^ smr) & ~(smr >> 16) & 0x7FFF)) return 1;
    return 0;
}
static void Smmu(void)
{
    snprintf(g_Case, sizeof(g_Case), "SMMU");
    CHECK(PIPA_SMMU_SMR(3) == 0x80C && PIPA_SMMU_S2CR(3) == 0xC0C && PIPA_SMMU_CBAR(1) == 0x1004 && PIPA_SMMU_CBA2R(1) == 0x1804 && PIPA_SMMU_BANKS == 0x8000);
    CHECK(PIPA_BANK_GPU == 0 && PIPA_BANK_GMU == 1 && PIPA_SMR_GMU == 0x84000005 && PIPA_SMR_GPU == 0x84010000 && PIPA_TCR_CLOSED == 0x00800080);
    CHECK(!PipaSmrCovers(0x7FFFFFFF, 0, 0x401) && !PipaSmrCovers(0x7FFFFFFF, 5, 0x400) && PipaSmrCovers(0xFFFFFFFF, 5, 0x400));
    for (int i = 0; i < 300; i++) {
        unsigned smr = (Rnd() & (i & 1 ? 0x80070007u : 0xFFFFFFFFu)) | (i % 5 ? 0x80000000u : 0), id = Rnd() & 7, mask = Rnd() & 0x403;
        CHECK(PipaSmrCovers(smr, id, mask) == Meets(smr, id, mask));
        CHECK(PipaSmrCovers(smr, 5, 0x400) == Meets(smr, 5, 0x400) && PipaSmrCovers(smr, 0, 0x401) == Meets(smr, 0, 0x401));
    }
    for (int i = 0; i < 3000; i++) {
        unsigned smr[8], n = Rnd() % 9, gmu = 99, gpu = 99, a = 99, b = 99, want = 0;
        for (unsigned j = 0; j < n; j++) {
            unsigned kind = Rnd() % 8;
            smr[j] = kind < 4 ? 0x80000000u | (Rnd() & 0x07FF07FF) | 0x800 : kind < 7 ? Rnd() & 0x7FFFFFFF : i % 7 ? 0 : 0x80000000u | (Rnd() & 0x04050405);
            if (!(smr[j] >> 31)) { if (a == 99) a = j; else if (b == 99) b = j; }
            else if (!want && Meets(smr[j], 5, 0x400)) want = 2;
            else if (!want && Meets(smr[j], 0, 0x401)) want = 3;
        }
        if (!want && b == 99) want = 1;
        CHECK((unsigned)PipaRoutePlan(smr, n, &gmu, &gpu) == want);
        if (!want) CHECK(gmu == a && gpu == b);
    }
}
/* a6xx_gmu_rpmh_arc_votes_init of Linux, written from its text */
static unsigned LinuxVote(const unsigned short *pri, int np, const unsigned short *sec, int ns, unsigned level)
{
    int p = -1, s = 0;
    for (int j = 0; j < np && p < 0; j++) if (pri[j] >= level) p = j;
    if (p < 0) return ~0u;
    for (int j = 0; j < ns; j++) { if (sec[j] >= level) { s = j; break; } if (sec[j]) s = j; }
    return ((unsigned)pri[p] << 16) | ((unsigned)s << 8) | (unsigned)p;
}
static void Votes(void)
{
    static const unsigned short cx[16] = { 0, 16, 64, 128, 192, 256, 320, 384, 416 }, mx[16] = { 0, 16, 128, 192, 224, 256, 320, 384, 416 },
                                gfx[16] = { 0, 48, 64, 128, 144, 192, 224, 256, 320, 384, 416 };        /* cmd-db of the tablet */
    snprintf(g_Case, sizeof(g_Case), "votes");
    /* a vote: a line from 1 to the one of this start, never above line 7 (670 MHz), bus line 0 only */
    for (unsigned m = 0; m < 12; m++) for (unsigned g = 0; g < 40; g++) for (unsigned b = 0; b < 40; b++)
        CHECK(PipaVoteAllowed(g, b, m) == (g >= 1 && g <= m && m <= 7 && b == 0));
    CHECK(!PipaVoteAllowed(257, 0, 5) && !PipaVoteAllowed(0x10001, 0, 5) && !PipaVoteAllowed(1, 0x100, 5) && !PipaVoteAllowed(1, 0x80000000u, 5));
    CHECK(!PipaVoteAllowed(6, 0, 5) && !PipaVoteAllowed(8, 0, 8) && !PipaVoteAllowed(1, 0, 8) && !PipaVoteAllowed(1, 0, 0xFFFFFFFFu) && PipaVoteAllowed(5, 0, 5) && PipaVoteAllowed(7, 0, 7));
    CHECK(PIPA_FREQ_KHZ == 305000 && PIPA_VOTE_GX_305 == 0x00400202 && PIPA_VOTE_CX_GMU == 0x00400202);
    /* MaxGpuLevel with SpeedBin: 2..5 as they are with any fuse; 6 and 7 only with fuse 1 or 2 (the owner read 2 in Fedora);
     * everything else (missing = 0, 1, 6 or 7 without such a fuse, 8 and more, rubbish) = 1 */
    for (unsigned w = 0; w < 600; w++) for (unsigned f = 0; f < 600; f++)
        CHECK(PipaMaxLevel(w, f) == (w >= 2 && w <= 5 ? w : (w == 6 || w == 7) && (f == 1 || f == 2) ? w : 1));
    for (unsigned w = 0; w < 600; w++) CHECK(PipaMaxLevel(w, 0xFFFFFFFFu) == (w >= 2 && w <= 5 ? w : 1) && PipaMaxLevel(w, 0x80000002u) == (w >= 2 && w <= 5 ? w : 1));
    CHECK(PipaMaxLevel(6, 0) == 1 && PipaMaxLevel(7, 0) == 1 && PipaMaxLevel(6, 3) == 1 && PipaMaxLevel(7, 3) == 1 && PipaMaxLevel(6, 4) == 1);
    CHECK(PipaMaxLevel(6, 1) == 6 && PipaMaxLevel(7, 1) == 7 && PipaMaxLevel(6, 2) == 6 && PipaMaxLevel(7, 2) == 7 && PipaMaxLevel(8, 2) == 1 && PipaMaxLevel(5, 3) == 5);
    CHECK(PipaMaxLevel(0xFFFFFFFFu, 2) == 1 && PipaMaxLevel(0x80000007u, 2) == 1 && PipaMaxLevel(0, 2) == 1 && PipaMaxLevel(1, 2) == 1 && PipaMaxLevel(2, 0) == 2);
    /* the table of lines: sm8250.dtsi gpu_opp_table, corners LOW_SVS 64, SVS 128, SVS_L0 144, SVS_L1 192, SVS_L2 224, NOM 256, NOM_L1 320;
     * the word of each line is what Linux computes on the cmd-db of the tablet */
    {
        static const unsigned khz[8] = { 0, 305000, 400000, 441600, 490000, 525000, 587000, 670000 }, corner[8] = { 0, 64, 128, 144, 192, 224, 256, 320 },
                              word[8] = { 0, 0x00400202, 0x00800203, 0x00900304, 0x00C00305, 0x00E00406, 0x01000507, 0x01400608 };
        CHECK(PIPA_LEVEL_TOP == 7 && PIPA_LEVEL_OPEN == 5 && sizeof(g_PipaLevels) / sizeof(g_PipaLevels[0]) == 8);
        for (unsigned i = 0; i < 8; i++) {
            CHECK(g_PipaLevels[i].Khz == khz[i] && g_PipaLevels[i].Corner == corner[i] && g_PipaLevels[i].Vote == word[i]);
            CHECK(i == 0 || (PipaArcVote(gfx, 16, mx, 16, corner[i]) == word[i] && LinuxVote(gfx, 16, mx, 16, corner[i]) == word[i]));
            CHECK(i == 0 || g_PipaLevels[i].Khz > g_PipaLevels[i - 1].Khz);
            CHECK(g_PipaLevels[i].Khz <= 670000);
        }
        CHECK(g_PipaLevels[1].Khz == PIPA_FREQ_KHZ && g_PipaLevels[1].Vote == PIPA_VOTE_GX_305 && g_PipaLevels[PIPA_LEVEL_OPEN].Khz == 525000);
    }
    /* mx is never below gx, whatever line */
    for (unsigned i = 1; i < 8; i++) CHECK(mx[(g_PipaLevels[i].Vote >> 8) & 0xFF] >= gfx[g_PipaLevels[i].Vote & 0xFF] && gfx[g_PipaLevels[i].Vote & 0xFF] == g_PipaLevels[i].Vote >> 16);
    /* StartGpuLevel: none is the ceiling up to 5 and line 1 with a higher one; else 1..5 up to the ceiling; else 1.  Never above 5 */
    for (unsigned m = 0; m < 40; m++) {
        for (unsigned w = 0; w < 600; w++) CHECK(PipaStartLevel(w, m) == (w >= 1 && w <= 5 && w <= m ? w : 1) && PipaStartLevel(w | 0x80000000u, m) == 1);
        CHECK(PipaStartLevel(0xFFFFFFFFu, m) == (m >= 1 && m <= 5 ? m : 1) && PipaStartLevel(0xFFFFFFFEu, m) == 1);
    }
    /* LevelAsk: every low half word, all present lines and ceilings, some last numbers; and foreign high halves */
    for (unsigned w = 0; w < 0x10000; w++) for (unsigned now = 1; now <= 7; now++) for (unsigned m = now; m <= 7; m++) for (unsigned last = 0; last < 256; last += 85) {
        unsigned n = w >> 8, l = w & 0xFF, gn = 9, gl = 9, r = PipaAskRead(0x4C560000u | w, last, now, m, &gn, &gl);
        unsigned want = n == 0 ? 10 : n <= last ? 11 : l != 1 && l != 5 && l != 6 && l != 7 ? 10 : l == 1 ? 0 : l > m ? 12 : (now < 5 ? l == 5 : l == now + 1) ? 0 : 13;
        CHECK(r == want && gn == n && gl == (want == 0 ? l : 0));
        CHECK(want != 0 || l == 1 || (l > now && l <= m && g_PipaLevels[l].Khz >= 525000));
    }
    for (unsigned h = 0; h < 0x10000; h++) { unsigned n, l; CHECK(h == 0x4C56 || PipaAskRead(h << 16 | 0x0105, 0, 1, 7, &n, &l) == 10); }
    /* PLL0 shows a line or it does not: every line at 1 and 2 times, never two lines at once */
    for (unsigned i = 1; i < 8; i++) for (unsigned x = 1; x <= 2; x++) {
        unsigned k = x * g_PipaLevels[i].Khz, pl = k / 19200, pa = (unsigned)((unsigned long long)(k % 19200) * 65536 / 19200);
        for (unsigned j = 1; j < 8; j++) CHECK(PipaPllIs(0xD9000005u, pl, pa, g_PipaLevels[j].Khz) == (i == j));
        CHECK(!PipaPllIs(0x59000005u, pl, pa, g_PipaLevels[i].Khz) && !PipaPllIs(0xD9000004u, pl, pa, g_PipaLevels[i].Khz) && !PipaPllIs(0u, pl, pa, g_PipaLevels[i].Khz));
    }
    CHECK(!PipaPllIs(0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 305000) && !PipaPllIs(0xD9000005u, 0, 0, 0) && !PipaPllIs(0xD9000005u, 0x805, 0, 305000));
    CHECK(PIPA_COOL == 700 && PIPA_COOL < PIPA_WARM);
    CHECK(PIPA_WARM == 800 && PIPA_HOT == 850 && PIPA_WARM < PIPA_HOT);
    /* what the watch says about the picture: black unless the GPU runs; off on purpose only when the GPU runs and Windows asked;
     * else a picture needs 41 of 4096 points */
    for (int run = 0; run < 2; run++) for (int off = 0; off < 2; off++) for (unsigned lit = 0; lit <= 4096; lit++)
        CHECK(PipaShowState(run, off, lit) == (!run ? 0 : off ? 2 : lit >= 41 ? 1 : 0));
    CHECK(PipaShowBlack == 0 && PipaShowPicture == 1 && PipaShowOff == 2 && PIPA_LIT_MIN == 41);
    CHECK(PipaShowState(0, 1, 4096) == PipaShowBlack && PipaShowState(1, 1, 0) == PipaShowOff && PipaShowState(1, 0, 40) == PipaShowBlack && PipaShowState(1, 0, 41) == PipaShowPicture);
    CHECK(PipaArcVote(gfx, 16, mx, 16, 64) == 0x00400202 && PipaArcVote(cx, 16, mx, 16, 48) == 0x00400202);
    for (int i = 0; i < 3000; i++) {
        unsigned short p[17] = {0}, s[17] = {0}; unsigned level = Rnd() % 480, np = 1 + Rnd() % 16, ns = 1 + Rnd() % 16, v = 0;
        for (unsigned j = 1; j < np; j++) p[j] = i % 3 ? (unsigned short)(v += 1 + Rnd() % 60) : 0;
        v = 0; for (unsigned j = 1; j < ns; j++) s[j] = i % 5 ? (unsigned short)(v += 1 + Rnd() % 60) : 0;
        for (unsigned j = np; j < 17; j++) p[j] = Rnd() & 1 ? 0xFFFF : 0;                      /* behind the end: must not be looked at */
        for (unsigned j = ns; j < 17; j++) s[j] = 0xFFFF;
        CHECK(PipaArcVote(p, np, s, ns, level) == LinuxVote(p, (int)np, s, (int)ns, level));
    }
}
static void Rest(void)
{
    static const struct { const wchar_t *Name; unsigned Length; const char *Sha; } want[3] = {
        { L"a650_gmu.bin", 41548, "df79fa8482fcc7587bb239b9c9e2b24bce4729893b990fe3f82b30da8175b01c" },
        { L"a650_sqe.fw", 31964, "c863ceac3a823af215205d7803776bfdc68098c2c2a5d2fd05b4aa77cd336b4b" },
        { L"a650_zap.elf", 13964, "5747e9d63a06703b9875347ffd1d01eff97d8353715ecdd613d6be8c76111813" } };
    static const struct { unsigned Length; const char *Sha; } sums[] = {
        { 0, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855" }, { 1, "6e340b9cffb37a989ca544e6bb780a2c78901d3fb33738768511a30617afa01d" },
        { 55, "27d3069ecafb8507f92fa750312a99afe0908525e67b2abe8942b51659945b1b" }, { 56, "3428ab653c0a1ac104ee80fd3bed55135da5556ca4c26da9c781ae56364a6969" },
        { 63, "b5ec25bd1c4b7c94c9ea9d235272e43f644f561d7c8c7e58ec5fa9aefe95ef07" }, { 64, "a08f82c23e6c13629d8e33d0d2a13005fb104363eb793b5e8842044951d27764" },
        { 65, "c0a0263ae1ab4e9dda9cd2ed6c44b23ee6ff75c90c640185f462fad7f24fcd6f" }, { 119, "b4639d08cdba917a7875088b4e05633a7812e14282482de937915c9799b17250" },
        { 120, "e4fce14f6aa99657bdffe9f1da59ce85f0398479e9af7e9de6ccf53e174447ab" }, { 128, "8bb5dfd6ac2a606ce25701c19ed1fe8fa3a1a7355cd7fe3445ac3e2cc7a45359" } };
    char hex[65]; UCHAR sum[32]; unsigned blind = 0;
    snprintf(g_Case, sizeof(g_Case), "registers, heat, panel, files");
    for (unsigned dw = 0; dw < 0x100000; dw++) CHECK(PipaGpuRegDenied(dw) == (dw >= 0xF000 && dw <= 0xFBFF));
    for (unsigned v = 0; v < 0x400000; v++) CHECK(PipaTempOf(v) == ((v >> 21) & 1 && (v & 0xFFF) >= 1 && (v & 0xFFF) <= 1250 ? (int)(v & 0xFFF) : 0x7FFF));   /* below 0: from 0x800 on */
    for (unsigned b = 22; b < 32; b++) CHECK(PipaTempOf(1u << b | 0x200000u | 500) == 500 && PipaTempOf(1u << b | 500) == 0x7FFF);     /* the high bits are not looked at */
    CHECK(PipaTempOf(0xFFFFF000u | 500) == 500 && PipaTempOf(0x00E00123u) == 291 && PipaTempOf(0xFFFFFFFEu) == 0x7FFF);
    CHECK(PipaTempOf(0xFFFFFFFFu) == 0x7FFF && PipaTempOf(0) == 0x7FFF && PipaTempOf(0x200000u | 500) == 500);
    CHECK(PIPA_HOT == 850 && PIPA_BLIND == 3 && PIPA_NO_TEMP == 0x7FFF);
    CHECK(PipaHeatJudge(849, &blind) == 0 && PipaHeatJudge(850, &blind) == PipaDeadHot && PipaHeatJudge(1500, &blind) == PipaDeadHot && PipaHeatJudge(-400, &blind) == 0);
    CHECK(!PipaHeatJudge(0x7FFF, &blind) && !PipaHeatJudge(0x7FFF, &blind) && PipaHeatJudge(0x7FFF, &blind) == PipaDeadBlind && PipaHeatJudge(0x7FFF, &blind) == PipaDeadBlind);
    CHECK(!PipaHeatJudge(400, &blind) && !PipaHeatJudge(0x7FFF, &blind) && !PipaHeatJudge(0x7FFF, &blind) && !PipaHeatJudge(400, &blind) && !PipaHeatJudge(0x7FFF, &blind));
    CHECK(PipaPanelOk(0, 1800, 2880, 7200, 21, 0x9C000000) && PipaPanelOk(0, 1800, 2880, 7200, 22, 0x9C000000));
    CHECK(!PipaPanelOk(-1, 1800, 2880, 7200, 21, 0x9C000000) && !PipaPanelOk(0, 1799, 2880, 7200, 21, 0x9C000000) && !PipaPanelOk(0, 1800, 2881, 7200, 21, 0x9C000000));
    CHECK(!PipaPanelOk(0, 1800, 2880, 7232, 21, 0x9C000000) && !PipaPanelOk(0, 1800, 2880, 7200, 20, 0x9C000000) && !PipaPanelOk(0, 1800, 2880, 7200, 23, 0x9C000000));
    CHECK(!PipaPanelOk(0, 1800, 2880, 7200, 21, 0) && !PipaPanelOk(0, 1800, 2880, 7200, 21, 0x19C000000));
    CHECK(PIPA_ARMED == ARMED && PIPA_APERTURE_OK == APERTURE && !strcmp(PIPA_LOCKS, "TP3 FREQ<=670 BIN DDR=0 SECVID=0"));
    for (int i = 0; i < 3; i++) {
        for (int j = 0; j < 32; j++) snprintf(hex + 2 * j, 3, "%02x", g_PipaFiles[i].Sha[j]);
        CHECK(FkSame(g_PipaFiles[i].Name, want[i].Name) && g_PipaFiles[i].Length == want[i].Length && !strcmp(hex, want[i].Sha));
    }
    for (unsigned i = 0; i < sizeof(sums) / sizeof(sums[0]); i++) {
        for (unsigned j = 0; j < sums[i].Length; j++) g_Buffer[j] = FileByte(0, j);
        Sha256(g_Buffer, sums[i].Length, sum);
        for (int j = 0; j < 32; j++) snprintf(hex + 2 * j, 3, "%02x", sum[j]);
        CHECK(!strcmp(hex, sums[i].Sha));
    }
}

/* the numbers that the kit on the tablet reads: a change here needs a change there */
static void Numbers(void)
{
    static const int load[] = { PipaLoadOk, PipaLoadTooEarly, PipaLoadNotDisabled, PipaLoadNotArmed, PipaLoadNotDurable, PipaLoadSecond, PipaLoadNoKey };
    static const int state[] = { PipaGpuNone, PipaGpuStarting, PipaGpuRuns, PipaGpuDead };
    static const int dead[] = { PipaDeadNo, PipaDeadStart, PipaDeadHang, PipaDeadHot, PipaDeadBlind, PipaDeadNotAllowed, PipaDeadCpSilent, PipaDeadSecvid,
                                PipaDeadRoute, PipaDeadSmc, PipaDeadFirmware, PipaDeadPower, PipaDeadPanel, PipaDeadTrust };
    static const int stage[] = { PipaStLoad, 0x10, PipaStAdd, 0x20, PipaStStart, 0x30, PipaStClaim, 0x40, PipaStPower, 0x41, PipaStGmuSmmu, 0x42, PipaStGmuBank, 0x43,
        PipaStGmuS2cr, 0x44, PipaStGmuSmr, 0x45, PipaStGmuRouted, 0x46, PipaStRsc, 0x47, PipaStGmuRun, 0x48, PipaStHfi, 0x49, PipaStGx, 0x4A, PipaStGpuSmmu, 0x50,
        PipaStGpuBank, 0x51, PipaStGpuS2cr, 0x52, PipaStGpuSmr, 0x53, PipaStGpuRouted, 0x54, PipaStCpRegs, 0x55, PipaStCpRun, 0x56, PipaStAperture, 0x57,
        PipaStZapInit, 0x58, PipaStZapMem, 0x59, PipaStZapAuth, 0x5A, PipaStSecure, 0x5B, PipaStGpuReady, 0x5C, PipaStPanelAsk, 0x60, PipaStPanelTaken, 0x61, PipaStStarted, 0x70 };
    snprintf(g_Case, sizeof(g_Case), "numbers for the kit");
    for (int i = 0; i < 7; i++) CHECK(load[i] == i);
    for (int i = 0; i < 4; i++) CHECK(state[i] == i);
    for (int i = 0; i < 14; i++) CHECK(dead[i] == i);
    for (unsigned i = 0; i < sizeof(stage) / sizeof(stage[0]); i += 2) CHECK(stage[i] == stage[i + 1]);
    CHECK(PipaNo == 0 && PipaRead == 1 && PipaWrite == 2 && PipaGccOnly == 3 && PipaFwGmu == 0 && PipaFwSqe == 1 && PipaFwZap == 2 && PIPA_SMR_MAX == 64 && PIPA_LIT_MIN == 41);
}

/* ---- the permission ---- */
static void Refused(ULONG status)
{
    CHECK(!Load());
    CHECK(Mem(PARAMS, L"LoadStatus") == status);
    if (status != 2) CHECK(Dsk(SERVICE, L"Start") == 4);
    CHECK(g_Handles == 0);
    NothingPossible();
}
static void Permission(void)
{
    Fresh("all is well"); CHECK(Load()); UsedUp();
    CHECK(Mem(PARAMS, L"LoadStatus") == 0 && Dsk(PARAMS, L"Stage") == 0x10 && PipaMayHaveAperture() && g_Handles == 0);
    CHECK(Mem(PARAMS, L"GpuState") == 0 && Mem(PARAMS, L"DeadWhy") == 0 && Mem(PARAMS, L"StartStatus") == NOBODY && Mem(PARAMS, L"TempNow") == 0x7FFF);

    Fresh("old marks are gone"); { FK_KEY *k = FkKey(&g_Memory, PARAMS); FkPutDword(k, L"GpuState", 3); FkPutDword(k, L"DeadWhy", 2); FkPutDword(k, L"ShowOk", 1); FkPutDword(k, L"StartStatus", 0); }
    CHECK(Load() && Mem(PARAMS, L"GpuState") == 0 && Mem(PARAMS, L"DeadWhy") == 0 && Mem(PARAMS, L"ShowOk") == 0 && Mem(PARAMS, L"StartStatus") == NOBODY);

    Fresh("the guard twice in one image"); CHECK(Load() && !Load()); NothingPossible();
    Fresh("the guard twice, dead before"); CHECK(Load()); PipaGpuDied(PipaDeadHang); CHECK(!Load() && PipaDeadWhy() == 0);
    Fresh("the name has no 0 at its end"); for (int i = 0; i < 300; i++) g_Service[i] = L'x'; CHECK(Load());

    Fresh("179.9999999 s after the boot"); g_Now = 1800000000ull - 1; Refused(1); CHECK(Dsk(PARAMS, L"Armed") == ARMED);
    Fresh("180 s after the boot"); g_Now = 1800000000ull; CHECK(Load());
    Fresh("SOFTWARE is not there"); FkKey(&g_Memory, NT)->There = 0; Refused(1);
    Fresh("Start cannot be written"); g_NoWriteName = L"Start"; Refused(2); CHECK(Dsk(PARAMS, L"Armed") == ARMED);
    Fresh("Start says done and is not"); g_LieName = L"Start"; Refused(2);
    Fresh("no flush at all"); g_FlushFails = 1; Refused(2);
    Fresh("Armed not there"); { FK_KEY *k = FkKey(&g_Memory, PARAMS); k->Count = 0; } Refused(3);
    static const ULONG wrong[] = { 0, 1, 2, ARMED - 1, ARMED + 1, ~0u, 0x54503100, 0x01315054 };
    for (unsigned i = 0; i < 8; i++) { Fresh("Armed is another number"); FkPutDword(FkKey(&g_Memory, PARAMS), L"Armed", wrong[i]); Refused(3); }
    Fresh("Armed as text"); FkPut(FkKey(&g_Memory, PARAMS), L"Armed", REG_SZ, "\x01\x31\x50\x54", 4); Refused(3);
    Fresh("Armed with 8 bytes"); FkPut(FkKey(&g_Memory, PARAMS), L"Armed", REG_DWORD, "\x01\x31\x50\x54\0\0\0\0", 8); Refused(3);
    Fresh("Armed cannot be written"); g_NoWriteName = L"Armed"; Refused(4);
    Fresh("Armed says done and is not"); g_LieName = L"Armed"; Refused(4);
    Fresh("Aperture cannot be written"); g_NoWriteName = L"Aperture"; Refused(4);
    Fresh("Aperture says done and is not"); g_LieName = L"Aperture"; Refused(4);
    Fresh("Stage cannot be written"); g_NoWriteName = L"Stage"; Refused(4); UsedUp();
    Fresh("GPU of ours started before"); FkNewKey(&g_Memory, SERVICE L"\\GpuStartedThisBoot"); CHECK(!Load() && Mem(PARAMS, L"LoadStatus") == 5 && Dsk(SERVICE, L"Start") == 4);
    CHECK(!PipaGpuClaim() && !Map(0x03D00000, 0x1000));
    Fresh("GPU of elishrgpu started before"); FkNewKey(&g_Memory, ELISH); FkNewKey(&g_Memory, ELISH L"\\GpuStartedThisBoot"); Refused(5);
    Fresh("elishrgpu is there, no GPU yet"); FkNewKey(&g_Memory, ELISH); CHECK(Load());
    Fresh("no Parameters"); FkKey(&g_Memory, PARAMS)->There = 0; CHECK(!Load() && Dsk(SERVICE, L"Start") == 4); NothingPossible();
    Fresh("name of the service too long");
    { static WCHAR big[400]; for (int i = 0; i < 399; i++) big[i] = L'x'; UNICODE_STRING u = { 798, 800, big }; CHECK(!PipaLoadGuard(&u)); NothingPossible(); }

    static const ULONG no[] = { 0, 1, APERTURE - 1, APERTURE + 1, 0x42000206, ~0u };
    for (unsigned i = 0; i < 6; i++) {
        Fresh("load without the aperture"); FkPutDword(FkKey(&g_Memory, PARAMS), L"Aperture", no[i]);
        CHECK(Load() && !PipaMayHaveAperture() && PipaGpuClaim()); UsedUp();
        CHECK(!Smc(0x42000C1B, 4, 0xFFFF0000, 0, 0) && !Smc(0x42000601, 1, 0x02000C1B, 0, 0) && g_SmcCount == 0);
    }
    Fresh("two loads of one permission"); CHECK(Load() && PipaGpuClaim() && !PipaGpuClaim());
    g_Allowed = g_Aperture = g_Claimed = FALSE;             /* the image is loaded again in the same start of Windows */
    FkPutDword(FkKey(&g_Memory, PARAMS), L"Armed", ARMED); CHECK(!Load() && Mem(PARAMS, L"LoadStatus") == 5 && !PipaGpuClaim());
    Fresh("one claim, also for elishrgpu"); FkNewKey(&g_Memory, ELISH); CHECK(Load() && PipaGpuClaim());
    CHECK(FkKey(&g_Memory, ELISH L"\\GpuStartedThisBoot")->Volatile && FkKey(&g_Memory, SERVICE L"\\GpuStartedThisBoot")->Volatile);
    CHECK(PipaStage(0x40) && !FkKey(&g_Disk, SERVICE L"\\GpuStartedThisBoot") && !FkKey(&g_Disk, ELISH L"\\GpuStartedThisBoot"));
    Fresh("elishrgpu was faster"); FkNewKey(&g_Memory, ELISH); CHECK(Load()); FkNewKey(&g_Memory, ELISH L"\\GpuStartedThisBoot"); CHECK(!PipaGpuClaim() && !PipaGpuClaim());
    Fresh("somebody of ours was faster"); CHECK(Load()); FkNewKey(&g_Memory, SERVICE L"\\GpuStartedThisBoot"); CHECK(!PipaGpuClaim());

    Fresh("Start 3 in memory, 4 again"); CHECK(Load()); PipaStartInMemory(); CHECK(Mem(SERVICE, L"Start") == 3 && Dsk(SERVICE, L"Start") == 4);
    CHECK(PipaStartOffAgain() && Mem(SERVICE, L"Start") == 4); UsedUp(); CHECK(PipaGpuClaim());
    Fresh("4 cannot be put back"); CHECK(Load()); PipaStartInMemory(); g_FlushFails = 1; CHECK(!PipaStartOffAgain()); g_FlushFails = 0; NothingPossible();
}
static void Marks(void)
{
    Fresh("stage"); CHECK(Load());
    for (ULONG s = 0x20; s < 0x71; s++) {
        char now[40], before[40]; FK_FILE *f = FkFile(STEPS); int a, b;
        CHECK(PipaStage(s) && Dsk(PARAMS, L"Stage") == s && !g_Unflushed);
        snprintf(now, sizeof(now), "stage 0x%02X\r\n", s); snprintf(before, sizeof(before), "stage 0x%02X\r\n", s == 0x20 ? 0x10 : s - 1);
        a = strstr((char *)f->Data, now) != NULL && strstr((char *)f->Data, now) < (char *)f->Data + 4096;     /* f->Data ends with blanks, not with 0 */
        f->Data[8192] = 0; b = strstr((char *)f->Data + 4096, now) != NULL;
        CHECK(a + b == 1);                                                      /* one copy has it, the other stays as it was */
        CHECK(strstr((char *)f->Data + (a ? 4096 : 0), before) != NULL);
    }
    FK_FILE *f = FkFile(STEPS); CHECK(f != NULL && f->Size == 8192 && Mem(PARAMS, L"StepFile") == 0 && g_Pools == 1);
    char last[40]; snprintf(last, sizeof(last), "stage 0x%02X\r\n", 0x70);
    CHECK(strstr((char *)f->Data, "stage 0x10\r\n") != NULL); f->Data[8191] = 0; CHECK(strstr((char *)f->Data, last) != NULL);
    for (int i = 0; i < 300; i++) CHECK(PipaStage(0x5C));                       /* more lines than the file has room for */
    CHECK(f->Size == 8192 && g_StepUsed <= 4096);
    CHECK(PipaStage(0x33)); f->Data[8191] = 0; CHECK(strstr((char *)f->Data, "stage 0x33\r\n") != NULL);
    Fresh("the end of the start"); CHECK(Load() && PipaStage(0x61)); PipaStarted(STATUS_SUCCESS); CHECK(Mem(PARAMS, L"StartStatus") == 0 && Dsk(PARAMS, L"Stage") == 0x70);
    Fresh("the start failed"); CHECK(Load() && PipaStage(0x61)); PipaStarted(STATUS_UNSUCCESSFUL); CHECK(Mem(PARAMS, L"StartStatus") == 0xC0000001 && Dsk(PARAMS, L"Stage") == 0x61);
    Fresh("stage not durable"); CHECK(Load()); g_FlushFails = 1; CHECK(!PipaStage(0x30));
    Fresh("stage not taken"); CHECK(Load()); g_LieName = L"Stage"; CHECK(!PipaStage(0x30));
    Fresh("stage refused"); CHECK(Load()); g_NoWriteName = L"Stage"; CHECK(!PipaStage(0x30));

    Fresh("dead"); CHECK(Load() && PipaDeadWhy() == 0); PipaGpuDied(PipaDeadHang);
    CHECK(Dsk(PARAMS, L"GpuState") == 3 && Dsk(PARAMS, L"DeadWhy") == 2 && PipaDeadWhy() == 2);
    PipaGpuDied(PipaDeadHot); CHECK(Dsk(PARAMS, L"GpuState") == 3 && Dsk(PARAMS, L"DeadWhy") == 2 && PipaDeadWhy() == 2);
    Fresh("dead without a reason"); CHECK(Load() && !PipaDead()); PipaGpuDied(0); CHECK(PipaDead() && PipaDeadWhy() == PipaDeadStart && Dsk(PARAMS, L"DeadWhy") == PipaDeadStart);
    for (int way = 0; way < 3; way++) {         /* dead, and the image is loaded again with a new permission: 0 the object alone, 1 the key alone, 2 both */
        Fresh("dead before this load"); CHECK(Load()); PipaGpuDied(PipaDeadHot); CHECK(!PipaGpuClaim() && g_Object.There && g_Object.Permanent && !g_Object.Refs && FkKey(&g_Memory, SERVICE L"\\GpuStartedThisBoot")->Volatile);
        g_Allowed = g_Aperture = g_Claimed = FALSE; g_DeadWhy = 0; if (way == 0) FkKey(&g_Memory, SERVICE L"\\GpuStartedThisBoot")->There = 0; if (way == 1) g_Object.There = 0;
        CHECK(PipaDead() == (way != 1)); FkPutDword(FkKey(&g_Memory, PARAMS), L"Armed", ARMED); FkPutDword(FkKey(&g_Memory, PARAMS), L"Aperture", APERTURE); FkPutDword(FkKey(&g_Memory, SERVICE), L"Start", 3);
        CHECK(!Load() && Mem(PARAMS, L"LoadStatus") == (way == 1 ? 5u : 7u) && Mem(PARAMS, L"GpuState") == 3 && Mem(PARAMS, L"DeadWhy") == PipaDeadHot && Dsk(SERVICE, L"Start") == 4);
        CHECK(!PipaGpuClaim() && !PipaMayHaveAperture() && !Map(0x03D00000, 0x1000) && PipaMapGcc() == NULL && g_SmcCount == 0);
    }
    Fresh("dead after the load, before the claim"); CHECK(Load()); g_Object.There = g_Object.Permanent = 1; { ULONG n = 0; for (const WCHAR *c = L"\\Callback\\Adreno650GpuDead"; *c; c++) n = n * 31 + *c; g_Object.Name = n; } CHECK(PipaDead() && !PipaGpuClaim());
    Fresh("a good load clears the record"); FkPutDword(FkKey(&g_Memory, PARAMS), L"DeadWhy", 9); FkPutDword(FkKey(&g_Memory, PARAMS), L"GpuState", 3); CHECK(Load() && Mem(PARAMS, L"DeadWhy") == 0 && Mem(PARAMS, L"GpuState") == 0);
    Fresh("a refused load does not"); FkPutDword(FkKey(&g_Memory, PARAMS), L"Armed", 0); FkPutDword(FkKey(&g_Memory, PARAMS), L"DeadWhy", 9); FkPutDword(FkKey(&g_Memory, PARAMS), L"GpuState", 3); CHECK(!Load() && Mem(PARAMS, L"LoadStatus") == 3 && Mem(PARAMS, L"DeadWhy") == 9 && Mem(PARAMS, L"GpuState") == 3);
    Fresh("parameter"); CHECK(Load() && PipaParam(L"RefreshHz", 120) == 120); FkPutDword(FkKey(&g_Memory, PARAMS), L"RefreshHz", 60); CHECK(PipaParam(L"RefreshHz", 120) == 60);
    FkPut(FkKey(&g_Memory, PARAMS), L"RefreshHz", REG_SZ, L"60", 6); CHECK(PipaParam(L"RefreshHz", 120) == 120 && g_Handles == 0);
}

/* ---- addresses, calls, files at run time ---- */
static void Hardware(void)
{
    Fresh("map"); CHECK(Load());
    CHECK(Map(0x03D00000, 0x40000) && g_MapCount == 1 && g_Maps[0].Pa == 0x03D00000 && g_Maps[0].Size == 0x40000 && g_Maps[0].Protect == (PAGE_READWRITE | PAGE_NOCACHE));
    static const ULONGLONG readOnly[] = { 0x80860000, 0x0C263000, 0x0C265000, 0x0AE6B800 };
    for (int i = 0; i < 4; i++) { g_MapCount = 0; CHECK(Map(readOnly[i], 0x1000) && g_Maps[0].Protect == (PAGE_READONLY | PAGE_NOCACHE)); }
    static const ULONGLONG no[] = { 0x15000000, 0x18220000, 0x18591000, 0x17A00000, 0x0AE00000, 0x00A80000, 0x25000000, 0x0AF00000, 0x03D40000, 0xB0000000 };
    g_MapCount = 0;
    for (int i = 0; i < 10; i++) CHECK(!Map(no[i], 0x1000) && !Map(no[i], 4));
    CHECK(!Map(0x03D00000, 0) && !Map(0x03D3F000, 0x2000) && !Map(0x03CFF000, 0x2000) && !Map(0xFFFFFFFFFFFFF000ull, 0x2000) && g_MapCount == 0 && g_Pools == 1);
    CHECK(Map(0x9C000000, 0x2400000) && Map(0x8681A000, 0x2000)); g_MapCount = 0;
    g_Ram[2].BaseAddress.QuadPart = 0x9E3FF000; g_Ram[2].NumberOfBytes.QuadPart = 0x1000;       /* Windows uses the last page of it */
    CHECK(!Map(0x9C000000, 0x2400000) && Map(0x9C000000, 0x23FF000)); g_MapCount = 0;
    g_Ram[2].BaseAddress.QuadPart = 0x8681BFFF; g_Ram[2].NumberOfBytes.QuadPart = 1; CHECK(!Map(0x8681A000, 0x2000));
    g_Ram[2].BaseAddress.QuadPart = 0x86819000; g_Ram[2].NumberOfBytes.QuadPart = 0x1000; CHECK(Map(0x8681A000, 0x2000)); g_MapCount = 0;
    g_Ram[2].BaseAddress.QuadPart = 0x86810000; g_Ram[2].NumberOfBytes.QuadPart = 0x100000; CHECK(!Map(0x8681A000, 0x2000));
    g_Ram[2].NumberOfBytes.QuadPart = 0; g_NoRam = 1; CHECK(!Map(0x9C000000, 0x1000) && !Map(0x80860000, 0x20000) && g_MapCount == 0 && g_Pools == 1);

    Fresh("GCC"); CHECK(!PipaMapGcc() && Load() && !PipaMapGcc() && !Map(0x00100000, 0x80000) && !Map(0x00171004, 4) && g_MapCount == 0);
    CHECK(PipaGpuClaim() && !Map(0x00100000, 0x80000) && PipaMapGcc() && g_MapCount == 1);
    CHECK(g_Maps[0].Pa == 0x00100000 && g_Maps[0].Size == 0x80000 && g_Maps[0].Protect == (PAGE_READWRITE | PAGE_NOCACHE));

    Fresh("calls before the claim"); CHECK(Load());
    CHECK(!Smc(0x42000C1B, 4, 0xFFFF0000, 0, 0) && !Smc(0x42000601, 1, 0x02000C1B, 0, 0) && !Smc(0x42000201, 0x82, 13, 0x90000000, 0) && !Smc(0x42000202, 3, 13, 0x8681A000, 0x2000) && !Smc(0x42000205, 1, 13, 0, 0) && g_SmcCount == 0);
    CHECK(PipaGpuClaim());
    CHECK(Smc(0x42000601, 1, 0x02000C1B, 0, 0) && Smc(0x42000C1B, 4, 0xFFFF0000, 0, 0) && Smc(0x42000201, 0x82, 13, 0x90000000, 0) && Smc(0x42000202, 3, 13, 0x8681A000, 0x2000) && Smc(0x42000205, 1, 13, 0, 0) && g_SmcCount == 5);
    CHECK(!Smc(0x42000206, 1, 13, 0, 0) && !Smc(0x42000205, 1, 9, 0, 0) && !Smc(0x42000202, 3, 13, 0x8681A000, 0x3000) && !Smc(0x42000202, 3, 13, 0x86800000, 0x2000) && !Smc(0x42000C1B, 4, 0xFFFF0001, 0, 0) && !Smc(0x42000C16, 4, 0, 0, 0) && g_SmcCount == 5);

    Fresh("a call that was interrupted"); CHECK(Load() && PipaGpuClaim()); g_SmcInterrupts = 3;
    ULONGLONG r[8] = { 0x42000202, 3, 13, 0x8681A000, 0x2000, 0, 0, 0 };
    CHECK(PipaSmc(r) && r[0] == 0 && r[1] == 1 && g_SmcCount == 4 && g_Smc[0][0] == 0x42000202 && g_Smc[0][6] == 0);
    for (unsigned i = 1; i < 4; i++) CHECK(g_Smc[i][0] == 1 && !memcmp(&g_Smc[i][1], &g_Smc[0][1], 5 * 8) && g_Smc[i][6] == 0x5E55000ull + i && g_Smc[i][7] == 0);
    Fresh("interrupted for ever"); CHECK(Load() && PipaGpuClaim()); g_SmcInterrupts = 5000; CHECK(!Smc(0x42000205, 1, 13, 0, 0) && g_SmcCount == 1001);
    Fresh("busy is an answer"); CHECK(Load() && PipaGpuClaim()); g_SmcAnswer = (ULONGLONG)-12ll; ULONGLONG q[8] = { 0x42000205, 1, 13 }; CHECK(PipaSmc(q) && q[0] == (ULONGLONG)-12ll && g_SmcCount == 1);
}
static void Firmware(void)
{
    ULONG n;
    for (unsigned w = 0; w < 3; w++) {
        WCHAR p[200]; RtlStringCbPrintfW(p, sizeof(p), L"%ws%ws", FOLDER, g_TestFiles[w].Name);
        ULONG want = g_TestFiles[w].Length;
        for (int fault = 0; fault < 15; fault++) {
            char name[80]; snprintf(name, sizeof(name), "firmware %u, fault %d", w, fault); Fresh(name); CHECK(Load());
            FK_FILE *f = FkFile(p); ULONG room = want + 1;
            memset(g_Buffer, 0xCC, sizeof(g_Buffer)); n = 77;
            switch (fault) {
            case 1: f->Data[f->Size++] = 0; break;
            case 2: f->Size--; break;
            case 3: f->Data[0] ^= 1; break;
            case 4: f->Data[want - 1] ^= 0x80; break;
            case 5: f->There = 0; break;
            case 6: f->Size = 0; break;
            case 7: room = want; break;
            case 8: FkPutDword(FkKey(&g_Memory, SERVICE), L"ImagePath", 5); break;
            case 9: FkPut(FkKey(&g_Memory, SERVICE), L"ImagePath", REG_SZ, L"Adreno650.sys", 28); break;    /* no folder */
            case 10: { FK_FILE *o = NULL; WCHAR z[200]; RtlStringCbPrintfW(z, sizeof(z), L"%ws%ws", FOLDER, g_TestFiles[(w + 1) % 3].Name); o = FkFile(z); f->There = 0; FkCopy(o->Path, 200, p); break; }   /* another of the three */
            case 11: { static const WCHAR full[] = FOLDER L"Adreno650.sys"; FkPut(FkKey(&g_Memory, SERVICE), L"ImagePath", REG_SZ, full, sizeof(full)); break; }        /* with the whole path: fine */
            case 12: FkPut(FkKey(&g_Memory, SERVICE), L"ImagePath", 3, L"System32\\DriverStore\\FileRepository\\adreno650.inf_arm64_0123456789abcdef\\x", 2 * 75); break;       /* no text */
            case 13: { WCHAR z[60]; RtlStringCbPrintfW(z, sizeof(z), L"\\%ws", g_TestFiles[w].Name); FkCopy(f->Path, 200, z); FkPut(FkKey(&g_Memory, SERVICE), L"ImagePath", REG_SZ, L"\\Adreno650.sys", 30); break; }   /* the root of everything */
            case 14: g_FailAt = g_Call + 2; break;                                                      /* ImagePath cannot be read */
            }
            BOOLEAN ok = PipaReadFirmware(w, g_Buffer, room, &n);
            CHECK(ok == (fault == 0 || fault == 11) && g_Handles == 0);
            CHECK(n == (ok ? want : 0) && g_Buffer[want + 1] == 0xCC);
            if (fault == 3 || fault == 4) for (unsigned i = 0; i < want; i++) CHECK(g_Buffer[i] == 0);      /* a wrong file does not stay in memory */
            if (ok) for (unsigned i = 0; i < want; i++) CHECK(g_Buffer[i] == FileByte(w, i));
        }
    }
}

/* ---- the whole way with one fault, or with the power gone, at every call of the kernel ---- */
static int g_Loaded, g_Ready;
static void Way(void)
{
    ULONG n;
    g_Loaded = g_Ready = 0;
    if (!Load()) return;
    g_Loaded = 1; PipaStartInMemory();
    if (!PipaStartOffAgain() || !PipaStage(PipaStAdd) || !PipaStage(PipaStStart)) return;
    if (!PipaMayHaveAperture() || !PipaStage(PipaStClaim) || !PipaGpuClaim()) return;
    if (!PipaMapGcc() || !Map(0x03D00000, 0x40000) || !Map(0x8681A000, 0x2000) || !PipaReadFirmware(PipaFwZap, g_Buffer, 20000, &n)) return;
    if (!PipaStage(PipaStAperture)) return;
    CHECK(Dsk(PARAMS, L"Stage") == PipaStAperture);
    if (!Smc(0x42000601, 1, 0x02000C1B, 0, 0) || !Smc(0x42000C1B, 4, 0xFFFF0000, 0, 0)) return;
    g_Ready = 1; PipaStarted(STATUS_SUCCESS); PipaGpuDied(PipaDeadHang);
}
static int Dangerous(void) { return g_MapCount || g_SmcCount || FkKey(&g_Memory, SERVICE L"\\GpuStartedThisBoot") != NULL; }
static void EveryCall(void)
{
    unsigned all;
    Fresh("the whole way"); Way(); CHECK(g_Loaded && g_Ready && g_Handles == 0 && g_Pools == 1); UsedUp(); all = g_Call;
    printf("%u calls of the kernel on the whole way\n", all); CHECK(all > 100);
    for (unsigned at = 1; at <= all; at++) {
        char name[80]; snprintf(name, sizeof(name), "call %u of %u fails", at, all); Fresh(name); g_FailAt = at; Way();
        snprintf(g_Case, sizeof(g_Case), "%s (%s)", name, g_CallName);
        if (g_Loaded || Dangerous()) UsedUp();
        CHECK(g_Handles == 0 && g_Pools <= 1);
    }
    for (int lazy = 0; lazy < 2; lazy++) for (unsigned at = 1; at <= all; at++) {
        char name[80]; snprintf(name, sizeof(name), "power gone before call %u of %u%s", at, all, lazy ? ", Windows wrote its registry just before" : "");
        int dangerous;
        Fresh(name); g_CutAt = at;
        if (setjmp(g_Cut) == 0) { Way(); FK_FATAL("the power stayed on"); }
        if (lazy) FkFlush();
        dangerous = Dangerous(); g_CutAt = 0;
        if (dangerous) UsedUp();
        FK_FILE *f = FkFile(STEPS);                             /* one of the two copies is whole, once both were written */
        if (dangerous) CHECK(!memcmp(f->Data + 13, "  stage 0x10\r\n", 14) || !memcmp(f->Data + 4096 + 13, "  stage 0x10\r\n", 14));
        ULONG armed = Dsk(PARAMS, L"Armed");
        if (Dsk(SERVICE, L"Start") == 4 && armed == ARMED) CHECK(Dsk(PARAMS, L"LoadStatus") != 0);      /* no "fine" left from the start before */
        CHECK(armed == 0 || (armed == ARMED && !dangerous));
        /* the next start of Windows, somebody starts the driver by hand: no second start of the GPU from one permission */
        FK_HIVE disk = g_Disk; g_Memory = disk; g_MapCount = g_SmcCount = 0; g_Handles = 0; memset(&g_Object, 0, sizeof(g_Object)); g_DeadWhy = 0;
        g_Allowed = g_Aperture = g_Claimed = FALSE; g_StepText = NULL; g_StepUsed = g_StepCount = 0; g_Call = 0;
        Way();
        CHECK(g_Loaded == (armed == ARMED));
        if (!g_Loaded) CHECK(!Dangerous() && Mem(PARAMS, L"LoadStatus") == 3);
        UsedUp();
    }
}

int main(void)
{
    Addresses(); Calls(); Smmu(); Votes(); Rest(); Numbers(); Permission(); Marks(); Hardware(); Firmware(); EveryCall();
    printf("pipa gates passed\n");
    return 0;
}
