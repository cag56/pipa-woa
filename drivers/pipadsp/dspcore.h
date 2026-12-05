/*
 * dspcore.h -- pipadsp 0.1.0.2, pure logic (no WDK). Included by pipadsp_run.h (driver) and test/dsp*.c (host).
 * Own code; the SMEM/SMP2P structures were checked against the JopangJovan umi port (BSD-2-Clause-Patent,
 * Source/Audio/umi_adsp.c:93-96) and against upstream Linux v6.18 (mdt_loader.c, smem.c, qcom_scm-smc.c, qcom_scm.h;
 * read for reference only, not copied into this repository).
 *
 * Contents:
 *   1. Description of the two subsystems (ADSP, SLPI): PAS id, pipa carveout, SMEM host, IPCC client.
 *   2. MBN/MDT parsing (Qualcomm ELF32): header, phdr, hash segment, LOAD segments, relocation, placement in the carveout,
 *      metadata for PAS INIT_IMAGE (= ehdr_size + hash, as qcom_mdt_read_metadata).
 *   3. SMEM: TOC, partition headers, walk of the uncached/cached lists -- through a windowed reader (only the header page,
 *      the TOC page, the APPS partitions and the global one; partitions of other hosts are never read, as in Linux smem.c).
 *   4. Physical-address allow-list of mode 1 (SMEM, TCSR mutex 3, apps SMMU GR0) and an overlap check against Windows RAM.
 *   5. Gates: mode (0 nothing, 1 read, 2 SCM probe, 3 PIL SLPI, 4 PIL ADSP), Pend across boots, one risky module.
 *   6. SCM: function IDs, the mode 2 ALLOW-LIST (gDspScmWl: only IS_CALL_AVAIL and PAS_IS_SUPPORTED, value arguments, no
 *      memory and no state change) and the retry policy (INTERRUPTED/EBUSY). The smc instruction itself lives only in dspsmc.asm (DSP_SMC_PROBE).
 *   7. LCX/LMX votes: aggregation (max over clients) -- contract with pipapep (variant A: pipapep owns TCS0/QMP).
 */
#ifndef DSPCORE_H
#define DSPCORE_H

#ifndef DSP_SMC_ALLOWED
#define DSP_SMC_ALLOWED 0          /* 0: modes 2+ (SMC/PIL) are refused in the build and act as 1. 1 -- host tests only. */
#endif
#if defined(_KERNEL_MODE) && DSP_SMC_ALLOWED
#error "DSP_SMC_ALLOWED != 0 is for host tests only: kernel build of pipadsp 0.1 must not contain SMC/PIL paths"
#endif
/* Mode 2 (maintainer decision): ONLY an SCM probe without memory. 1 -- the driver contains dspsmc.asm (one smc
 * instruction) and makes only the calls in gDspScmWl; PAS_INIT/MEM_SETUP/AUTH_AND_RESET/SHUTDOWN and MP_ASSIGN -- never (separate decisions). */
#ifndef DSP_SMC_PROBE
#define DSP_SMC_PROBE 0            /* default 0 (no smc); pipadsp.vcxproj sets 1 for the D5 build */
#endif

typedef unsigned char      dsp_u8;
typedef unsigned short     dsp_u16;
typedef unsigned int       dsp_u32;
typedef unsigned long long dsp_u64;

#define DSP_VER          0x00000105u   /* 0.1.0.5 */
#define DSP_PAGE         0x1000u

/* ------------------------------------------------------------------ 1. subsystems */
#define DSP_SS_ADSP      0u
#define DSP_SS_SLPI      1u
#define DSP_SS_N         2u

typedef struct _DSP_SS {
    dsp_u32 PasId;                     /* qcom_q6v5_pas.c:903-917 (adsp 1), :1218-1231 (slpi 12) */
    dsp_u64 Base;                      /* carveout pipa: sm8250-xiaomi-pipa.dts:260-267 */
    dsp_u32 Size;
    dsp_u32 SmemHost;                  /* remote-pid: sm8250.dtsi:877 (adsp 2), :926 (slpi 3) */
    dsp_u32 SmemOut, SmemIn;           /* qcom,smem = <in>, <out>: dtsi:870 (443, 429), :918 (481, 430) */
    dsp_u32 IpccClient;                /* IPCC_CLIENT_LPASS 3, IPCC_CLIENT_SLPI 4 (umi_adsp.c:42, umi_slpi.c:42) */
} DSP_SS;

static const DSP_SS gDspSs[DSP_SS_N] = {
    {  1u, 0x8BB00000ULL, 0x02500000u, 2u, 429u, 443u, 3u },
    { 12u, 0x88C00000ULL, 0x02F00000u, 3u, 430u, 481u, 4u },
};

/* ------------------------------------------------------------------ 2. MBN/MDT */
#define DSP_ELF_MAXPH        64u
#define DSP_PT_LOAD          1u
#define DSP_MDT_TYPE_MASK    (7u << 24)
#define DSP_MDT_TYPE_HASH    (2u << 24)
#define DSP_MDT_RELOC        (1u << 27)
#define DSP_EM_QDSP6         164u

#define DSP_E_OK         0u
#define DSP_E_SHORT      1u            /* buffer smaller than ehdr or the phdr table */
#define DSP_E_MAGIC      2u
#define DSP_E_CLASS      3u            /* not ELF32 / not little-endian */
#define DSP_E_MACH       4u
#define DSP_E_PHENT      5u
#define DSP_E_PHNUM      6u
#define DSP_E_EHDR0      7u            /* phdr[0] does not cover ehdr+phdr or extends past the buffer */
#define DSP_E_NOHASH     8u
#define DSP_E_TWOHASH    9u
#define DSP_E_HASHRANGE  10u           /* hash segment outside the file/buffer, or empty */
#define DSP_E_SEGRANGE   11u           /* segment contents outside the file */
#define DSP_E_FSZMSZ     12u           /* p_filesz > p_memsz (mdt_loader.c:402) */
#define DSP_E_NOLOAD     13u
#define DSP_E_MIXRELOC   14u           /* some segments are relocatable, some are not */
#define DSP_E_SPAN       15u           /* span > carveout */
#define DSP_E_PLACE      16u           /* segment outside the carveout */
#define DSP_E_OVERFLOW   17u
#define DSP_E_ALIGN      18u           /* lowest address not aligned to 4 KiB */

typedef struct _DSP_PHDR { dsp_u32 Type, Off, Va, Pa, Fsz, Msz, Flags, Align; } DSP_PHDR;

typedef struct _DSP_IMG {
    dsp_u32 Err, ErrIdx;
    dsp_u32 Phnum, Machine, Entry;
    dsp_u32 EhdrSize;                  /* phdr[0].p_filesz (mdt_loader.c:197) */
    dsp_u32 HashIdx, HashOff, HashSize;
    dsp_u32 MetaLen;                   /* EhdrSize + HashSize */
    dsp_u32 Nload, Nreloc, MaxFsz;
    dsp_u64 Lo, Hi;                    /* Hi = max ALIGN(pa+memsz, 4K) (mdt_loader.c:274-275) */
    dsp_u64 Span;
} DSP_IMG;

