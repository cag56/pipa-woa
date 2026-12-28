/* pipa_policy.h - what this driver may touch on pipa (Xiaomi Pad 6, SM8250), as plain C so that
 * tests/test_pipa_gate_host.c compiles the same tables.  Whatever is not listed here is refused. */
#pragma once

#define PIPA_ARMED              0x54503101u     /* Parameters\Armed: one load.  Any other number is no. */
#define PIPA_LOCKS              "TP3 FREQ<=670 BIN DDR=0 SECVID=0"
#define PIPA_FREQ_KHZ           305000u

/* Parameters\PowerOff: the stop at the end of this one load also switches off the power of the GPU, and proves it.  Any
 * other number or none: the stop is the one of before, to the last register write.  Either way there is no other start
 * until the power off of the tablet: GpuStartedThisBoot is not touched by this. */
#define PIPA_POWEROFF_OK        0x5450464Fu
#define PIPA_POWEROFF_WATCH_MS  5000u           /* so long CX is looked at after it went off */

#define PIPA_APERTURE_OK        0x42000C1Bu     /* Parameters\Aperture: the call of that number, for this one load */

enum {                                          /* Parameters\LoadStatus */
    PipaLoadOk = 0,
    PipaLoadTooEarly = 1,                       /* less than 180 s since the boot, or SOFTWARE is not there yet */
    PipaLoadNotDisabled = 2,                    /* Start = 4 could not be put on disk */
    PipaLoadNotArmed = 3,
    PipaLoadNotDurable = 4,                     /* Armed = 0 could not be put on disk */
    PipaLoadSecond = 5,                         /* a GPU was already started since the last power off, by us or elishrgpu */
    PipaLoadNoKey = 6,
    PipaLoadDead = 7                            /* the GPU was stopped or refused (a DeadWhy) since the last power off */
};
enum {                                          /* Parameters\GpuState */
    PipaGpuNone = 0, PipaGpuStarting = 1, PipaGpuRuns = 2,
    PipaGpuDead = 3                             /* off until the power off; whoever watches gives the panel back */
};
enum {                                          /* Parameters\DeadWhy */
    PipaDeadNo = 0, PipaDeadStart = 1, PipaDeadHang = 2, PipaDeadHot = 3, PipaDeadBlind = 4,
    PipaDeadNotAllowed = 5,                     /* no permission for the aperture call: refused before the first access */
    PipaDeadCpSilent = 6,                       /* the CP gave no answer to its first command: ring, ucode and memptrs are
                                                 * above 4 GB and 0xF810 is left 0.  Before the aperture call and the zap. */
    PipaDeadSecvid = 7,                         /* 0xF800-0xF803 were not 0: nothing written, stop */
    PipaDeadRoute = 8,                          /* SMMU: a stream was taken, a write did not read back, or the GPU's bank is not 0 */
    PipaDeadSmc = 9,                            /* TrustZone does not know the aperture call, or a call gave an error */
    PipaDeadFirmware = 10,                      /* a firmware file is missing, not ours, or has a block we do not know */
    PipaDeadPower = 11,                         /* clocks, power domains, GMU start or its votes */
    PipaDeadPanel = 12,                         /* Windows did not hand over the 1800x2880 picture at 0x9C000000 */
    PipaDeadTrust = 13                          /* still in secure mode after the zap and CP_SET_SECURE_MODE(0) */
};
enum {                                          /* Parameters\Stage and adreno650-step.txt: on disk BEFORE the part */
    PipaStLoad = 0x10, PipaStAdd = 0x20, PipaStStart = 0x30, PipaStClaim = 0x40, PipaStPower = 0x41,
    PipaStGmuSmmu = 0x42, PipaStGmuBank = 0x43, PipaStGmuS2cr = 0x44, PipaStGmuSmr = 0x45, PipaStGmuRouted = 0x46,
    PipaStRsc = 0x47, PipaStGmuRun = 0x48, PipaStHfi = 0x49, PipaStGx = 0x4A,
    PipaStGpuSmmu = 0x50, PipaStGpuBank = 0x51, PipaStGpuS2cr = 0x52, PipaStGpuSmr = 0x53, PipaStGpuRouted = 0x54,
    PipaStCpRegs = 0x55, PipaStCpRun = 0x56, PipaStAperture = 0x57, PipaStZapInit = 0x58, PipaStZapMem = 0x59,
    PipaStZapAuth = 0x5A, PipaStSecure = 0x5B, PipaStGpuReady = 0x5C,
    PipaStPanelAsk = 0x60, PipaStPanelTaken = 0x61, PipaStStarted = 0x70,
    /* the stop with PIPA_POWEROFF_OK: each on the disk before the write it is named after */
    PipaStOffOob = 0x80, PipaStOffBusClients = 0x81, PipaStOffBusAll = 0x82, PipaStOffSlumber = 0x83, PipaStOffFence = 0x84,
    PipaStOffRsc = 0x85, PipaStOffGx = 0x86, PipaStOffClamp = 0x87,
    PipaStOffClock = 0x88,                      /* 0x88..0x8C: five clocks, in the order of hw.c OffPowerLocked */
    PipaStOffCx = 0x8F,                         /* one for three writes in a row: GCC 0x71018, 0x7100C and CX 0x106C */
    PipaStOffDone = 0x90
};
enum {                                          /* Parameters\PowerOffEnd: how the stop with PIPA_POWEROFF_OK ended */
    PipaOffNone = 0,
    PipaOffOk = 1,                              /* CX of the GPU is off: 0x106C and 0x1540 both said "on" before and "off" after */
    /* the request for GX (OOB) still held: the stop of before was done instead */
    PipaOffBusy = 2,                            /* work not finished, an error on record, the GPU does not answer, or a vote for a clock line was lost or not proven */
    PipaOffNoSign = 3,                          /* 0x106C or 0x1540 does not say "on": then their "off" is worth nothing */
    /* OOB released, so GX may be off: banks closed, GMU stopped, no access to the core of the GPU, GX, clocks and CX as they were */
    PipaOffGmuBusy = 4,                         /* RPMH_POWER_STATE is not the idle level */
    PipaOffBus = 5,                             /* the bus of the GPU did not say that it stands */
    /* PREP_SLUMBER sent: the same */
    PipaOffSlumber = 6,                         /* no good answer to PREP_SLUMBER */
    PipaOffCxBusy = 7,                          /* the GMU still sees the GPU busy */
    PipaOffVotes = 8,                           /* a vote of the GMU is still under way */
    PipaOffRsc = 9,                             /* the RSC did not go to sleep */
    PipaOffSmmu = 10,                           /* a bank did not close, or the GMU did not stop */
    PipaOffGx = 11,                             /* GX is not off; clocks and CX were not touched */
    PipaOffCx = 12,                             /* CX is not off: somebody else holds it */
    PipaOffDisk = 13,                           /* a mark could not be put on the disk: the write after it was not done */
    PipaOffCxBack = 14                          /* CX went off and came on again within PIPA_POWEROFF_WATCH_MS */
};

/* ---- MMIO ---- */
enum { PipaNo = 0, PipaRead = 1, PipaWrite = 2,
       PipaGccOnly = 3 };                       /* not through PipaMap: only PipaMapGcc, which hw.c alone calls */

typedef struct { unsigned long long Pa, Size; int Access; } PIPA_RANGE;

static const PIPA_RANGE g_PipaRanges[] = {
    { 0x00100000ull, 0x00080000ull, PipaGccOnly },  /* GCC: only the GPU's branches and one clock vote (hw.c) */
    { 0x03D00000ull, 0x00040000ull, PipaWrite },    /* GPU */
    { 0x03D6A000ull, 0x00030000ull, PipaWrite },    /* GMU, with GPUCC at its end */
    { 0x03DA0000ull, 0x00020000ull, PipaWrite },    /* the GPU's own SMMU, not the one of display and Wi-Fi */
    { 0x03DE0000ull, 0x00010000ull, PipaWrite },    /* RSC of the GMU */
    { 0x0B290000ull, 0x00010000ull, PipaWrite },    /* PDC of the GMU */
    { 0x8681A000ull, 0x00002000ull, PipaWrite },    /* carveout of the zap, only until PAS has it */
    { 0x9C000000ull, 0x02400000ull, PipaWrite },    /* the framebuffer of UEFI */
    { 0x80860000ull, 0x00020000ull, PipaRead },     /* cmd-db */
    { 0x0C263000ull, 0x00001000ull, PipaRead },     /* TSENS0, temperatures */
    { 0x0C265000ull, 0x00001000ull, PipaRead },     /* TSENS1 */
    { 0x0AE6B800ull, 0x00001000ull, PipaRead }      /* MDSS INTF_1: the line counter */
};