static dsp_u32 DspLe32(const dsp_u8 *p) { return (dsp_u32)p[0] | ((dsp_u32)p[1] << 8) | ((dsp_u32)p[2] << 16) | ((dsp_u32)p[3] << 24); }
static dsp_u32 DspLe16(const dsp_u8 *p) { return (dsp_u32)p[0] | ((dsp_u32)p[1] << 8); }

static int DspPhLoadable(const DSP_PHDR *p)          /* mdt_loader.c:53-65 */
{
    return p->Type == DSP_PT_LOAD && (p->Flags & DSP_MDT_TYPE_MASK) != DSP_MDT_TYPE_HASH && p->Msz != 0;
}

static dsp_u32 DspElfFail(DSP_IMG *m, dsp_u32 e, dsp_u32 i) { if (m->Err == DSP_E_OK) { m->Err = e; m->ErrIdx = i; } return e; }

/*
 * b/blen -- the first blen bytes of the file (must contain ehdr, phdr and the hash segment); fileSize -- the full file size (segment
 * bounds). ph -- output, ph[phmax]. Returns DSP_E_*.
 */
static dsp_u32 DspElfParse(const dsp_u8 *b, dsp_u32 blen, dsp_u64 fileSize, DSP_PHDR *ph, dsp_u32 phmax, DSP_IMG *m)
{
    dsp_u32 i, phoff, phent, phnum, nhash = 0;
    dsp_u64 tab, hashEnd;

    for (i = 0; i < sizeof(*m); i++) ((dsp_u8 *)m)[i] = 0;
    m->Lo = ~0ULL;
    if (b == 0 || blen < 52 || fileSize < blen) return DspElfFail(m, DSP_E_SHORT, 0);
    if (b[0] != 0x7F || b[1] != 'E' || b[2] != 'L' || b[3] != 'F') return DspElfFail(m, DSP_E_MAGIC, 0);
    if (b[4] != 1 || b[5] != 1) return DspElfFail(m, DSP_E_CLASS, 0);
    m->Machine = DspLe16(b + 18);
    m->Entry = DspLe32(b + 24);
    if (m->Machine != DSP_EM_QDSP6) return DspElfFail(m, DSP_E_MACH, 0);
    phoff = DspLe32(b + 28);
    phent = DspLe16(b + 42);
    phnum = DspLe16(b + 44);
    m->Phnum = phnum;
    if (phent != 32) return DspElfFail(m, DSP_E_PHENT, 0);
    if (phnum < 2 || phnum > DSP_ELF_MAXPH || phnum > phmax) return DspElfFail(m, DSP_E_PHNUM, 0);
    tab = (dsp_u64)phoff + (dsp_u64)phnum * 32u;
    if (phoff < 52 || tab > blen) return DspElfFail(m, DSP_E_SHORT, 0);
    for (i = 0; i < phnum; i++) {
        const dsp_u8 *p = b + phoff + 32u * i;
        ph[i].Type = DspLe32(p);      ph[i].Off = DspLe32(p + 4);  ph[i].Va = DspLe32(p + 8);     ph[i].Pa = DspLe32(p + 12);
        ph[i].Fsz = DspLe32(p + 16);  ph[i].Msz = DspLe32(p + 20); ph[i].Flags = DspLe32(p + 24); ph[i].Align = DspLe32(p + 28);
    }
    /* metadata = ehdr_size bytes from the start of the file + the hash segment (mdt_loader.c:197-224) */
    m->EhdrSize = ph[0].Fsz;
    if (ph[0].Off != 0 || m->EhdrSize < tab || m->EhdrSize > blen) return DspElfFail(m, DSP_E_EHDR0, 0);
    for (i = 1; i < phnum; i++) {
        if ((ph[i].Flags & DSP_MDT_TYPE_MASK) != DSP_MDT_TYPE_HASH) continue;
        if (nhash++ == 0) m->HashIdx = i;
    }
    if (nhash == 0) return DspElfFail(m, DSP_E_NOHASH, 0);
    if (nhash > 1) return DspElfFail(m, DSP_E_TWOHASH, 0);
    m->HashSize = ph[m->HashIdx].Fsz;
    /* split .mdt: hash right after ehdr (mdt_loader.c:207-210); whole .mbn: at p_offset (:211-214) */
    m->HashOff = ((dsp_u64)m->EhdrSize + m->HashSize == fileSize) ? m->EhdrSize : ph[m->HashIdx].Off;
    hashEnd = (dsp_u64)m->HashOff + m->HashSize;
    if (m->HashSize == 0 || hashEnd > fileSize || hashEnd > blen) return DspElfFail(m, DSP_E_HASHRANGE, m->HashIdx);
    m->MetaLen = m->EhdrSize + m->HashSize;

    for (i = 0; i < phnum; i++) {
        const DSP_PHDR *p = &ph[i];
        dsp_u64 end;
        if (!DspPhLoadable(p)) continue;
        if (p->Fsz > p->Msz) return DspElfFail(m, DSP_E_FSZMSZ, i);
        if (p->Fsz != 0 && (dsp_u64)p->Off + p->Fsz > fileSize) return DspElfFail(m, DSP_E_SEGRANGE, i);
        end = ((dsp_u64)p->Pa + p->Msz + (DSP_PAGE - 1)) & ~(dsp_u64)(DSP_PAGE - 1);
        if (end > 0x100000000ULL) return DspElfFail(m, DSP_E_OVERFLOW, i);
        m->Nload++;
        if (p->Flags & DSP_MDT_RELOC) m->Nreloc++;
        if (p->Pa < m->Lo) m->Lo = p->Pa;
        if (end > m->Hi) m->Hi = end;
        if (p->Fsz > m->MaxFsz) m->MaxFsz = p->Fsz;
    }
    if (m->Nload == 0) return DspElfFail(m, DSP_E_NOLOAD, 0);
    if (m->Nreloc != 0 && m->Nreloc != m->Nload) return DspElfFail(m, DSP_E_MIXRELOC, 0);
    if (m->Lo & (DSP_PAGE - 1)) return DspElfFail(m, DSP_E_ALIGN, 0);
    m->Span = m->Hi - m->Lo;
    return DSP_E_OK;
}

/* Load plan into the carveout. Linux: mem_setup(pas, mem_phys, max-min) only for relocatable images (mdt_loader.c:293-294);
 * a segment goes at offset p_paddr - mem_reloc, where mem_reloc = min_addr for relocatable images (:375-380), bounded by mem_size (:395-398). */
typedef struct _DSP_PLAN {
    dsp_u32 Err, ErrIdx;
    dsp_u32 NeedMemSetup;
    dsp_u64 MemBase, MemSize;          /* MEM_SETUP arguments */
    dsp_u64 Reloc;                     /* mem_reloc */
} DSP_PLAN;