/* Not here on purpose, so there is no address for it in this driver: APPS SMMU 0x15000000 (CB4: Wi-Fi and display),
 * APPS RSC 0x18220000 (see pipa_rsc.c), EPSS 0x18591000 (CPU clocks, L3: pipapep), GIC 0x17A00000, LLCC 0x25000000,
 * DSI 0x0AE94000, DISP_CC 0x0AF00000, the rest of MDSS, QUP 0x00A80000 (I2C of backlight and USB), USB, DP. */
static __inline int PipaAccessOf(unsigned long long pa, unsigned long long size)
{
    unsigned i;

    for (i = 0; i < sizeof(g_PipaRanges) / sizeof(g_PipaRanges[0]); i++) {
        const PIPA_RANGE *r = &g_PipaRanges[i];

        if (size != 0 && pa >= r->Pa && size <= r->Size && pa - r->Pa <= r->Size - size) {
            return r->Access;
        }
    }
    return PipaNo;
}

/* ---- calls to TrustZone ---- PAS_SHUTDOWN (0x42000206) is not among them: the zap stays until the power off. */
#define PIPA_SMC_APERTURE       0x42000C1Bull
#define PIPA_SMC_IS_AVAIL       0x42000601ull   /* "is this call there": only asked about the aperture call */
#define PIPA_SMC_APERTURE_ID    0x02000C1Bull   /* how Linux names the call in that question: owner SIP, service 0x0C, command 0x1B */
#define PIPA_SMC_PAS_INIT       0x42000201ull
#define PIPA_SMC_PAS_MEM        0x42000202ull
#define PIPA_SMC_PAS_AUTH       0x42000205ull
#define PIPA_PAS_GPU            13ull

static __inline int PipaSmcAllowed(unsigned long long fid, unsigned long long a0, unsigned long long a1, unsigned long long a2)
{
    switch (fid) {
    case PIPA_SMC_APERTURE: return a0 == 0xFFFF0000ull;                 /* context bank 0 */
    case PIPA_SMC_IS_AVAIL: return a0 == PIPA_SMC_APERTURE_ID;
    case PIPA_SMC_PAS_INIT: return a0 == PIPA_PAS_GPU && a1 != 0;
    case PIPA_SMC_PAS_MEM:  return a0 == PIPA_PAS_GPU && a1 == 0x8681A000ull && a2 != 0 && a2 <= 0x2000ull;
    case PIPA_SMC_PAS_AUTH: return a0 == PIPA_PAS_GPU;
    default:                return 0;
    }
}

/* ---- GPU registers (dwords) the CPU never writes: the whole RBBM_SECVID block, trust control and TSB ---- */
static __inline int PipaGpuRegDenied(unsigned dw)
{
    return dw >= 0xF000u && dw <= 0xFBFFu;
}

/* ---- global registers of the GPU's SMMU ---- only the four of a route, never sCR0, NSACR, sGFSR or a global TLBI */
#define PIPA_SMMU_SMR(n)        (0x0800u + 4u * (n))
#define PIPA_SMMU_S2CR(n)       (0x0C00u + 4u * (n))
#define PIPA_SMMU_CBAR(n)       (0x1000u + 4u * (n))
#define PIPA_SMMU_CBA2R(n)      (0x1800u + 4u * (n))
#define PIPA_SMMU_BANKS         0x8000u         /* idr1: 8 global pages, then the banks */
#define PIPA_BANK_GPU           0u              /* CP_SMMU_TABLE_UPDATE of the A650 can only switch bank 0 */
#define PIPA_BANK_GMU           1u
#define PIPA_SMR_GMU            0x84000005u     /* stream 5, mask 0x400 */
#define PIPA_SMR_GPU            0x84010000u     /* stream 0, mask 0x401 */