static dsp_u32 DspPlan(const DSP_PHDR *ph, const DSP_IMG *m, dsp_u64 base, dsp_u64 size, DSP_PLAN *p)
{
    dsp_u32 i;
    p->Err = DSP_E_OK; p->ErrIdx = 0; p->NeedMemSetup = 0; p->MemBase = base; p->MemSize = 0; p->Reloc = base;
    if (m->Err != DSP_E_OK) { p->Err = m->Err; return p->Err; }
    if (base & (DSP_PAGE - 1)) { p->Err = DSP_E_ALIGN; return p->Err; }
    if (m->Span == 0 || m->Span > size) { p->Err = DSP_E_SPAN; return p->Err; }
    if (m->Nreloc) { p->NeedMemSetup = 1; p->MemSize = m->Span; p->Reloc = m->Lo; }
    for (i = 0; i < m->Phnum; i++) {
        dsp_u64 dst, off;
        if (!DspPhLoadable(&ph[i])) continue;
        dst = m->Nreloc ? base + ((dsp_u64)ph[i].Pa - m->Lo) : (dsp_u64)ph[i].Pa;
        if (dst < base) { p->Err = DSP_E_PLACE; p->ErrIdx = i; return p->Err; }
        off = dst - base;
        if (off + ph[i].Msz > size) { p->Err = DSP_E_PLACE; p->ErrIdx = i; return p->Err; }
    }
    return DSP_E_OK;
}

/* Metadata for PAS INIT_IMAGE: out[0..EhdrSize) = file[0..EhdrSize), then the hash. Returns MetaLen or 0. */
static dsp_u32 DspMeta(const dsp_u8 *b, dsp_u32 blen, const DSP_IMG *m, dsp_u8 *out, dsp_u32 outmax)
{
    dsp_u32 i;
    if (m->Err != DSP_E_OK || m->MetaLen > outmax || m->EhdrSize > blen || (dsp_u64)m->HashOff + m->HashSize > blen) return 0;
    for (i = 0; i < m->EhdrSize; i++) out[i] = b[i];
    for (i = 0; i < m->HashSize; i++) out[m->EhdrSize + i] = b[m->HashOff + i];
    return m->MetaLen;
}

static dsp_u32 DspFnv1a(const dsp_u8 *p, dsp_u32 n, dsp_u32 h)
{
    dsp_u32 i;
    for (i = 0; i < n; i++) { h ^= p[i]; h *= 16777619u; }
    return h;
}
#define DSP_FNV_INIT 2166136261u

/* Metadata fingerprint without a copy (for the driver log; on the host tools/dsp_fw_check.py computes the same). */
static dsp_u32 DspMetaFnv(const dsp_u8 *b, dsp_u32 blen, const DSP_IMG *m)
{
    if (m->Err != DSP_E_OK || m->EhdrSize > blen || (dsp_u64)m->HashOff + m->HashSize > blen) return 0;
    return DspFnv1a(b + m->HashOff, m->HashSize, DspFnv1a(b, m->EhdrSize, DSP_FNV_INIT));
}

/* ------------------------------------------------------------------ 3. SMEM */
#define DSP_PA_SMEM          0x80900000ULL     /* sm8250.dtsi:786-789; UEFI map: a separate Reserved entry */
#define DSP_SMEM_SIZE        0x00200000u
#define DSP_SMEM_TOC_OFF     (DSP_SMEM_SIZE - DSP_PAGE)   /* smem.c:1071 */
#define DSP_SMEM_MAXPART     64u
#define DSP_SMEM_HOST_APPS   0u
#define DSP_SMEM_GLOBAL      0xFFFEu
#define DSP_SMEM_CANARY      0xA5A5u
#define DSP_SMEM_SOCINFO     137u
#define DSP_SMEM_MAXWALK     1024u

#define DSP_SE_OK        0u
#define DSP_SE_READ      1u            /* the reader refused (outside the window or SEH) */
#define DSP_SE_TOCMAGIC  2u
#define DSP_SE_TOCVER    3u
#define DSP_SE_TOCCOUNT  4u
#define DSP_SE_ENTRY     5u            /* TOC entry outside SMEM (0.1.0.4: the entry is skipped, the rest is read; Dsp_TocBad*) */
#define DSP_SE_PRTMAGIC  6u
#define DSP_SE_PRTHOST   7u
#define DSP_SE_PRTSIZE   8u
#define DSP_SE_FREE      9u            /* free_uncached/free_cached are inconsistent */
#define DSP_SE_CANARY    10u
#define DSP_SE_ITEM      11u           /* entry size/offset goes out of bounds */
#define DSP_SE_WALK      12u           /* too many entries */
#define DSP_SE_NOPART    13u
#define DSP_SE_FOREIGN   14u           /* attempt to read a partition of other hosts -- forbidden */

/* Reader: 0 = ok. off -- offset from DSP_PA_SMEM, multiple of 4; len is a multiple of 4. The driver allows only the windows that are open right now. */
typedef int (*DSP_RD)(void *ctx, dsp_u32 off, void *dst, dsp_u32 len);

typedef struct _DSP_PART { dsp_u32 Off, Size, Flags, Cl; dsp_u32 H0, H1; } DSP_PART;
#define DSP_TOC_DG_N     16u           /* 0.1.0.4: how many of the first TOC entries are written raw to the registry */
typedef struct _DSP_TOC  {
    dsp_u32 N; DSP_PART P[DSP_SMEM_MAXPART];       /* 0.1.0.5: only APPS/global entries that passed the bounds checks (only these
                                                     * may be mapped); foreign ones never get here at all */
    dsp_u32 Skip;                      /* 0.1.0.5: non-empty entries of other hosts (and the TOC page itself, hosts 0xFFFF/0xFFFF),
                                        * silently skipped BEFORE the bounds check, as in Linux (Dsp_TocSkipHost) */
    /* 0.1.0.4, diagnostics of the S1-A boot (Dsp_RdErr 5, Dsp_SmemParts 0, Dsp_Reads 22 = entry 0 rejected): */
    dsp_u32 Hdr[4];                    /* first 16 bytes of the TOC page: magic, version, num_entries, reserved[0] */
    dsp_u32 Num, Bad, BadIdx, BadWhy;  /* num_entries; how many were rejected; first rejected one and why (DspTocWhy) */
    dsp_u32 BadRaw[12];                /* raw 48 bytes of the first rejected entry */
    dsp_u32 E[DSP_TOC_DG_N][3];        /* raw offset, size, host0 | host1 << 16 of the first entries (including empty ones) */
    dsp_u32 RawOff[DSP_SMEM_MAXPART], RawSize[DSP_SMEM_MAXPART];   /* all entries: for the overlap check */
    dsp_u32 RawH[DSP_SMEM_MAXPART];    /* 0.1.0.5: host0 | host1 << 16 of all entries (host filter before the bounds checks) */
} DSP_TOC;

/* Partitions that may be read: those where APPS is one of the hosts, and the global one (0xFFFE, 0xFFFE). smem.c:983-998, :1030-1039. */
static int DspSmemPartAllowed(dsp_u32 h0, dsp_u32 h1)
{
    if (h0 == DSP_SMEM_GLOBAL && h1 == DSP_SMEM_GLOBAL) return 1;
    return h0 == DSP_SMEM_HOST_APPS || h1 == DSP_SMEM_HOST_APPS;
}