#define PIPA_SMR_MAX            64u             /* more match registers than that: we look at the first 64 only */
#define PIPA_TCR_CLOSED         0x00800080u     /* TCR.EPD0 | TCR.EPD1: no table walk, every access of the bank faults */

/* Does a valid match register cover (id, mask)? */
static __inline int PipaSmrCovers(unsigned smr, unsigned id, unsigned mask)
{
    return (smr & 0x80000000u) != 0 && ((smr ^ id) & ~(((smr >> 16) & 0x7FFFu) | mask) & 0x7FFFu) == 0;
}

/* Which two free match registers our streams take: the first two that are not valid, GMU first.  A valid register
 * that already covers one of our streams is a refusal (two matches for one stream are a conflict).
 * 0 = fine, 1 = no two free registers, 2 = the GMU's stream is taken, 3 = the GPU's stream is taken. */
static __inline int PipaRoutePlan(const unsigned *smr, unsigned count, unsigned *gmuIndex, unsigned *gpuIndex)
{
    unsigned i, found = 0;

    for (i = 0; i < count; i++) {
        if ((smr[i] & 0x80000000u) == 0) {
            if (found == 0) {
                *gmuIndex = i;
            } else if (found == 1) {
                *gpuIndex = i;
            }
            found++;
        } else if (PipaSmrCovers(smr[i], 5u, 0x400u)) {
            return 2;
        } else if (PipaSmrCovers(smr[i], 0u, 0x401u)) {
            return 3;
        }
    }
    return found >= 2 ? 0 : 1;
}

/* ---- the lines of the GPU clock ---- level = index.  What each needs of the gfx rail (the voltage corner of
 * sm8250.dtsi's gpu_opp_table) and the word the GMU gets for it on this tablet's cmd-db (gfx.lvl {0,48,64,128,144,192,
 * 224,256,320,..}, mx.lvl {0,16,128,192,224,256,320,..}); hw.c computes the word from the cmd-db it finds and stops if
 * it is another. */
#define PIPA_LEVEL_OPEN         5u              /* up to here (525 MHz) every Adreno 650 may go */
#define PIPA_LEVEL_TOP          7u
typedef struct { unsigned Khz, Corner, Vote; } PIPA_LEVEL;
static const PIPA_LEVEL g_PipaLevels[PIPA_LEVEL_TOP + 1u] = {
    {      0u,   0u, 0x00000000u },             /* off */
    { 305000u,  64u, 0x00400202u },             /* LOW_SVS: the line of the first starts */
    { 400000u, 128u, 0x00800203u },             /* SVS */
    { 441600u, 144u, 0x00900304u },             /* SVS_L0 */
    { 490000u, 192u, 0x00C00305u },             /* SVS_L1 */
    { 525000u, 224u, 0x00E00406u },             /* SVS_L2 */
    { 587000u, 256u, 0x01000507u },             /* NOM: only with the speed bin, see PipaMaxLevel */
    { 670000u, 320u, 0x01400608u }              /* NOM_L1: only with the speed bin */
};

/* Parameters\MaxGpuLevel and Parameters\SpeedBin, both read once at the start: the line the GPU runs on.
 * SpeedBin is the fuse of this chip as Linux's nvmem cell gpu-speed-bin shows it (QFPROM 0x0078419B bits 7:5); the
 * driver does not read the fuse itself, the kit writes what was read in Fedora.  Lines 6 and 7 (587 and 670 MHz) are
 * for fuse 1 and fuse 2 only (Linux a6xx_catalog.c swaps 2 and 3: fuse 2 is its bin 3, which sm8250.dtsi allows both;
 * fuse 3 may not go above 525, fuse 0 not above 587: both are treated as "no").
 * Lines 2..5 need no fuse.  Everything else (no value, 0, 6 or 7 without a fuse of 1 or 2, 8 and more) is line 1. */