/* SMEM header (page 0): version[7] at +64+7*4, initialized at +192 (smem.c:125-137, :871, :1182). */
static dsp_u32 DspSmemHdr(DSP_RD rd, void *ctx, dsp_u32 *ver, dsp_u32 *init)
{
    if (rd(ctx, 64u + 7u * 4u, ver, 4) != 0) return DSP_SE_READ;
    if (rd(ctx, 192u, init, 4) != 0) return DSP_SE_READ;
    return DSP_SE_OK;
}

/* 0.1.0.4: why a TOC entry was rejected (0 = fine). Bits: 0x1 offset < 4 KiB (header page), 0x2 offset not a multiple of 4,
 * 0x4 size not a multiple of 4, 0x8 size < 32 (smaller than a partition header), 0x10 the end reaches the TOC page (> size - 4 KiB),
 * 0x20 the end is outside SMEM (> DSP_SMEM_SIZE, including overflow), 0x40 (DspSmemToc) overlaps any other non-empty
 * TOC entry, foreign or rejected alike (protection against an APPS/global entry that points into a foreign partition: XPU). Linux (smem.c, qcom_smem_partition_header) does not check the
 * entry->offset/size against the region [unconfirmed, from memory] -- we are stricter: such a partition is not mapped. */
static dsp_u32 DspTocWhy(dsp_u32 off, dsp_u32 size)
{
    dsp_u64 end = (dsp_u64)off + size;
    dsp_u32 w = 0;
    if (off < DSP_PAGE) w |= 0x1u;
    if (off & 3u) w |= 0x2u;
    if (size & 3u) w |= 0x4u;
    if (size < 32u) w |= 0x8u;
    if (end > DSP_SMEM_TOC_OFF) w |= 0x10u;
    if (end > DSP_SMEM_SIZE) w |= 0x20u;
    return w;
}

/* TOC. 0.1.0.4: an out-of-bounds or overlapping entry does NOT stop parsing -- it is skipped (it does not reach t->P, so it is
 * never mapped), the raw values of the first such entry go to t->Bad*; DSP_SE_ENTRY is returned, and t->P holds all the good entries.
 * Two passes: first all entries (within the TOC page), then classification with overlaps.
 * 0.1.0.5 (boot S1-A2: TocBad 1 on entry 0 = the TOC page itself, 0x1FF000/0x1000, hosts 0xFFFF/0xFFFF, BadWhy 0x10):
 * order as in Linux qcom_smem [unconfirmed, from memory: qcom_smem_enumerate_partitions and qcom_smem_set_global_partition]:
 * offset == 0 or size == 0 -> skip; THEN hosts: only an entry where host0 or host1 = APPS (0), or both =
 * GLOBAL (0xFFFE), is taken (DspSmemPartAllowed); others are silently skipped (t->Skip, NOT t->Bad) without a bounds check; ONLY THEN the bounds
 * DspTocWhy -- not relaxed. The 0x40 overlap and above is counted against ALL non-empty entries, foreign ones too. */
static dsp_u32 DspSmemToc(DSP_RD rd, void *ctx, DSP_TOC *t)
{
    dsp_u8 h[32], e[48];
    dsp_u32 i, k, n, w;
    t->N = 0; t->Num = 0; t->Bad = 0; t->Skip = 0; t->BadIdx = 0xFFFFFFFFu; t->BadWhy = 0;
    for (k = 0; k < 4; k++) t->Hdr[k] = 0;
    for (k = 0; k < 12; k++) t->BadRaw[k] = 0;
    for (k = 0; k < DSP_TOC_DG_N; k++) t->E[k][0] = t->E[k][1] = t->E[k][2] = 0;
    if (rd(ctx, DSP_SMEM_TOC_OFF, h, sizeof(h)) != 0) return DSP_SE_READ;
    for (k = 0; k < 4; k++) t->Hdr[k] = DspLe32(h + 4u * k);   /* before the magic check: shows what lies on the page */
    if (h[0] != '$' || h[1] != 'T' || h[2] != 'O' || h[3] != 'C') return DSP_SE_TOCMAGIC;
    if (DspLe32(h + 4) != 1) return DSP_SE_TOCVER;
    n = DspLe32(h + 8);
    t->Num = n;
    if (n > DSP_SMEM_MAXPART || 32u + 48u * n > DSP_PAGE) return DSP_SE_TOCCOUNT;
    for (i = 0; i < n; i++) {
        if (rd(ctx, DSP_SMEM_TOC_OFF + 32u + 48u * i, e, sizeof(e)) != 0) return DSP_SE_READ;
        t->RawOff[i] = DspLe32(e); t->RawSize[i] = DspLe32(e + 4); t->RawH[i] = DspLe32(e + 12);
        if (i < DSP_TOC_DG_N) { t->E[i][0] = t->RawOff[i]; t->E[i][1] = t->RawSize[i]; t->E[i][2] = DspLe32(e + 12); }
    }
    for (i = 0; i < n; i++) {
        dsp_u32 off = t->RawOff[i], size = t->RawSize[i];
        if (off == 0 || size == 0) continue;                           /* smem.c:1027-1029 */
        if (!DspSmemPartAllowed(t->RawH[i] & 0xFFFFu, t->RawH[i] >> 16)) { t->Skip++; continue; }   /* 0.1.0.5: hosts BEFORE the bounds */
        w = DspTocWhy(off, size);
        for (k = 0; k < n; k++)
            if (k != i && t->RawOff[k] != 0 && t->RawSize[k] != 0 &&
                (dsp_u64)off < (dsp_u64)t->RawOff[k] + t->RawSize[k] && (dsp_u64)t->RawOff[k] < (dsp_u64)off + size) w |= 0x40u;
        if (rd(ctx, DSP_SMEM_TOC_OFF + 32u + 48u * i, e, sizeof(e)) != 0) return DSP_SE_READ;
        if (w != 0) {
            if (t->Bad++ == 0) {
                t->BadIdx = i; t->BadWhy = w;
                for (k = 0; k < 12; k++) t->BadRaw[k] = DspLe32(e + 4u * k);
            }
            continue;                                                  /* not in t->P => never mapped */
        }
        t->P[t->N].Off = off; t->P[t->N].Size = size; t->P[t->N].Flags = DspLe32(e + 8);
        t->P[t->N].H0 = DspLe16(e + 12); t->P[t->N].H1 = DspLe16(e + 14); t->P[t->N].Cl = DspLe32(e + 16);
        t->N++;
    }
    return t->Bad ? DSP_SE_ENTRY : DSP_SE_OK;
}

/* Index of the partition of a host pair (in either order), or -1. A pair without APPS that is not global is always -1. */
static int DspSmemFind(const DSP_TOC *t, dsp_u32 a, dsp_u32 b)
{
    dsp_u32 i;
    if (!DspSmemPartAllowed(a, b)) return -1;
    for (i = 0; i < t->N; i++)
        if ((t->P[i].H0 == a && t->P[i].H1 == b) || (t->P[i].H0 == b && t->P[i].H1 == a)) return (int)i;
    return -1;
}