static __inline unsigned PipaMaxLevel(unsigned wanted, unsigned speedBin)
{
    if (wanted >= 2u && wanted <= PIPA_LEVEL_OPEN) {
        return wanted;
    }
    if (wanted > PIPA_LEVEL_OPEN && wanted <= PIPA_LEVEL_TOP && (speedBin == 1u || speedBin == 2u)) {
        return wanted;
    }
    return 1u;
}

/* Parameters\StartGpuLevel, read once at the start: the line the start votes for, MaxGpuLevel being the highest one
 * the GMU is told of.  A start never begins above line 5: 587 and 670 MHz are reached by LevelAsk only.
 * No such value (PIPA_LEVEL_NONE): with a ceiling up to 5 the start is on the ceiling, as before there was this value;
 * with a ceiling of 6 or 7 it is on line 1, because such a ceiling is made for going up step by step, and a value that
 * got lost must not decide for a high line.  1..5 and not above the ceiling: that line.  Anything else, 6 and 7 too, is
 * refused: line 1. */
#define PIPA_LEVEL_NONE         0xFFFFFFFFu
static __inline unsigned PipaStartLevel(unsigned wanted, unsigned maxLevel)
{
    if (wanted == PIPA_LEVEL_NONE) {
        return maxLevel >= 1u && maxLevel <= PIPA_LEVEL_OPEN ? maxLevel : 1u;
    }
    return wanted >= 1u && wanted <= maxLevel && wanted <= PIPA_LEVEL_OPEN ? wanted : 1u;
}

/* ---- another line while the GPU runs ---- Parameters\LevelAsk = 0x4C56NNLL ("LV"): NN the number of the command,
 * 1..255, greater than that of every command before in this load; LL where to: line 1 (down, always allowed), or the
 * next station above the present line: 5, 6, 7 (525, 587, 670 MHz).  The watch reads it once a second and puts it back
 * to 0.  It is wiped at the load, so it does not live over a restart.  Only administrators may write that key. */
#define PIPA_ASK_MAGIC          0x4C560000u
enum {                                          /* low byte of Parameters\LevelAnswer and LevelRefused; NN above it */
    PipaAskGoing = 1, PipaAskDone = 2,
    PipaAskGarbage = 10,                        /* no command of this form, or no station.  Nothing sent, as in 11..21 */
    PipaAskOld = 11,                            /* a number that was there already */
    PipaAskCeiling = 12,                        /* above MaxGpuLevel (which needs SpeedBin for 6 and 7) */
    PipaAskJump = 13,                           /* not the next station, or not above the present line */
    PipaAskHot = 14, PipaAskNoTemp = 15, PipaAskNoPicture = 16,
    PipaAskNoGpu = 17,                          /* the GPU does not run, or it has an error */
    PipaAskNoClock = 18,                        /* PLL0 does not show the present line, so it could not prove the next */
    PipaAskLost = 19,                           /* the GMU left a vote without an answer in this start */
    PipaAskBusy = 20,                           /* the command before is not at its end */
    PipaAskDeaf = 21,                           /* LevelAsk could not be put back to 0: no command in this start */
    /* given up on the way: the GPU is on 305 MHz again */
    PipaAskBackSilent = 30, PipaAskBackClock = 31, PipaAskBackHot = 32, PipaAskBackNoTemp = 33, PipaAskBackNoPicture = 34,
    PipaAskStopped = 40                         /* the GPU was stopped meanwhile: see DeadWhy */
};
/* 0 = a command: *number and *level are set.  Else why not. */
static __inline unsigned PipaAskRead(unsigned word, unsigned lastNumber, unsigned nowLevel, unsigned maxLevel,
                                     unsigned *number, unsigned *level)
{
    unsigned n = (word >> 8) & 0xFFu, l = word & 0xFFu, next;

    *number = 0u;
    *level = 0u;
    if ((word & 0xFFFF0000u) != PIPA_ASK_MAGIC || n == 0u) {
        return PipaAskGarbage;
    }
    *number = n;
    if (n <= lastNumber) {
        return PipaAskOld;
    }
    if (l != 1u && (l < PIPA_LEVEL_OPEN || l > PIPA_LEVEL_TOP)) {
        return PipaAskGarbage;
    }
    if (l != 1u) {
        if (l > maxLevel) {
            return PipaAskCeiling;
        }
        next = nowLevel < PIPA_LEVEL_OPEN ? PIPA_LEVEL_OPEN : nowLevel + 1u;
        if (l != next) {
            return PipaAskJump;
        }
    }
    *level = l;
    return 0u;
}