typedef struct _DSP_ITEM { dsp_u32 Id, Off, Size; } DSP_ITEM;   /* Off -- from DSP_PA_SMEM, the item contents */

/* Partition walk (smem.c:590-650). Reads ONLY [p->Off, p->Off+p->Size). Writes up to max elements into it, *n -- how many. */
static dsp_u32 DspSmemItems(DSP_RD rd, void *ctx, const DSP_PART *p, DSP_ITEM *it, dsp_u32 max, dsp_u32 *n)
{
    dsp_u8 h[32], e[16];
    dsp_u32 fu, fc, size, at, walk = 0, sb;
    *n = 0;
    if (!DspSmemPartAllowed(p->H0, p->H1)) return DSP_SE_FOREIGN;
    if (rd(ctx, p->Off, h, sizeof(h)) != 0) return DSP_SE_READ;
    if (h[0] != '$' || h[1] != 'P' || h[2] != 'R' || h[3] != 'T') return DSP_SE_PRTMAGIC;
    if (!((DspLe16(h + 4) == p->H0 && DspLe16(h + 6) == p->H1) || (DspLe16(h + 4) == p->H1 && DspLe16(h + 6) == p->H0)))
        return DSP_SE_PRTHOST;
    size = DspLe32(h + 8);
    if (size != p->Size) return DSP_SE_PRTSIZE;
    fu = DspLe32(h + 12); fc = DspLe32(h + 16);
    if (fu < 32u || fu > fc || fc > size) return DSP_SE_FREE;
    for (at = 32u; at + 16u <= fu;) {
        dsp_u32 esz, pd, ph, next;
        if (++walk > DSP_SMEM_MAXWALK) return DSP_SE_WALK;
        if (rd(ctx, p->Off + at, e, sizeof(e)) != 0) return DSP_SE_READ;
        if (DspLe16(e) != DSP_SMEM_CANARY) return DSP_SE_CANARY;
        esz = DspLe32(e + 4); pd = DspLe16(e + 8); ph = DspLe16(e + 10);
        next = at + 16u + ph + esz;
        if (esz > size || pd > esz || next < at || next > fu || (next & 3u)) return DSP_SE_ITEM;
        if (*n < max) { it[*n].Id = DspLe16(e + 2); it[*n].Off = p->Off + at + 16u + ph; it[*n].Size = esz - pd; }
        (*n)++;
        at = next;
    }
    /* the cached list grows down from the end; an entry sits AFTER its item (smem.c:620-650) */
    if (p->Cl == 0 || (p->Cl & (p->Cl - 1)) || p->Cl > DSP_PAGE) return DSP_SE_OK;
    sb = (16u + p->Cl - 1u) & ~(p->Cl - 1u);
    for (at = size - sb; at > fc && at < size;) {
        dsp_u32 esz, pd;
        if (++walk > DSP_SMEM_MAXWALK) return DSP_SE_WALK;
        if (rd(ctx, p->Off + at, e, sizeof(e)) != 0) return DSP_SE_READ;
        if (DspLe16(e) != DSP_SMEM_CANARY) return DSP_SE_CANARY;
        esz = DspLe32(e + 4); pd = DspLe16(e + 8);
        if (pd > esz || esz > at || at - esz < fc || (esz & 3u)) return DSP_SE_ITEM;
        if (*n < max) { it[*n].Id = DspLe16(e + 2); it[*n].Off = p->Off + at - esz; it[*n].Size = esz - pd; }
        (*n)++;
        if (esz + sb > at) break;
        at -= esz + sb;
    }
    return DSP_SE_OK;
}

/* Presence mask of DSP items: bit0 out (429/430), bit1 in (443/481), bits 2-4 GLINK 478/479/480. Before the DSP starts
 * we expect in/480 = 0 (the DSP creates them itself). */
static dsp_u32 DspItemMask(const DSP_ITEM *it, dsp_u32 n, const DSP_SS *s)
{
    dsp_u32 i, m = 0;
    for (i = 0; i < n; i++) {
        if (it[i].Id == s->SmemOut) m |= 1u;
        else if (it[i].Id == s->SmemIn) m |= 2u;
        else if (it[i].Id >= 478u && it[i].Id <= 480u) m |= 4u << (it[i].Id - 478u);
    }
    return m;
}

/* ------------------------------------------------------------------ 4. mode 1 addresses */
#define DSP_PA_TCSR_LOCK3    0x01F43000ULL     /* tcsr_mutex 0x1F40000 (dtsi:2625-2628), stride 0x1000
                                                * (qcom_hwspinlock.c:135), SMEM hwlock 3 (dtsi:865) */
#define DSP_PA_SMMU_GR0      0x15000000ULL     /* apps_smmu (dtsi:5861-5863); only ID0 and SMR, like pipasmmu readmin */
#define DSP_SMMU_ID0         0x020u
#define DSP_SMMU_SMR(i)      (0x800u + 4u * (i))
#define DSP_SMMU_MAXSMR      128u

typedef struct _DSP_PA { dsp_u64 Pa; dsp_u32 Len; } DSP_PA;
static const DSP_PA gDspPaRd[3] = {
    { DSP_PA_SMEM, DSP_SMEM_SIZE }, { DSP_PA_TCSR_LOCK3, DSP_PAGE }, { DSP_PA_SMMU_GR0, DSP_PAGE },
};

/* Mode 1 maps only inside the allow-list (and only for reading). */
static int DspPaAllowed(dsp_u64 pa, dsp_u64 len)
{
    dsp_u32 i;
    if (len == 0 || pa + len < pa) return 0;
    for (i = 0; i < 3; i++)
        if (pa >= gDspPaRd[i].Pa && pa + len <= gDspPaRd[i].Pa + gDspPaRd[i].Len) return 1;
    return 0;
}

static int DspOverlap(dsp_u64 a, dsp_u64 alen, dsp_u64 b, dsp_u64 blen)
{
    return alen != 0 && blen != 0 && a < b + blen && b < a + alen;
}

/* TCSR mutex value: 0 free, 1 = APPS (qcom_hwspinlock.c:19), anything else -- the id of a remote processor. */
#define DSP_LOCK_FREE   0u
#define DSP_LOCK_APPS   1u

/* SMMUv2 SMR without EXIDS: VALID[31], MASK[30:16], ID[14:0]. */
static int DspSmrMatch(dsp_u32 smr, dsp_u32 sid)
{
    dsp_u32 id = smr & 0x7FFFu, mask = (smr >> 16) & 0x7FFFu;
    return (smr >> 31) != 0 && (((sid ^ id) & ~mask) & 0x7FFFu) == 0;
}
static const dsp_u32 gDspSids[5] = { 0x0541u, 0x0542u, 0x0543u, 0x1801u, 0x1803u };   /* dtsi:3124-3136, :6044, :6070 */