/* The frequency that L and ALPHA of a PLL mean is that of the line, once or twice (the divider behind PLL0 is not
 * described anywhere), to 1 MHz.  Twice the slowest line is 610 MHz and no line is within 23 MHz of that. */
#define PIPA_PLL_NEAR_KHZ       1000u
static __inline int PipaPllIs(unsigned mode, unsigned l, unsigned alpha, unsigned khz)
{
    unsigned is, i, want;

    if ((mode & 0x80000001u) != 0x80000001u || mode == 0xFFFFFFFFu || l == 0u || l > 0xFFu || alpha > 0xFFFFu) {
        return 0;                               /* off, not locked, or nobody answers */
    }
    is = 19200u * l + ((19200u * alpha) >> 16);
    for (i = 1u; i <= 2u; i++) {
        want = i * khz;
        if (khz != 0u && is + PIPA_PLL_NEAR_KHZ >= want && is <= want + PIPA_PLL_NEAR_KHZ) {
            return 1;
        }
    }
    return 0;
}

/* ---- clock and memory bandwidth ---- the GMU gets no line above the one of this start and no line that asks for DDR */
static __inline int PipaVoteAllowed(unsigned gpuLevel, unsigned bwLevel, unsigned maxLevel)
{
    return gpuLevel >= 1u && gpuLevel <= maxLevel && maxLevel <= PIPA_LEVEL_TOP && bwLevel == 0u;
}

/* The word the GMU gets for a voltage level, as Linux a6xx_gmu_rpmh_arc_votes_init: the first level of the rail that
 * is at least the wanted one, and in mx the first that is at least it, else the highest one below. */
static __inline unsigned PipaArcVote(const unsigned short *rail, unsigned railCount,
                                     const unsigned short *mx, unsigned mxCount, unsigned level)
{
    unsigned p = 0, s = 0, j;

    for (j = 0; j < railCount; j++) {
        if (rail[j] >= level) {
            p = j;
            break;
        }
    }
    if (j == railCount) {
        return 0xFFFFFFFFu;                     /* the rail has no such level: no vote */
    }
    for (j = 0; j < mxCount; j++) {
        if (mx[j] >= level) {
            s = j;
            break;
        }
        if (mx[j] != 0) {
            s = j;
        }
    }
    return ((unsigned)rail[p] << 16) | (s << 8) | p;
}
#define PIPA_VOTE_GX_305        0x00400202u     /* gfx.lvl {0,48,64,..} level 64 -> index 2; mx.lvl {0,16,128,..} -> index 2 */
#define PIPA_VOTE_CX_GMU        0x00400202u     /* cx.lvl {0,16,64,..} level 48 -> 64 at index 2; mx index 2 */

/* ---- heat, 0.1 degrees C ---- 305 MHz is the slowest line, so too hot means off */
#define PIPA_HOT                850
#define PIPA_WARM               800             /* from here the GPU goes down to 305 MHz; up again only by a new LevelAsk */
#define PIPA_COOL               700             /* only below this a line up: 10 degrees, and the look a second later, before PIPA_WARM */
#define PIPA_NO_TEMP            0x7FFF
#define PIPA_BLIND              3u              /* looks in a row, one a second */

/* A status word of a TSENS sensor: bits 11:0 the temperature with a sign, bit 21 VALID.  No value: VALID is 0; the
 * word is all ones (a block without power or clock; it would otherwise be "-0.1 C, valid"); or the number is
 * outside what a running tablet can show (0.1 .. 125.0 C; "0.0" is also no value).  The other bits are not looked
 * at: what they read on this tablet is not on record. */