/* ------------------------------------------------------------------ 5. modes and gates */
#define DSP_M_OFF      0u
#define DSP_M_READ     1u
#define DSP_M_SCMPROBE 2u              /* IS_CALL_AVAIL + PAS_IS_SUPPORTED, no memory */
#define DSP_M_PILSLPI  3u
#define DSP_M_PILADSP  4u

#define DSP_RD_FW      0x1u            /* firmware headers from disk + carveout/SMEM check against Windows RAM (no MMIO) */
#define DSP_RD_SMEM    0x2u
#define DSP_RD_TCSR    0x4u
#define DSP_RD_SMR     0x8u
#define DSP_RD_MMIO    (DSP_RD_SMEM | DSP_RD_TCSR | DSP_RD_SMR)
#define DSP_RD_COMBO   (DSP_RD_SMEM | DSP_RD_TCSR)   /* 0.1.0.3, boot S1-A: SMEM and mutex 3 together */

#define DSP_REJ_MODE   0x1u            /* DspMode > 4 => 0 */
#define DSP_REJ_BUILD  0x2u            /* mode 2+ in a build without DSP_SMC_ALLOWED => 1 */
#define DSP_REJ_MULTI  0x4u            /* 0.1.0.3: SMR together with SMEM/TCSR -- SMR is rejected (SMR only in a separate boot) */
#define DSP_REJ_MMIO2  0x8u            /* mode 2: the MMIO bits of DspRd are ignored (the only risk of this boot is the SMC) */
#define DSP_REJ_KEY    0x10u           /* DspMode 2 without DspSmcProbe = 1 => 1 */

/* probeKey -- the DspSmcProbe value (default 0; the driver resets it to 0 before the first SMC: one probe per human "yes"). */
static dsp_u32 DspModeEff(dsp_u32 raw, dsp_u32 probeKey, dsp_u32 *rej)
{
    if (raw == DSP_M_OFF || raw == DSP_M_READ) return raw;
    if (raw > DSP_M_PILADSP) { *rej |= DSP_REJ_MODE; return DSP_M_OFF; }
    if (raw == DSP_M_SCMPROBE) {
#if DSP_SMC_PROBE
        if (probeKey == 1u) return DSP_M_SCMPROBE;
        *rej |= DSP_REJ_KEY;
#else
        (void)probeKey;
        *rej |= DSP_REJ_BUILD;
#endif
        return DSP_M_READ;
    }
#if DSP_SMC_ALLOWED
    return raw;
#else
    *rej |= DSP_REJ_BUILD;
    return DSP_M_READ;
#endif
}

/* MMIO bits of this boot (0.1.0.3: S1-1..S1-3 = one boot A, DspRd 1|2|4). SMEM and TCSR may be combined; they are read in
 * turn (SMEM, then TCSR) under one Dsp_Pend, with Dsp_RdStep (which bit is in flight) on disk. SMR (GR0 apps SMMU under QHEE) --
 * only alone: together with others it is rejected (Dsp_Rej |= DSP_REJ_MULTI). */
static dsp_u32 DspMmioSet(dsp_u32 rdmask, dsp_u32 *rej)
{
    dsp_u32 m = rdmask & DSP_RD_MMIO;
    if ((m & DSP_RD_SMR) && (m & DSP_RD_COMBO)) { *rej |= DSP_REJ_MULTI; m &= ~DSP_RD_SMR; }
    return m;
}

#define DSP_W_ON        0u
#define DSP_W_OFF       1u             /* DspMode 0 or the bit is not set */
#define DSP_W_KILL      2u             /* Dsp_AutoKill != 0 (cleared only by a human) */
#define DSP_W_PENDPREV  3u             /* Dsp_Pend left from the previous boot => auto-kill has just been set */
#define DSP_W_ONE       4u             /* another risky module is active in this boot */
#define DSP_W_PEND      5u             /* Pend=1 was not written to disk */
#define DSP_W_RAM       6u             /* the region overlaps Windows RAM or the map was not obtained */
#define DSP_W_MAP       7u
#define DSP_W_BUILD     8u             /* SMC/PIL is not compiled in */
#define DSP_W_ONCE      9u             /* a PIL attempt has already been made in this boot */
#define DSP_W_FW        10u            /* firmware headers/plan did not pass */
#define DSP_W_SCM       11u            /* the SCM probe (mode 2) did not confirm the PAS id */
#define DSP_W_PEPIF     12u            /* no pipapep vote interface (variant A) */
#define DSP_W_LOCK      13u            /* SMEM mutex 3 is taken */
#define DSP_W_SPEND     14u            /* SlpiStartPending/AdspStartPending from the previous boot */
#define DSP_W_SCMSELF   15u            /* mode 2: IS_CALL_AVAIL(IS_CALL_AVAIL) did not give x0 = 0, x1 = 1 -- nothing further was asked */
#define DSP_W_SCMFAIL   16u            /* mode 2: a call did not complete (EBUSY exhausted, x0 unsupported, HAL/asm refused) */
#define DSP_W_SCMTIME   17u            /* mode 2: overall probe timeout */
#define DSP_W_SCMABAND  18u            /* mode 2: INTERRUPTED beyond the limit -- the TZ session was abandoned => Dsp_AutoKill = 1 */
#define DSP_W_SCMIRQL   19u            /* mode 2: not PASSIVE_LEVEL or the thread could not be pinned -- no SMC was made */
#define DSP_W_KEYW      20u            /* mode 2: DspSmcProbe = 0 was not written to disk -- no SMC was made */

/* MMIO read gate (mode 1). Order: off, kill, Pend of the previous boot, another module, Pend now, RAM. */
static dsp_u32 DspGateRead(dsp_u32 mode, dsp_u32 bit, dsp_u32 kill, dsp_u32 pendPrev, dsp_u32 other, dsp_u32 pendOk, dsp_u32 ramHit)
{
    if (mode == DSP_M_OFF || bit == 0) return DSP_W_OFF;
    if (kill) return DSP_W_KILL;
    if (pendPrev) return DSP_W_PENDPREV;
    if (other) return DSP_W_ONE;
    if (!pendOk) return DSP_W_PEND;
    if (ramHit) return DSP_W_RAM;
    return DSP_W_ON;
}

/* SCM probe gate (mode 2). Order: kill, Pend of the previous boot, another module, Pend now. Without DSP_SMC_PROBE -- BUILD. */
static dsp_u32 DspGateScm(dsp_u32 mode, dsp_u32 kill, dsp_u32 pendPrev, dsp_u32 other, dsp_u32 pendOk)
{
    if (mode != DSP_M_SCMPROBE) return DSP_W_OFF;
#if !DSP_SMC_PROBE
    (void)kill; (void)pendPrev; (void)other; (void)pendOk;
    return DSP_W_BUILD;
#else
    if (kill) return DSP_W_KILL;
    if (pendPrev) return DSP_W_PENDPREV;
    if (other) return DSP_W_ONE;
    if (!pendOk) return DSP_W_PEND;
    return DSP_W_ON;
#endif
}

/*
 * PIL gate (modes 3/4; in a build with DSP_SMC_ALLOWED 0 -- always BUILD). sPend -- the start flag of this subsystem from the
 * previous boot: set with ZwFlushKey BEFORE the first SMC, cleared after READY+HANDOVER and after the votes are dropped;
 * if it is 1 at start -- no SMC/QMP/TCS is made, only a human clears it. tried -- an attempt in this boot has already been made.
 */
static dsp_u32 DspGatePil(dsp_u32 kill, dsp_u32 sPend, dsp_u32 other, dsp_u32 tried, dsp_u32 fwOk, dsp_u32 ramHit,
                          dsp_u32 scmOk, dsp_u32 pepIf, dsp_u32 lockFree, dsp_u32 pendOk)
{
#if !DSP_SMC_ALLOWED
    (void)kill; (void)sPend; (void)other; (void)tried; (void)fwOk; (void)ramHit; (void)scmOk; (void)pepIf; (void)lockFree;
    (void)pendOk;
    return DSP_W_BUILD;
#else
    if (kill) return DSP_W_KILL;
    if (sPend) return DSP_W_SPEND;
    if (other) return DSP_W_ONE;
    if (tried) return DSP_W_ONCE;
    if (!fwOk) return DSP_W_FW;
    if (ramHit) return DSP_W_RAM;
    if (!scmOk) return DSP_W_SCM;
    if (!pepIf) return DSP_W_PEPIF;
    if (!lockFree) return DSP_W_LOCK;
    if (!pendOk) return DSP_W_PEND;
    return DSP_W_ON;
#endif
}

/* Shadow PIL gate (mode 1 log): the same without the build switch -- what would have blocked a start had an SMC been possible. */
static dsp_u32 DspGatePilShadow(dsp_u32 kill, dsp_u32 sPend, dsp_u32 other, dsp_u32 fwOk, dsp_u32 ramHit, dsp_u32 scmOk,
                                dsp_u32 pepIf)
{
    if (kill) return DSP_W_KILL;
    if (sPend) return DSP_W_SPEND;
    if (other) return DSP_W_ONE;
    if (!fwOk) return DSP_W_FW;
    if (ramHit) return DSP_W_RAM;
    if (!scmOk) return DSP_W_SCM;
    if (!pepIf) return DSP_W_PEPIF;
    return DSP_W_ON;
}

/* ------------------------------------------------------------------ 6. SCM: IDs, mode 2 allow-list, retry policy */
/* Linux v6.18 (drivers/firmware/qcom/..., ref v6.18, read for reference only, not copied into this repository):
 * ARM_SMCCC_CALL_VAL(STD 0, SMC64 1, OWNER_SIP 2, SCM_SMC_FNID(svc, cmd)) -- qcom_scm-smc.c:165-169, SCM_SMC_FNID -- qcom_scm.h:72. */
#define DSP_SCM_FN(svc, cmd)   (0x42000000u | (((dsp_u32)(svc) & 0xFFu) << 8) | ((dsp_u32)(cmd) & 0xFFu))
#define DSP_SCM_PAS_INIT       DSP_SCM_FN(2, 1)    /* qcom_scm.h:101-106 */
#define DSP_SCM_PAS_MEMSETUP   DSP_SCM_FN(2, 2)
#define DSP_SCM_PAS_AUTHRESET  DSP_SCM_FN(2, 5)
#define DSP_SCM_PAS_SHUTDOWN   DSP_SCM_FN(2, 6)    /* NEVER (CLOCK_WATCHDOG_TIMEOUT in umi, umi_slpi.c:1093-1094) */
#define DSP_SCM_PAS_ISSUP      DSP_SCM_FN(2, 7)
#define DSP_SCM_INFO_AVAIL     DSP_SCM_FN(6, 1)    /* qcom_scm.h:113-114 */
#define DSP_SCM_MP_ASSIGN      DSP_SCM_FN(0x0C, 0x16)  /* qcom_scm.h:116,122; NOT called (a separate decision) */
/* QCOM_SCM_ARGS(n, t0, t1...) -- qcom_scm.h:29-42: n | t_i << (4 + 2i); VAL 0, RO 1, RW 2. */
#define DSP_SCM_ARGS(n, t0, t1, t2) ((dsp_u32)(n) | ((dsp_u32)(t0) << 4) | ((dsp_u32)(t1) << 6) | ((dsp_u32)(t2) << 8))
#define DSP_SCM_VAL 0u
#define DSP_SCM_RW  2u
/* IS_CALL_AVAIL: argument = SCM_SMC_FNID | OWNER_SIP << 24 (qcom_scm.c:358-359). */
#define DSP_SCM_AVAIL_ARG(svc, cmd) (0x02000000u | (((dsp_u32)(svc) & 0xFFu) << 8) | ((dsp_u32)(cmd) & 0xFFu))

/* Which functions pipadsp may call at all (for the future; SHUTDOWN, MP_ASSIGN and everything else -- no). In mode 2 an even
 * narrower filter applies -- DspScmProbeOk (the exact tuples below). */
static int DspScmAllowed(dsp_u32 fn, dsp_u32 mode)
{
    if (fn == DSP_SCM_INFO_AVAIL || fn == DSP_SCM_PAS_ISSUP) return mode >= DSP_M_SCMPROBE;
    if (fn == DSP_SCM_PAS_INIT || fn == DSP_SCM_PAS_MEMSETUP || fn == DSP_SCM_PAS_AUTHRESET) return mode >= DSP_M_PILSLPI;
    return 0;
}

/*
 * MODE 2 ALLOW-LIST: exact tuples (x0, x1 = arginfo, x2 = the only VALUE argument), x3..x5 = 0, x6 = 0, x7 = 0.
 * No pointers, no memory, no state change:
 *   - INFO_IS_CALL_AVAIL (6,1), arginfo QCOM_SCM_ARGS(1): only "is the call available" (__qcom_scm_is_call_available,
 *     qcom_scm.c:343-370; the same call self-checks the convention -- __get_convention, qcom_scm.c:226-260, success = x1 == 1).
 *   - PIL_PAS_IS_SUPPORTED (2,7), arginfo QCOM_SCM_ARGS(1), args[0] = pas id (VAL): qcom_scm_pas_supported, qcom_scm.c:773-797
 *     ("Check if the peripheral authentication service is available"); Linux calls it in probe before any start
 *     (qcom_wcnss.c:568) and only after IS_CALL_AVAIL(PIL, IS_SUPPORTED) (qcom_scm.c:791-793) -- the same here.
 * The order of the tuples = the order of the probe (DspScmProbe in pipadsp_run.h); the index = the bit in Dsp_Scm_Avail.
 */