#define PIPA_TEMP_MIN           1
#define PIPA_TEMP_MAX           1250
static __inline int PipaTempOf(unsigned status)
{
    int t = (int)(status & 0xFFFu) - ((status & 0x800u) != 0 ? 0x1000 : 0);

    return (status & (1u << 21)) == 0 || status == 0xFFFFFFFFu || t < PIPA_TEMP_MIN || t > PIPA_TEMP_MAX
               ? PIPA_NO_TEMP : t;
}

/* what the watch does with this look: PipaDeadNo, PipaDeadHot or PipaDeadBlind */
static __inline int PipaHeatJudge(int temp, unsigned *blind)
{
    if (temp == PIPA_NO_TEMP) {
        return ++*blind >= PIPA_BLIND ? PipaDeadBlind : PipaDeadNo;
    }
    *blind = 0;
    return temp >= PIPA_HOT ? PipaDeadHot : PipaDeadNo;
}

/* ---- panel ---- */
static __inline int PipaPanelOk(int st, unsigned w, unsigned h, unsigned pitch, unsigned format, unsigned long long pa)
{
    return st >= 0 && w == 1800u && h == 2880u && pitch == 7200u && (format == 21u || format == 22u) && pa == 0x9C000000ull;
}
#define PIPA_LIT_MIN            41u             /* 1 % of 64 x 64 points of the framebuffer are not black */

/* What the watch says about the picture once a second (Parameters\ShowState).
 * 0 black: the GPU does not run, or the screen should show something and less than 1 % of the points are lit.
 * 1 picture: the GPU runs, the screen is on, the points are lit.
 * 2 off on purpose: the GPU runs and Windows itself switched the screen off (power button, standby).  Not a fault
 *   as long as the heartbeat goes on; a GPU that stops in that time gives 0 at once, and so does a screen that
 *   Windows switched on again and that stays black. */
enum { PipaShowBlack = 0, PipaShowPicture = 1, PipaShowOff = 2 };
static __inline int PipaShowState(int gpuRuns, int offAsked, unsigned lit)
{
    if (!gpuRuns) {
        return PipaShowBlack;
    }
    if (offAsked) {
        return PipaShowOff;
    }
    return lit >= PIPA_LIT_MIN ? PipaShowPicture : PipaShowBlack;
}

/* ---- firmware ---- the files of this tablet and no others; beside the .sys */
typedef struct { const wchar_t *Name; unsigned Length; unsigned char Sha[32]; } PIPA_FILE;
enum { PipaFwGmu = 0, PipaFwSqe = 1, PipaFwZap = 2 };
static const PIPA_FILE g_PipaFiles[3] = {
    { L"a650_gmu.bin", 41548u, { 0xdf, 0x79, 0xfa, 0x84, 0x82, 0xfc, 0xc7, 0x58, 0x7b, 0xb2, 0x39, 0xb9, 0xc9, 0xe2, 0xb2, 0x4b, 0xce, 0x47, 0x29, 0x89, 0x3b, 0x99, 0x0f, 0xe3, 0xf8, 0x2b, 0x30, 0xda, 0x81, 0x75, 0xb0, 0x1c } },
    { L"a650_sqe.fw", 31964u, { 0xc8, 0x63, 0xce, 0xac, 0x3a, 0x82, 0x3a, 0xf2, 0x15, 0x20, 0x5d, 0x78, 0x03, 0x77, 0x6b, 0xfd, 0xc6, 0x80, 0x98, 0xc2, 0xc2, 0xa5, 0xd2, 0xfd, 0x05, 0xb4, 0xaa, 0x77, 0xcd, 0x33, 0x6b, 0x4b } },
    { L"a650_zap.elf", 13964u, { 0x57, 0x47, 0xe9, 0xd6, 0x3a, 0x06, 0x70, 0x3b, 0x98, 0x75, 0x34, 0x7f, 0xfd, 0x1d, 0x01, 0xef, 0xf9, 0x7d, 0x83, 0x53, 0x71, 0x5e, 0xcd, 0xd6, 0x13, 0xd6, 0xbe, 0x8c, 0x76, 0x11, 0x18, 0x13 } },
};