#define DSP_SCM_WL_N   8u
#define DSP_SCM_Q_SELF 0u              /* IS_CALL_AVAIL(IS_CALL_AVAIL) */
#define DSP_SCM_Q_AVSUP 1u             /* IS_CALL_AVAIL(PAS_IS_SUPPORTED) */
#define DSP_SCM_Q_SUP1 6u              /* PAS_IS_SUPPORTED(1)  ADSP */
#define DSP_SCM_Q_SUP12 7u             /* PAS_IS_SUPPORTED(12) SLPI */
typedef struct _DSP_SCM_Q { dsp_u32 Fn, ArgInfo, Arg; } DSP_SCM_Q;
static const DSP_SCM_Q gDspScmWl[DSP_SCM_WL_N] = {
    { DSP_SCM_INFO_AVAIL, 1u, DSP_SCM_AVAIL_ARG(6, 1) },        /* 0x42000601, 0x02000601 */
    { DSP_SCM_INFO_AVAIL, 1u, DSP_SCM_AVAIL_ARG(2, 7) },        /* PAS_IS_SUPPORTED */
    { DSP_SCM_INFO_AVAIL, 1u, DSP_SCM_AVAIL_ARG(2, 1) },        /* PAS_INIT_IMAGE     -- availability only */
    { DSP_SCM_INFO_AVAIL, 1u, DSP_SCM_AVAIL_ARG(2, 2) },        /* PAS_MEM_SETUP      -- availability only */
    { DSP_SCM_INFO_AVAIL, 1u, DSP_SCM_AVAIL_ARG(2, 5) },        /* PAS_AUTH_AND_RESET -- availability only */
    { DSP_SCM_INFO_AVAIL, 1u, DSP_SCM_AVAIL_ARG(0x0C, 0x16) },  /* MP_ASSIGN          -- availability only */
    { DSP_SCM_PAS_ISSUP,  1u, 1u },                              /* 0x42000207, pas 1  (ADSP) */
    { DSP_SCM_PAS_ISSUP,  1u, 12u },                             /* 0x42000207, pas 12 (SLPI) */
};

/* Registers for dspsmc.asm (the offsets are hard-coded in the asm: in X[0..7] @0..56; out X0 @0, X1 @8, X2 @16, X3 @24, X6 @32). */
typedef struct _DSP_SMC_IN  { dsp_u64 X[8]; } DSP_SMC_IN;
typedef struct _DSP_SMC_OUT { dsp_u64 X0, X1, X2, X3, X6; } DSP_SMC_OUT;

/* First line of defence (the second is in dspsmc.asm: x0 in {0x42000601, 0x42000207, 1}, x1 == 1). A new call (not a resume): the tuple
 * is in gDspScmWl and x3..x7 = 0. Returns the tuple index or -1. */
static int DspScmProbeOk(const DSP_SMC_IN *in)
{
    dsp_u32 i;
    if (in->X[3] | in->X[4] | in->X[5] | in->X[6] | in->X[7]) return -1;
    for (i = 0; i < DSP_SCM_WL_N; i++)
        if (in->X[0] == gDspScmWl[i].Fn && in->X[1] == gDspScmWl[i].ArgInfo && in->X[2] == gDspScmWl[i].Arg) return (int)i;
    return -1;
}

/* x0 of the answer as a signed number (Linux: (long)smc_res.a0, qcom_scm-smc.c:213); beyond +-0x10000 -- -0x10001. */
static int DspScmRc(dsp_u64 x0)
{
    long long v = (long long)x0;
    return (v >= -0x10000LL && v <= 0x10000LL) ? (int)v : -0x10001;
}

#define DSP_SCM_INTERRUPTED  1         /* qcom_scm.h:173 */
#define DSP_SCM_EBUSY        (-12)     /* qcom_scm.h:167 */
#define DSP_SCM_WAITQ_SLEEP  2         /* qcom_scm.h:174: not expected on SM8250 => error; 0.1.0.3: the call stayed in the TZ queue
                                         * (we have no WAITQ_RESUME) = the session is abandoned => Dsp_AutoKill (pipadsp_run.h) */
#define DSP_SCM_BUSY_MAX     20u       /* qcom_scm-smc.c:29-30: 30 ms, 20 retries (Linux makes up to 22 attempts, :140-145) */
#define DSP_SCM_BUSY_MS      30u
#define DSP_SCM_TIMEOUT_MS   3000u     /* the whole mode 2 probe: no new attempt starts after this */
#define DSP_SCM_RESUME_MAX   2000u     /* umi_adsp.c:193 */

#define DSP_SA_DONE    0u              /* the answer is final */
#define DSP_SA_RESUME  1u              /* smc again at once with x0 = 1, the SAME x1..x5, x6 = session (qcom_scm-smc.c:45-54) */
#define DSP_SA_SLEEP   2u              /* release the lock, wait 30 ms with IRQs enabled, repeat the WHOLE call */
#define DSP_SA_FAIL    3u              /* exhausted or an unsupported answer */

static dsp_u32 DspScmNext(int a0, dsp_u32 *resumes, dsp_u32 *busy)
{
    if (a0 == DSP_SCM_INTERRUPTED) return (++*resumes > DSP_SCM_RESUME_MAX) ? DSP_SA_FAIL : DSP_SA_RESUME;
    if (a0 == DSP_SCM_EBUSY) return (++*busy > DSP_SCM_BUSY_MAX) ? DSP_SA_FAIL : DSP_SA_SLEEP;
    if (a0 == DSP_SCM_WAITQ_SLEEP) return DSP_SA_FAIL;
    return DSP_SA_DONE;
}

/* ------------------------------------------------------------------ 7. LCX/LMX votes (contract for pipapep) */
#define DSP_VC_N        2u             /* clients: 0 ADSP, 1 SLPI */
#define DSP_RAIL_LCX    0u
#define DSP_RAIL_LMX    1u
#define DSP_VOTE_MAX    384u           /* RPMh level that umi votes (umi_adsp.c:917) -- the ceiling; the Linux proxy asks for INT_MAX */

typedef struct _DSP_VOTES { dsp_u32 Lvl[DSP_VC_N][2]; dsp_u32 Agg[2]; } DSP_VOTES;

static dsp_u32 DspVoteAgg(DSP_VOTES *v)
{
    dsp_u32 r, c, ch = 0;
    for (r = 0; r < 2; r++) {
        dsp_u32 m = 0;
        for (c = 0; c < DSP_VC_N; c++) if (v->Lvl[c][r] > m) m = v->Lvl[c][r];
        if (m != v->Agg[r]) ch = 1;
        v->Agg[r] = m;
    }
    return ch;
}

/* 0 -- the aggregate did not change (do not touch TCS), 1 -- changed (the TCS owner writes the maximum), 2 -- refused (out of range). */
static dsp_u32 DspVoteSet(DSP_VOTES *v, dsp_u32 client, dsp_u32 lcx, dsp_u32 lmx)
{
    if (client >= DSP_VC_N || lcx > DSP_VOTE_MAX || lmx > DSP_VOTE_MAX) return 2;
    v->Lvl[client][DSP_RAIL_LCX] = lcx;
    v->Lvl[client][DSP_RAIL_LMX] = lmx;
    return DspVoteAgg(v);
}
static dsp_u32 DspVoteDrop(DSP_VOTES *v, dsp_u32 client) { return DspVoteSet(v, client, 0, 0); }

#endif /* DSPCORE_H */
