/*
 * dspcore_test.c -- host test of the pure pipadsp logic (../dspcore.h). Not part of the driver.
 *   cc -std=gnu99 -O1 -Wall -Wextra [-DDSP_SMC_ALLOWED=1] -fsanitize=address,undefined -o /tmp/dspcore pipadsp/test/dspcore_test.c
 *   /tmp/dspcore [adsp.mbn slpi.mbn]     # with files -- also the real headers (files are not in git)
 * Synthetics: ELF32 QDSP6 (ehdr+phdr, hash segment, LOAD relocatable/not); a 2 MiB SMEM image with a TOC, APPS-ADSP partitions,
 * APPS-SLPI, a global one (socinfo 137) and a FOREIGN one (ADSP-MPSS): the reader models XPU -- any read of a foreign partition = failure.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../dspcore.h"

static int gFail, gChecks;
#define CHECK(c, ...) do { gChecks++; if (!(c)) { gFail++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static void w32(unsigned char *p, unsigned v) { p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24; }
static void w16(unsigned char *p, unsigned v) { p[0] = v; p[1] = v >> 8; }

/* ---------------- synthetic ELF ---------------- */
typedef struct { unsigned type, off, pa, fsz, msz, flags; } SEG;
#define RELOC 0x08000000u
#define HASHF 0x02200000u

static unsigned MkElf(unsigned char *b, unsigned cap, const SEG *s, unsigned n, unsigned mach)
{
    unsigned i, ph = 52, nph = n + 2, ehs = 52 + nph * 32;
    memset(b, 0, cap);
    memcpy(b, "\x7f" "ELF", 4); b[4] = 1; b[5] = 1; b[6] = 1;
    w16(b + 16, 2); w16(b + 18, mach); w32(b + 20, 1); w32(b + 24, s[0].pa); w32(b + 28, ph);
    w16(b + 40, 52); w16(b + 42, 32); w16(b + 44, nph);
    /* phdr0: NULL, covers ehdr+phdr (as in real mbn files: fl 0x07000000) */
    w32(b + ph + 16, ehs); w32(b + ph + 24, 0x07000000u);
    /* phdr1: hash @0x1000, 0x100 */
    w32(b + ph + 32 + 4, 0x1000); w32(b + ph + 32 + 12, 0x8ba00000u); w32(b + ph + 32 + 16, 0x100); w32(b + ph + 32 + 20, 0x1000);
    w32(b + ph + 32 + 24, HASHF);
    for (i = 0; i < 0x100; i++) b[0x1000 + i] = (unsigned char)(i * 7 + 1);
    for (i = 0; i < n; i++) {
        unsigned char *p = b + ph + 32 * (i + 2);
        w32(p, s[i].type); w32(p + 4, s[i].off); w32(p + 8, s[i].pa); w32(p + 12, s[i].pa);
        w32(p + 16, s[i].fsz); w32(p + 20, s[i].msz); w32(p + 24, s[i].flags); w32(p + 28, 0x1000);
    }
    return cap;
}

static void TestElf(void)
{
    static unsigned char b[0x20000], meta[0x2000];
    DSP_PHDR ph[DSP_ELF_MAXPH];
    DSP_IMG m;
    DSP_PLAN p;
    unsigned e;
    SEG ok[3] = { { 1, 0x2000, 0x89500000u, 0x800, 0x1000, RELOC | 5 }, { 1, 0x3000, 0x89501000u, 0x100, 0x2000, RELOC | 6 },
                  { 1, 0, 0x89503000u, 0, 0x24FD000, RELOC | 4 } };          /* span exactly 0x2500000 */

    MkElf(b, sizeof(b), ok, 3, DSP_EM_QDSP6);
    e = DspElfParse(b, 0x10000, sizeof(b), ph, DSP_ELF_MAXPH, &m);
    CHECK(e == DSP_E_OK, "ok elf e=%u idx=%u", e, m.ErrIdx);
    CHECK(m.Nload == 3 && m.Nreloc == 3 && m.HashIdx == 1 && m.HashOff == 0x1000 && m.HashSize == 0x100, "fields");
    CHECK(m.EhdrSize == 52 + 5 * 32 && m.MetaLen == m.EhdrSize + 0x100, "meta len %u", m.MetaLen);
    CHECK(m.Lo == 0x89500000u && m.Span == 0x2500000u, "span %llx", m.Span);
    e = DspPlan(ph, &m, gDspSs[DSP_SS_ADSP].Base, gDspSs[DSP_SS_ADSP].Size, &p);
    CHECK(e == DSP_E_OK && p.NeedMemSetup && p.MemBase == 0x8BB00000ULL && p.MemSize == 0x2500000u && p.Reloc == 0x89500000u,
          "plan e=%u", e);
    CHECK(DspPlan(ph, &m, gDspSs[DSP_SS_ADSP].Base, 0x24FF000, &p) == DSP_E_SPAN, "span > carveout");
    CHECK(DspPlan(ph, &m, 0x8BB00800ULL, 0x2500000, &p) == DSP_E_ALIGN, "base align");
    CHECK(DspMeta(b, 0x10000, &m, meta, sizeof(meta)) == m.MetaLen && memcmp(meta, b, m.EhdrSize) == 0 &&
          memcmp(meta + m.EhdrSize, b + 0x1000, 0x100) == 0, "meta content");
    CHECK(DspMeta(b, 0x10000, &m, meta, m.MetaLen - 1) == 0, "meta outmax");
    CHECK(DspMetaFnv(b, 0x10000, &m) == DspFnv1a(meta, m.MetaLen, DSP_FNV_INIT), "fnv = fnv(meta)");
    /* split .mdt: file size = ehdr + hash => the hash right after ehdr */
    memcpy(b + m.EhdrSize, b + 0x1000, 0x100);
    e = DspElfParse(b, m.EhdrSize + 0x100, m.EhdrSize + 0x100, ph, DSP_ELF_MAXPH, &m);
    CHECK(e == DSP_E_SEGRANGE && m.HashOff == 52 + 5 * 32, "split mdt: hash after ehdr, segments in .bNN (e=%u)", e);

    /* negatives */
    MkElf(b, sizeof(b), ok, 3, DSP_EM_QDSP6); b[0] = 0;
    CHECK(DspElfParse(b, 0x10000, sizeof(b), ph, DSP_ELF_MAXPH, &m) == DSP_E_MAGIC, "magic");
    MkElf(b, sizeof(b), ok, 3, DSP_EM_QDSP6); b[4] = 2;
    CHECK(DspElfParse(b, 0x10000, sizeof(b), ph, DSP_ELF_MAXPH, &m) == DSP_E_CLASS, "class64");
    MkElf(b, sizeof(b), ok, 3, 183);
    CHECK(DspElfParse(b, 0x10000, sizeof(b), ph, DSP_ELF_MAXPH, &m) == DSP_E_MACH, "machine");
    MkElf(b, sizeof(b), ok, 3, DSP_EM_QDSP6); w16(b + 42, 56);
    CHECK(DspElfParse(b, 0x10000, sizeof(b), ph, DSP_ELF_MAXPH, &m) == DSP_E_PHENT, "phentsize");
    MkElf(b, sizeof(b), ok, 3, DSP_EM_QDSP6); w16(b + 44, 65);
    CHECK(DspElfParse(b, 0x10000, sizeof(b), ph, DSP_ELF_MAXPH, &m) == DSP_E_PHNUM, "phnum>64");
    MkElf(b, sizeof(b), ok, 3, DSP_EM_QDSP6);
    CHECK(DspElfParse(b, 0x10000, sizeof(b), ph, 4, &m) == DSP_E_PHNUM, "phmax");
    MkElf(b, sizeof(b), ok, 3, DSP_EM_QDSP6); w32(b + 28, 0x7FFFFFF0u);
    CHECK(DspElfParse(b, 0x10000, sizeof(b), ph, DSP_ELF_MAXPH, &m) == DSP_E_SHORT, "phoff huge");
    CHECK(DspElfParse(b, 40, sizeof(b), ph, DSP_ELF_MAXPH, &m) == DSP_E_SHORT, "blen < 52");
    CHECK(DspElfParse(b, 0x10000, 0x100, ph, DSP_ELF_MAXPH, &m) == DSP_E_SHORT, "fileSize < blen");
    MkElf(b, sizeof(b), ok, 3, DSP_EM_QDSP6); w32(b + 52 + 16, 52);
    CHECK(DspElfParse(b, 0x10000, sizeof(b), ph, DSP_ELF_MAXPH, &m) == DSP_E_EHDR0, "phdr0 too small");
    MkElf(b, sizeof(b), ok, 3, DSP_EM_QDSP6); w32(b + 52 + 4, 0x10);
    CHECK(DspElfParse(b, 0x10000, sizeof(b), ph, DSP_ELF_MAXPH, &m) == DSP_E_EHDR0, "phdr0 offset != 0");
    MkElf(b, sizeof(b), ok, 3, DSP_EM_QDSP6); w32(b + 52 + 32 + 24, 0);
    CHECK(DspElfParse(b, 0x10000, sizeof(b), ph, DSP_ELF_MAXPH, &m) == DSP_E_NOHASH, "no hash");
    MkElf(b, sizeof(b), ok, 3, DSP_EM_QDSP6); w32(b + 52 + 96 + 24, HASHF);
    CHECK(DspElfParse(b, 0x10000, sizeof(b), ph, DSP_ELF_MAXPH, &m) == DSP_E_TWOHASH, "two hash");
    MkElf(b, sizeof(b), ok, 3, DSP_EM_QDSP6);
    CHECK(DspElfParse(b, 0x1080, sizeof(b), ph, DSP_ELF_MAXPH, &m) == DSP_E_HASHRANGE, "hash past buffer");
    MkElf(b, sizeof(b), ok, 3, DSP_EM_QDSP6); w32(b + 52 + 32 + 16, 0);
    CHECK(DspElfParse(b, 0x10000, sizeof(b), ph, DSP_ELF_MAXPH, &m) == DSP_E_HASHRANGE, "empty hash");
    { SEG s[3]; memcpy(s, ok, sizeof(s)); s[0].fsz = 0x2000;
      MkElf(b, sizeof(b), s, 3, DSP_EM_QDSP6);
      CHECK(DspElfParse(b, 0x10000, sizeof(b), ph, DSP_ELF_MAXPH, &m) == DSP_E_FSZMSZ && m.ErrIdx == 2, "fsz > msz"); }
    { SEG s[3]; memcpy(s, ok, sizeof(s)); s[1].off = sizeof(b) - 0x80;
      MkElf(b, sizeof(b), s, 3, DSP_EM_QDSP6);
      CHECK(DspElfParse(b, 0x10000, sizeof(b), ph, DSP_ELF_MAXPH, &m) == DSP_E_SEGRANGE && m.ErrIdx == 3, "segment past file"); }
    { SEG s[3]; memcpy(s, ok, sizeof(s)); s[2].off = 0xFFFFFFF0u;      /* fsz 0: the offset does not matter (adsp.mbn segment 19) */
      MkElf(b, sizeof(b), s, 3, DSP_EM_QDSP6);
      CHECK(DspElfParse(b, 0x10000, sizeof(b), ph, DSP_ELF_MAXPH, &m) == DSP_E_OK, "bss offset ignored"); }
    { SEG s[3]; memcpy(s, ok, sizeof(s)); s[1].flags = 6;
      MkElf(b, sizeof(b), s, 3, DSP_EM_QDSP6);
      CHECK(DspElfParse(b, 0x10000, sizeof(b), ph, DSP_ELF_MAXPH, &m) == DSP_E_MIXRELOC, "mixed reloc"); }
    { SEG s[3]; memcpy(s, ok, sizeof(s)); s[2].pa = 0xFFFFF000u; s[2].msz = 0x2000;
      MkElf(b, sizeof(b), s, 3, DSP_EM_QDSP6);
      CHECK(DspElfParse(b, 0x10000, sizeof(b), ph, DSP_ELF_MAXPH, &m) == DSP_E_OVERFLOW, "pa+msz > 4G"); }
    { SEG s[3]; memcpy(s, ok, sizeof(s)); s[0].pa = 0x89500800u;
      MkElf(b, sizeof(b), s, 3, DSP_EM_QDSP6);
      CHECK(DspElfParse(b, 0x10000, sizeof(b), ph, DSP_ELF_MAXPH, &m) == DSP_E_ALIGN, "lo align"); }
    { SEG s[3]; unsigned i; for (i = 0; i < 3; i++) { s[i] = ok[i]; s[i].type = 0; }
      MkElf(b, sizeof(b), s, 3, DSP_EM_QDSP6);
      CHECK(DspElfParse(b, 0x10000, sizeof(b), ph, DSP_ELF_MAXPH, &m) == DSP_E_NOLOAD, "no load"); }
    /* non-relocatable: the segments must lie in the carveout at their own address, MEM_SETUP is not needed */
    { SEG s[2] = { { 1, 0x2000, 0x8BB00000u, 0x100, 0x1000, 5 }, { 1, 0, 0x8BB01000u, 0, 0x1000, 6 } };
      MkElf(b, sizeof(b), s, 2, DSP_EM_QDSP6);
      CHECK(DspElfParse(b, 0x10000, sizeof(b), ph, DSP_ELF_MAXPH, &m) == DSP_E_OK, "fixed parse");
      CHECK(DspPlan(ph, &m, 0x8BB00000ULL, 0x2500000, &p) == DSP_E_OK && !p.NeedMemSetup, "fixed inside");
      CHECK(DspPlan(ph, &m, 0x88C00000ULL, 0x2F00000, &p) == DSP_E_PLACE, "fixed outside carveout (below)");
      s[0].pa = 0x8BB01000u; s[1].pa = 0x8DFFF000u; s[1].msz = 0x2000;     /* span exactly 0x2500000, but the end is beyond the carveout */
      MkElf(b, sizeof(b), s, 2, DSP_EM_QDSP6);
      CHECK(DspElfParse(b, 0x10000, sizeof(b), ph, DSP_ELF_MAXPH, &m) == DSP_E_OK && m.Span == 0x2500000u, "fixed span");
      CHECK(DspPlan(ph, &m, 0x8BB00000ULL, 0x2500000, &p) == DSP_E_PLACE && p.ErrIdx == 3, "fixed crosses end"); }
    /* a hash segment with p_type LOAD is not loaded and is not part of the span (mdt_loader.c:59) */
    MkElf(b, sizeof(b), ok, 3, DSP_EM_QDSP6); w32(b + 52 + 32, 1);
    CHECK(DspElfParse(b, 0x10000, sizeof(b), ph, DSP_ELF_MAXPH, &m) == DSP_E_OK && m.Nload == 3 && m.Span == 0x2500000u,
          "hash as PT_LOAD excluded (span %llx)", m.Span);
    /* "mangled" images: the parser does not crash (ASan) and the plan never gives a segment outside the carveout */
    { unsigned it, k; srand(7);
      for (it = 0; it < 20000; it++) {
          MkElf(b, 0x4000, ok, 3, DSP_EM_QDSP6);
          for (k = 0; k < 6; k++) b[rand() % (52 + 5 * 32)] = (unsigned char)rand();
          if (DspElfParse(b, 0x4000, 0x4000 + (rand() & 0xFFFF), ph, DSP_ELF_MAXPH, &m) == DSP_E_OK &&
              DspPlan(ph, &m, 0x8BB00000ULL, 0x2500000, &p) == DSP_E_OK) {
              unsigned i, bad = 0;
              for (i = 0; i < m.Phnum; i++) {
                  unsigned long long d;
                  if (!DspPhLoadable(&ph[i])) continue;
                  d = m.Nreloc ? 0x8BB00000ULL + (ph[i].Pa - m.Lo) : ph[i].Pa;
                  if (d < 0x8BB00000ULL || d + ph[i].Msz > 0x8BB00000ULL + 0x2500000ULL) bad = 1;
              }
              CHECK(!bad, "fuzz %u: segment outside carveout passed", it);
          }
      } }
}

/* ---------------- real headers (if the files are given) ---------------- */
static void TestReal(const char *path, unsigned ss, unsigned expPhnum, unsigned long long expSpan)
{
    static unsigned char b[0x10000];
    DSP_PHDR ph[DSP_ELF_MAXPH];
    DSP_IMG m;
    DSP_PLAN p;
    FILE *f = fopen(path, "rb");
    long sz;
    size_t got;
    if (!f) { printf("skip  %s (absent)\n", path); return; }
    fseek(f, 0, SEEK_END); sz = ftell(f); fseek(f, 0, SEEK_SET);
    got = fread(b, 1, sizeof(b), f);
    fclose(f);
    CHECK(DspElfParse(b, (unsigned)got, (unsigned long long)sz, ph, DSP_ELF_MAXPH, &m) == DSP_E_OK, "%s parse e=%u", path, m.Err);
    CHECK(DspPlan(ph, &m, gDspSs[ss].Base, gDspSs[ss].Size, &p) == DSP_E_OK, "%s plan e=%u idx=%u", path, p.Err, p.ErrIdx);
    CHECK(m.Phnum == expPhnum && m.Span == expSpan && m.Nreloc == m.Nload, "%s phnum %u span %llx", path, m.Phnum, m.Span);
    printf("info  %s: phnum %u load %u reloc %u lo 0x%llX span 0x%llX meta %u fnv 0x%08X -> MEM_SETUP(%u, 0x%llX, 0x%llX)\n",
           path, m.Phnum, m.Nload, m.Nreloc, m.Lo, m.Span, m.MetaLen, DspMetaFnv(b, (unsigned)got, &m), gDspSs[ss].PasId,
           p.MemBase, p.MemSize);
}

/* ---------------- SMEM ---------------- */
static unsigned char *gS;
static unsigned gSReads, gForeign, gOutside;
typedef struct { unsigned lo, hi; } WIN;
static WIN gForbid;                                   /* foreign partition */

static int Rd(void *ctx, unsigned off, void *dst, unsigned len)
{
    (void)ctx;
    if ((off & 3) || (len & 3) || (unsigned long long)off + len > DSP_SMEM_SIZE) { gOutside++; return -1; }
    if (off < gForbid.hi && gForbid.lo < off + len) { gForeign++; return -1; }       /* XPU: foreign partition */
    gSReads++;
    memcpy(dst, gS + off, len);
    return 0;
}

static unsigned PartHdr(unsigned off, unsigned h0, unsigned h1, unsigned size)
{
    memcpy(gS + off, "$PRT", 4); w16(gS + off + 4, h0); w16(gS + off + 6, h1); w32(gS + off + 8, size);
    w32(gS + off + 12, 32); w32(gS + off + 16, size);
    return off;
}
static void Item(unsigned part, unsigned id, unsigned size)          /* uncached */
{
    unsigned fu = gS[part + 12] | gS[part + 13] << 8 | gS[part + 14] << 16 | (unsigned)gS[part + 15] << 24, at = part + fu;
    unsigned sz8 = (size + 7) & ~7u;
    w16(gS + at, 0xA5A5); w16(gS + at + 2, id); w32(gS + at + 4, sz8); w16(gS + at + 8, sz8 - size); w16(gS + at + 10, 0);
    w32(gS + part + 12, fu + 16 + sz8);
}
static void ItemCached(unsigned part, unsigned size, unsigned id, unsigned cl)
{
    unsigned psz = gS[part + 8] | gS[part + 9] << 8 | gS[part + 10] << 16 | (unsigned)gS[part + 11] << 24;
    unsigned fc = gS[part + 16] | gS[part + 17] << 8 | gS[part + 18] << 16 | (unsigned)gS[part + 19] << 24;
    unsigned sb = (16 + cl - 1) & ~(cl - 1), e = fc - sb;
    (void)psz;
    w16(gS + part + e, 0xA5A5); w16(gS + part + e + 2, id); w32(gS + part + e + 4, size); w16(gS + part + e + 8, 0);
    w32(gS + part + 16, e - size);
}
static void TocEntry(unsigned i, unsigned off, unsigned size, unsigned h0, unsigned h1, unsigned cl)
{
    unsigned char *e = gS + DSP_SMEM_TOC_OFF + 32 + 48 * i;
    w32(e, off); w32(e + 4, size); w32(e + 8, 0); w16(e + 12, h0); w16(e + 14, h1); w32(e + 16, cl);
}
static void MkSmem(void)
{
    memset(gS, 0, DSP_SMEM_SIZE);
    w32(gS + 64 + 7 * 4, 0x000C0000u); w32(gS + 192, 1);
    memcpy(gS + DSP_SMEM_TOC_OFF, "$TOC", 4); w32(gS + DSP_SMEM_TOC_OFF + 4, 1); w32(gS + DSP_SMEM_TOC_OFF + 8, 5);
    TocEntry(0, 0x10000, 0x20000, 0xFFFE, 0xFFFE, 0x40);   PartHdr(0x10000, 0xFFFE, 0xFFFE, 0x20000);
    TocEntry(1, 0x30000, 0x10000, 0, 2, 0x40);             PartHdr(0x30000, 0, 2, 0x10000);
    TocEntry(2, 0x40000, 0x10000, 3, 0, 0x40);             PartHdr(0x40000, 3, 0, 0x10000);
    TocEntry(3, 0x50000, 0x10000, 1, 2, 0x40);             PartHdr(0x50000, 1, 2, 0x10000);   /* MPSS-ADSP: foreign */
    TocEntry(4, 0, 0, 0, 0, 0);                                                                  /* empty: skipped */
    gForbid.lo = 0x50000; gForbid.hi = 0x60000;
    Item(0x10000, 137, 0x40); w32(gS + 0x10000 + 32 + 16, 3); w32(gS + 0x10000 + 32 + 20, 356);
    Item(0x10000, 600, 0x10);
    Item(0x30000, 429, 0xB0); Item(0x30000, 478, 32); Item(0x30000, 479, 0x4000);
    ItemCached(0x30000, 0x100, 700, 0x40);
    Item(0x40000, 430, 0xB0);
}

static void TestSmem(void)
{
    static DSP_TOC t;
    DSP_ITEM it[64];
    unsigned e, n, ver = 0, init = 0, i;
    int k;
    gS = malloc(DSP_SMEM_SIZE);
    MkSmem();
    CHECK(DspSmemHdr(Rd, 0, &ver, &init) == DSP_SE_OK && ver >> 16 == 12 && init == 1, "hdr");
    CHECK(DspSmemToc(Rd, 0, &t) == DSP_SE_OK && t.N == 3 && t.Skip == 1, "toc n=%u skip=%u (0.1.0.5: foreign (1,2) not in P)", t.N, t.Skip);
    CHECK(t.Num == 5 && t.Bad == 0 && t.BadIdx == 0xFFFFFFFFu && t.BadWhy == 0 && t.Hdr[0] == 0x434F5424u && t.Hdr[1] == 1 &&
          t.Hdr[2] == 5 && t.E[1][0] == 0x30000 && t.E[1][1] == 0x10000 && t.E[1][2] == (2u << 16) && t.E[2][2] == 3u &&
          t.E[4][0] == 0 && t.E[5][0] == 0, "toc diag (0.1.0.4)");
    k = DspSmemFind(&t, 2, 0);
    CHECK(k == 1, "find (2,0) reversed");
    CHECK(DspSmemFind(&t, 1, 2) == -1, "foreign pair never found");
    CHECK(DspSmemFind(&t, 0, 5) == -1, "absent pair");
    e = DspSmemItems(Rd, 0, &t.P[1], it, 64, &n);
    CHECK(e == DSP_SE_OK && n == 4, "adsp part e=%u n=%u", e, n);
    CHECK(DspItemMask(it, n, &gDspSs[DSP_SS_ADSP]) == (1u | 4u | 8u), "adsp mask %x", DspItemMask(it, n, &gDspSs[DSP_SS_ADSP]));
    for (i = 0; i < n; i++) if (it[i].Id == 700) CHECK(it[i].Off == 0x30000 + 0x10000 - 0x40 - 0x100 && it[i].Size == 0x100, "cached off");
    e = DspSmemItems(Rd, 0, &t.P[0], it, 64, &n);
    CHECK(e == DSP_SE_OK && n == 2 && it[0].Id == 137 && it[0].Size == 0x40, "global");
    { unsigned w[2]; CHECK(Rd(0, it[0].Off, w, 8) == 0 && w[1] == 356, "socinfo id 356"); }
    e = DspSmemItems(Rd, 0, &t.P[2], it, 64, &n);
    CHECK(e == DSP_SE_OK && DspItemMask(it, n, &gDspSs[DSP_SS_SLPI]) == 1u, "slpi mask");
    { DSP_PART fp = { 0x50000, 0x10000, 0, 0x40, 1, 2 };            /* 0.1.0.5: there is no foreign entry in t.P -- the second line of defence is checked separately */
      CHECK(DspSmemItems(Rd, 0, &fp, it, 64, &n) == DSP_SE_FOREIGN, "foreign walk refused before reading"); }
    CHECK(gForeign == 0 && gOutside == 0, "no foreign/outside reads (%u/%u)", gForeign, gOutside);

    /* negatives */
    memcpy(gS + DSP_SMEM_TOC_OFF, "$TOX", 4); CHECK(DspSmemToc(Rd, 0, &t) == DSP_SE_TOCMAGIC, "toc magic"); MkSmem();
    w32(gS + DSP_SMEM_TOC_OFF + 4, 2); CHECK(DspSmemToc(Rd, 0, &t) == DSP_SE_TOCVER, "toc ver"); MkSmem();
    w32(gS + DSP_SMEM_TOC_OFF + 8, 65); CHECK(DspSmemToc(Rd, 0, &t) == DSP_SE_TOCCOUNT, "toc count"); MkSmem();
    /* 0.1.0.4: an entry outside the bounds is skipped, the rest stays; the reason -- the DspTocWhy bits */
    TocEntry(1, 0x1F0000, 0x10000, 0, 2, 0x40); CHECK(DspSmemToc(Rd, 0, &t) == DSP_SE_ENTRY && t.BadWhy == 0x10u && t.N == 2 && t.Skip == 1 &&
          t.BadIdx == 1 && t.Bad == 1 && DspSmemFind(&t, 0, 2) == -1 && DspSmemFind(&t, 0xFFFE, 0xFFFE) == 0, "entry over TOC page"); MkSmem();
    TocEntry(1, 0x800, 0x1000, 0, 2, 0x40); CHECK(DspSmemToc(Rd, 0, &t) == DSP_SE_ENTRY && t.BadWhy == 0x1u, "entry in header page"); MkSmem();
    TocEntry(1, 0xFFFFF000u, 0x2000, 0, 2, 0x40); CHECK(DspSmemToc(Rd, 0, &t) == DSP_SE_ENTRY && t.BadWhy == 0x30u, "entry wrap"); MkSmem();
    TocEntry(1, 0x30002, 0x1000, 0, 2, 0x40); CHECK(DspSmemToc(Rd, 0, &t) == DSP_SE_ENTRY && t.BadWhy == 0x2u, "entry off align"); MkSmem();
    TocEntry(1, 0x30000, 0x1002, 0, 2, 0x40); CHECK(DspSmemToc(Rd, 0, &t) == DSP_SE_ENTRY && t.BadWhy == 0x4u, "entry size align"); MkSmem();
    TocEntry(1, 0x30000, 16, 0, 2, 0x40); CHECK(DspSmemToc(Rd, 0, &t) == DSP_SE_ENTRY && t.BadWhy == 0x8u, "entry size < 32"); MkSmem();
    /* S1-A, hypothesis H1: entry 0 is global, its end = the end of SMEM (through the TOC page); two rejected -- the first one is in Bad* */
    TocEntry(0, 0x1F0000, 0x10000, 0xFFFE, 0xFFFE, 0x40); TocEntry(2, 0x40000, 16, 3, 0, 0x40);
    CHECK(DspSmemToc(Rd, 0, &t) == DSP_SE_ENTRY && t.Bad == 2 && t.BadIdx == 0 && t.BadWhy == 0x10u && t.N == 1 && t.Skip == 1 &&
          t.BadRaw[0] == 0x1F0000 && t.BadRaw[1] == 0x10000 && t.BadRaw[3] == 0xFFFEFFFEu && t.BadRaw[4] == 0x40 &&
          DspSmemFind(&t, 0, 2) == 0, "two bad: first kept (idx %u why %x n %u)", t.BadIdx, t.BadWhy, t.N); MkSmem();
    /* overlap: an APPS-ADSP entry points into a foreign partition (1,2) -- both rejected, the foreign one is not read */
    TocEntry(1, 0x58000, 0x8000, 0, 2, 0x40);
    CHECK(DspSmemToc(Rd, 0, &t) == DSP_SE_ENTRY && t.Bad == 1 && t.Skip == 1 && t.BadIdx == 1 && t.BadWhy == 0x40u && t.N == 2 &&
          DspSmemFind(&t, 0, 2) == -1 && gForeign == 0, "overlap with foreign (why %x n %u)", t.BadWhy, t.N); MkSmem();
    /* an overlap with a REJECTED entry (the foreign one has its end outside SMEM) counts too */
    TocEntry(3, 0x50000, 0x1F0000, 1, 2, 0x40); TocEntry(1, 0x50000, 0x8000, 0, 2, 0x40);
    CHECK(DspSmemToc(Rd, 0, &t) == DSP_SE_ENTRY && DspSmemFind(&t, 0, 2) == -1 && t.BadIdx == 1 && t.BadWhy == 0x40u,
          "overlap with rejected (why %x)", t.BadWhy); MkSmem();
    /* 0.1.0.5: reproduction of S1-A2 -- the exact 11 TOC entries from the registry (Dsp_TocN<i>O/S/H). Entry 0 = the page
     * of the TOC itself (0x1FF000/0x1000, hosts 0xFFFF/0xFFFF, flags 1) -> skipped by host BEFORE the bounds; the foreign ones (2,3), (7,0xB), (0xA,5)
     * -> too; entry 10 (off 0) -> empty. Result: TocBad 0, Skip 4, N 6 (5 APPS + global). */
    { static const unsigned a2[11][4] = {
          { 0x1FF000, 0x1000, 0xFFFF, 0xFFFF }, { 0x1CF000, 0x30000, 0, 2 }, { 0x1AF000, 0x20000, 0, 5 },
          { 0x17F000, 0x30000, 0, 3 }, { 0x173000, 0xC000, 2, 3 }, { 0x16B000, 0x8000, 0, 8 }, { 0x167000, 0x4000, 7, 0xB },
          { 0x157000, 0x10000, 0, 0xA }, { 0x147000, 0x10000, 0xA, 5 }, { 0x1000, 0x146000, 0xFFFE, 0xFFFE },
          { 0, 0x1000, 0xFFFF, 0xFFFF } };
      unsigned j;
      memset(gS + DSP_SMEM_TOC_OFF, 0, DSP_PAGE);
      memcpy(gS + DSP_SMEM_TOC_OFF, "$TOC", 4); w32(gS + DSP_SMEM_TOC_OFF + 4, 1); w32(gS + DSP_SMEM_TOC_OFF + 8, 11);
      for (j = 0; j < 11; j++) TocEntry(j, a2[j][0], a2[j][1], a2[j][2], a2[j][3], 0x40);
      w32(gS + DSP_SMEM_TOC_OFF + 32 + 8, 1); w32(gS + DSP_SMEM_TOC_OFF + 32 + 16, 0);     /* entry 0: flags 1, cacheline 0 */
      CHECK(DspSmemToc(Rd, 0, &t) == DSP_SE_OK && t.Num == 11 && t.Bad == 0 && t.BadIdx == 0xFFFFFFFFu && t.BadWhy == 0 &&
            t.Skip == 4 && t.N == 6 && DspSmemFind(&t, 0, 2) == 0 && DspSmemFind(&t, 0xFFFE, 0xFFFE) == 5 &&
            DspSmemFind(&t, 2, 3) == -1 && t.E[0][2] == 0xFFFFFFFFu && t.E[9][2] == 0xFFFEFFFEu,
            "S1-A2 replay: self-TOC skipped by host (bad %u skip %u n %u)", t.Bad, t.Skip, t.N);
      /* the bounds are NOT relaxed: the same entry 0, but with an APPS host -- rejected with 0x10, as in 0.1.0.4 */
      TocEntry(0, 0x1FF000, 0x1000, 0, 0xFFFF, 0x40);
      CHECK(DspSmemToc(Rd, 0, &t) == DSP_SE_ENTRY && t.Bad == 1 && t.BadIdx == 0 && t.BadWhy == 0x10u && t.Skip == 3 && t.N == 6,
            "S1-A2: APPS entry on TOC page still rejected (why %x)", t.BadWhy);
      /* global (0xFFFE, 0xFFFE) on the TOC page -- rejected too (the filter does not let it past the bounds) */
      TocEntry(0, 0x1FF000, 0x1000, 0xFFFE, 0xFFFE, 0x40);
      CHECK(DspSmemToc(Rd, 0, &t) == DSP_SE_ENTRY && t.Bad == 1 && t.BadWhy == 0x10u, "S1-A2: global on TOC page rejected");
      /* only one of the hosts = 0xFFFE (and the other is not APPS) -- foreign, skipped */
      TocEntry(0, 0x1FF000, 0x1000, 0xFFFE, 3, 0x40);
      CHECK(DspSmemToc(Rd, 0, &t) == DSP_SE_OK && t.Bad == 0 && t.Skip == 4, "S1-A2: half-global is foreign");
      /* APPS in host1 like (3,0): (5,0) on the TOC page -- rejected, not skipped */
      TocEntry(0, 0x1FF000, 0x1000, 5, 0, 0x40);
      CHECK(DspSmemToc(Rd, 0, &t) == DSP_SE_ENTRY && t.Bad == 1 && t.Skip == 3, "S1-A2: APPS as host1 still bounds-checked");
      /* a foreign entry that overlaps an APPS partition still fails the APPS entry via 0x40 (the overlap is counted against foreign ones too) */
      TocEntry(0, 0x1D0000, 0x1000, 0xFFFF, 0xFFFF, 0x40);
      CHECK(DspSmemToc(Rd, 0, &t) == DSP_SE_ENTRY && t.Bad == 1 && t.BadIdx == 1 && t.BadWhy == 0x40u && t.Skip == 4 &&
            DspSmemFind(&t, 0, 2) == -1, "S1-A2: foreign overlapping APPS still rejects APPS (why %x)", t.BadWhy);
    }
    MkSmem();
    memcpy(gS + DSP_SMEM_TOC_OFF, "ABCD", 4); w32(gS + DSP_SMEM_TOC_OFF + 12, 0x77);
    CHECK(DspSmemToc(Rd, 0, &t) == DSP_SE_TOCMAGIC && t.Hdr[0] == 0x44434241u && t.Hdr[3] == 0x77 && t.N == 0, "magic fail: raw hdr kept"); MkSmem();
    DspSmemToc(Rd, 0, &t);
    memcpy(gS + 0x30000, "$PRX", 4); CHECK(DspSmemItems(Rd, 0, &t.P[1], it, 64, &n) == DSP_SE_PRTMAGIC, "prt magic"); MkSmem();
    w16(gS + 0x30006, 3); CHECK(DspSmemItems(Rd, 0, &t.P[1], it, 64, &n) == DSP_SE_PRTHOST, "prt host"); MkSmem();
    w32(gS + 0x30008, 0x8000); CHECK(DspSmemItems(Rd, 0, &t.P[1], it, 64, &n) == DSP_SE_PRTSIZE, "prt size"); MkSmem();
    w32(gS + 0x3000C, 0x20000); CHECK(DspSmemItems(Rd, 0, &t.P[1], it, 64, &n) == DSP_SE_FREE, "free_uncached > size"); MkSmem();
    w16(gS + 0x30020, 0x1234); CHECK(DspSmemItems(Rd, 0, &t.P[1], it, 64, &n) == DSP_SE_CANARY, "canary"); MkSmem();
    w32(gS + 0x30024, 0xFFFFFF00u); CHECK(DspSmemItems(Rd, 0, &t.P[1], it, 64, &n) == DSP_SE_ITEM, "item size huge"); MkSmem();
    w16(gS + 0x30028, 0xFFFF); CHECK(DspSmemItems(Rd, 0, &t.P[1], it, 64, &n) == DSP_SE_ITEM, "padding_data > size"); MkSmem();
    w32(gS + 0x30024, 0x8000); CHECK(DspSmemItems(Rd, 0, &t.P[1], it, 64, &n) == DSP_SE_ITEM, "entry past free_uncached"); MkSmem();
    /* corruption: no read outside SMEM or in a foreign partition */
    { unsigned it2, j; srand(11);
      for (it2 = 0; it2 < 3000; it2++) {
          MkSmem();
          for (j = 0; j < 8; j++) {
              unsigned zone = (unsigned)rand() % 3, r = (unsigned)rand();
              unsigned o = zone == 0 ? DSP_SMEM_TOC_OFF + r % 0x200 : zone == 1 ? 0x30000 + r % 0x4100 : 0x10000 + r % 0x100;
              gS[o] = (unsigned char)rand();
          }
          e = DspSmemToc(Rd, 0, &t);
          if (e == DSP_SE_OK || e == DSP_SE_ENTRY)               /* 0.1.0.4: the driver reads the good entries on ENTRY too */
              for (i = 0; i < t.N; i++) (void)DspSmemItems(Rd, 0, &t.P[i], it, 64, &n);
      }
      CHECK(gForeign == 0 && gOutside == 0, "fuzz: foreign %u outside %u", gForeign, gOutside); }
    free(gS);
}

/* ---------------- SCM allow-list of mode 2 ---------------- */
static unsigned long long gRng = 0x9E3779B97F4A7C15ULL;
static unsigned long long Rnd(void) { gRng ^= gRng << 13; gRng ^= gRng >> 7; gRng ^= gRng << 17; return gRng; }

static void TestScmWl(void)
{
    /* exactly these 8 tuples (x0, x1, x2), and no others; sources -- dspcore.h section 6 */
    static const unsigned long long want[8][3] = {
        { 0x42000601ULL, 1, 0x02000601ULL }, { 0x42000601ULL, 1, 0x02000207ULL }, { 0x42000601ULL, 1, 0x02000201ULL },
        { 0x42000601ULL, 1, 0x02000202ULL }, { 0x42000601ULL, 1, 0x02000205ULL }, { 0x42000601ULL, 1, 0x02000C16ULL },
        { 0x42000207ULL, 1, 1 }, { 0x42000207ULL, 1, 12 },
    };
    static const unsigned long long fnAll[] = { 0x42000201ULL, 0x42000202ULL, 0x42000205ULL, 0x42000206ULL, 0x42000207ULL,
                                                0x42000601ULL, 0x42000C16ULL, 0xC2000601ULL, 0x02000601ULL, 1, 0 };
    DSP_SMC_IN in;
    unsigned i, k, bad = 0, hits = 0;
    CHECK(DSP_SCM_WL_N == 8 && sizeof(gDspScmWl) / sizeof(gDspScmWl[0]) == 8, "whitelist size 8");
    for (i = 0; i < 8; i++)
        CHECK(gDspScmWl[i].Fn == want[i][0] && gDspScmWl[i].ArgInfo == want[i][1] && gDspScmWl[i].Arg == want[i][2],
              "whitelist[%u] = %08X %X %08X", i, gDspScmWl[i].Fn, gDspScmWl[i].ArgInfo, gDspScmWl[i].Arg);
    CHECK(DSP_SCM_MP_ASSIGN == 0x42000C16u && DSP_SCM_AVAIL_ARG(0x0C, 0x16) == 0x02000C16u, "mp_assign id (only asked 'is available')");
    for (i = 0; i < 8; i++) {
        CHECK(gDspScmWl[i].Fn != DSP_SCM_PAS_INIT && gDspScmWl[i].Fn != DSP_SCM_PAS_MEMSETUP && gDspScmWl[i].Fn != DSP_SCM_PAS_AUTHRESET &&
              gDspScmWl[i].Fn != DSP_SCM_PAS_SHUTDOWN && gDspScmWl[i].Fn != DSP_SCM_MP_ASSIGN, "no state-changing fn in whitelist");
        CHECK(gDspScmWl[i].ArgInfo == DSP_SCM_ARGS(1, DSP_SCM_VAL, 0, 0), "one VAL argument, no RO/RW pointer");
        memset(&in, 0, sizeof(in)); in.X[0] = want[i][0]; in.X[1] = want[i][1]; in.X[2] = want[i][2];
        CHECK(DspScmProbeOk(&in) == (int)i, "tuple %u accepted", i);
        for (k = 3; k < 8; k++) { in.X[k] = 1; CHECK(DspScmProbeOk(&in) == -1, "tuple %u with x%u != 0 refused", i, k); in.X[k] = 0; }
        in.X[1] = 0x82; CHECK(DspScmProbeOk(&in) == -1, "arginfo RW refused");
        in.X[1] = 1; in.X[2] ^= 0x100000000ULL; CHECK(DspScmProbeOk(&in) == -1, "high bits of arg refused");
    }
    /* enumeration: every function x all arguments from the table + random ones -- only the 8 tuples are accepted */
    for (i = 0; i < 200000; i++) {
        int r;
        memset(&in, 0, sizeof(in));
        in.X[0] = (i & 1) ? fnAll[Rnd() % (sizeof(fnAll) / sizeof(fnAll[0]))] : Rnd();
        in.X[1] = (i & 2) ? 1 : (Rnd() & 0x3FF);
        in.X[2] = (i & 4) ? want[Rnd() % 8][2] : ((i & 8) ? (Rnd() & 0xFF) : Rnd());
        if ((i & 0x30) == 0x30) in.X[3 + Rnd() % 5] = Rnd() | 1;
        r = DspScmProbeOk(&in);
        if (r >= 0) {
            hits++;
            if (in.X[0] != want[r][0] || in.X[1] != want[r][1] || in.X[2] != want[r][2] || in.X[3] | in.X[4] | in.X[5] | in.X[6] | in.X[7]) bad++;
        }
        if (in.X[0] == DSP_SCM_PAS_INIT || in.X[0] == DSP_SCM_PAS_MEMSETUP || in.X[0] == DSP_SCM_PAS_AUTHRESET ||
            in.X[0] == DSP_SCM_PAS_SHUTDOWN || in.X[0] == DSP_SCM_MP_ASSIGN || in.X[0] == 1) bad += (r >= 0);
    }
    CHECK(bad == 0 && hits > 0, "random tuples: %u accepted, %u wrong", hits, bad);
}

/* ---------------- addresses, SMR, gates, SCM, votes ---------------- */
static void TestMisc(void)
{
    unsigned rej = 0, ra = 0, rb = 0;
    DSP_VOTES v;
    CHECK(DspPaAllowed(0x80900000ULL, 0x1000) && DspPaAllowed(0x80AFF000ULL, 0x1000) && !DspPaAllowed(0x80AFF000ULL, 0x2000),
          "smem window bounds");
    CHECK(DspPaAllowed(0x01F43000ULL, 0x1000) && !DspPaAllowed(0x01F42000ULL, 0x1000) && !DspPaAllowed(0x01F44000ULL, 4), "tcsr");
    CHECK(DspPaAllowed(0x15000000ULL, 0x1000) && !DspPaAllowed(0x15001000ULL, 4), "smmu gr0 page only");
    CHECK(!DspPaAllowed(0x8BB00000ULL, 0x1000) && !DspPaAllowed(0x88C00000ULL, 0x1000), "carveouts never mapped in mode 1");
    CHECK(!DspPaAllowed(0x00408000ULL, 4) && !DspPaAllowed(0x0C300000ULL, 4) && !DspPaAllowed(0x18220000ULL, 4) &&
          !DspPaAllowed(0x80860000ULL, 4), "IPCC/QMP/RSC/cmd-db not readable");
    CHECK(!DspPaAllowed(0xFFFFFFFFFFFFF000ULL, 0x2000) && !DspPaAllowed(0x80900000ULL, 0), "wrap/zero");
    CHECK(DspOverlap(0x80000000ULL, 0x1000000, 0x80900000ULL, 1) && !DspOverlap(0x80000000ULL, 0x900000, 0x80900000ULL, 1), "overlap");
    CHECK(DspSmrMatch(0x80000541u, 0x541) && !DspSmrMatch(0x00000541u, 0x541) && DspSmrMatch(0x80030540u, 0x543) &&
          !DspSmrMatch(0x80010540u, 0x542) && DspSmrMatch(0x80001801u, 0x1801), "smr match");

    CHECK(DspModeEff(0, 1, &rej) == 0 && DspModeEff(1, 1, &rej) == 1 && rej == 0, "mode 0/1");
    CHECK(DspModeEff(9, 1, &rej) == 0 && (rej & DSP_REJ_MODE), "mode 9 -> 0");
#if DSP_SMC_ALLOWED
    rej = 0; CHECK(DspModeEff(3, 0, &rej) == 3 && rej == 0, "allowed build: 3");
#else
    rej = 0; CHECK(DspModeEff(3, 1, &rej) == 1 && DspModeEff(4, 1, &rej) == 1 && rej == DSP_REJ_BUILD, "build refuses 3..4");
#endif
#if DSP_SMC_PROBE
    rej = 0; CHECK(DspModeEff(2, 1, &rej) == 2 && rej == 0, "probe build: 2 with DspSmcProbe 1");
    rej = 0; CHECK(DspModeEff(2, 0, &rej) == 1 && rej == DSP_REJ_KEY, "2 without key -> 1");
    rej = 0; CHECK(DspModeEff(2, 2, &rej) == 1 && DspModeEff(2, 0xFFFFFFFFu, &rej) == 1 && rej == DSP_REJ_KEY, "key must be exactly 1");
    CHECK(DspGateScm(2, 1, 1, 1, 0) == DSP_W_KILL && DspGateScm(2, 0, 1, 1, 0) == DSP_W_PENDPREV &&
          DspGateScm(2, 0, 0, 1, 0) == DSP_W_ONE && DspGateScm(2, 0, 0, 0, 0) == DSP_W_PEND && DspGateScm(2, 0, 0, 0, 1) == DSP_W_ON &&
          DspGateScm(1, 0, 0, 0, 1) == DSP_W_OFF && DspGateScm(3, 0, 0, 0, 1) == DSP_W_OFF, "scm gate order");
#else
    rej = 0; CHECK(DspModeEff(2, 1, &rej) == 1 && rej == DSP_REJ_BUILD, "no-probe build refuses 2 even with key");
    CHECK(DspGateScm(2, 0, 0, 0, 1) == DSP_W_BUILD, "scm gate compiled out");
#endif
    rej = 0; CHECK(DspMmioSet(0x7, &rej) == (DSP_RD_SMEM | DSP_RD_TCSR) && rej == 0, "S1-A: smem + tcsr together");
    rej = 0; CHECK(DspMmioSet(0xF, &rej) == (DSP_RD_SMEM | DSP_RD_TCSR) && (rej & DSP_REJ_MULTI), "smr dropped from combo");
    rej = 0; CHECK(DspMmioSet(0xC | 1, &rej) == DSP_RD_TCSR && (rej & DSP_REJ_MULTI), "tcsr + smr -> tcsr");
    rej = 0; CHECK(DspMmioSet(0xA, &rej) == DSP_RD_SMEM && (rej & DSP_REJ_MULTI), "smem + smr -> smem");
    rej = 0; CHECK(DspMmioSet(0x9, &rej) == DSP_RD_SMR && rej == 0, "smr alone");
    rej = 0; CHECK(DspMmioSet(0x4, &rej) == DSP_RD_TCSR && rej == 0, "tcsr alone");
    rej = 0; CHECK(DspMmioSet(0x1, &rej) == 0, "fw only -> no mmio");
    rej = 0; CHECK(DspMmioSet(0xFFFFFFF0u, &rej) == 0 && rej == 0, "unknown bits ignored");

    CHECK(DspGateRead(0, 2, 0, 0, 0, 1, 0) == DSP_W_OFF && DspGateRead(1, 0, 0, 0, 0, 1, 0) == DSP_W_OFF, "off");
    CHECK(DspGateRead(1, 2, 1, 1, 1, 0, 1) == DSP_W_KILL, "kill first");
    CHECK(DspGateRead(1, 2, 0, 1, 1, 0, 1) == DSP_W_PENDPREV, "pendprev");
    CHECK(DspGateRead(1, 2, 0, 0, 1, 0, 1) == DSP_W_ONE, "one risky");
    CHECK(DspGateRead(1, 2, 0, 0, 0, 0, 1) == DSP_W_PEND, "pend");
    CHECK(DspGateRead(1, 2, 0, 0, 0, 1, 1) == DSP_W_RAM, "ram");
    CHECK(DspGateRead(1, 2, 0, 0, 0, 1, 0) == DSP_W_ON, "on");
#if DSP_SMC_ALLOWED
    CHECK(DspGatePil(1, 1, 1, 1, 0, 1, 0, 0, 0, 0) == DSP_W_KILL, "pil kill");
    CHECK(DspGatePil(0, 1, 1, 1, 0, 1, 0, 0, 0, 0) == DSP_W_SPEND, "pil start-pending from previous boot");
    CHECK(DspGatePil(0, 0, 1, 1, 0, 1, 0, 0, 0, 0) == DSP_W_ONE, "pil one");
    CHECK(DspGatePil(0, 0, 0, 1, 0, 1, 0, 0, 0, 0) == DSP_W_ONCE, "pil once per boot");
    CHECK(DspGatePil(0, 0, 0, 0, 0, 1, 0, 0, 0, 0) == DSP_W_FW, "pil fw");
    CHECK(DspGatePil(0, 0, 0, 0, 1, 1, 0, 0, 0, 0) == DSP_W_RAM, "pil ram");
    CHECK(DspGatePil(0, 0, 0, 0, 1, 0, 0, 0, 0, 0) == DSP_W_SCM, "pil scm");
    CHECK(DspGatePil(0, 0, 0, 0, 1, 0, 1, 0, 0, 0) == DSP_W_PEPIF, "pil pep interface");
    CHECK(DspGatePil(0, 0, 0, 0, 1, 0, 1, 1, 0, 0) == DSP_W_LOCK, "pil smem lock");
    CHECK(DspGatePil(0, 0, 0, 0, 1, 0, 1, 1, 1, 0) == DSP_W_PEND, "pil pend");
    CHECK(DspGatePil(0, 0, 0, 0, 1, 0, 1, 1, 1, 1) == DSP_W_ON, "pil on");
#else
    CHECK(DspGatePil(0, 0, 0, 0, 1, 0, 1, 1, 1, 1) == DSP_W_BUILD, "pil compiled out");
#endif
    CHECK(DspGatePilShadow(0, 0, 0, 1, 0, 0, 0) == DSP_W_SCM && DspGatePilShadow(0, 1, 0, 1, 0, 1, 1) == DSP_W_SPEND &&
          DspGatePilShadow(0, 0, 0, 0, 0, 1, 1) == DSP_W_FW && DspGatePilShadow(0, 0, 0, 1, 0, 1, 1) == DSP_W_ON, "shadow");

    /* SCM: IDs from Linux (ARM_SMCCC_CALL_VAL(STD, SMC64, SIP, fnid)) and umi (SCM_64 | SCM_SIP | s<<8 | c) */
    CHECK(DSP_SCM_PAS_INIT == 0x42000201u && DSP_SCM_PAS_MEMSETUP == 0x42000202u && DSP_SCM_PAS_AUTHRESET == 0x42000205u &&
          DSP_SCM_PAS_ISSUP == 0x42000207u && DSP_SCM_INFO_AVAIL == 0x42000601u, "scm ids");
    CHECK(((1u << 30) | (2u << 24) | (2u << 8) | 1u) == DSP_SCM_PAS_INIT, "umi encoding equal");
    CHECK(DSP_SCM_ARGS(2, DSP_SCM_VAL, DSP_SCM_RW, 0) == 0x82u && DSP_SCM_ARGS(3, 0, 0, 0) == 3u && DSP_SCM_ARGS(1, 0, 0, 0) == 1u,
          "arginfo (umi SCM_VALUE_AND_BUF = 2|(2<<6))");
    CHECK(DSP_SCM_AVAIL_ARG(2, 1) == 0x02000201u, "is_call_avail arg");
    CHECK(!DspScmAllowed(DSP_SCM_PAS_SHUTDOWN, 4) && !DspScmAllowed(DSP_SCM_PAS_INIT, 2) && DspScmAllowed(DSP_SCM_PAS_ISSUP, 2) &&
          !DspScmAllowed(DSP_SCM_INFO_AVAIL, 1) && DspScmAllowed(DSP_SCM_PAS_AUTHRESET, 3) && !DspScmAllowed(0x42000101u, 4),
          "scm whitelist (never SHUTDOWN)");
    CHECK(DspScmNext(0, &ra, &rb) == DSP_SA_DONE && DspScmNext(-5, &ra, &rb) == DSP_SA_DONE, "done");
    CHECK(DspScmNext(1, &ra, &rb) == DSP_SA_RESUME && ra == 1, "resume");
    { unsigned i, a = 0; ra = 0; rb = 0;
      for (i = 0; i < 20; i++) a |= (DspScmNext(-12, &ra, &rb) != DSP_SA_SLEEP);
      CHECK(a == 0 && DspScmNext(-12, &ra, &rb) == DSP_SA_FAIL, "ebusy 20 x 30 ms then fail");
      ra = 0; rb = 0; for (i = 0; i < 2000; i++) a |= (DspScmNext(1, &ra, &rb) != DSP_SA_RESUME);
      CHECK(a == 0 && DspScmNext(1, &ra, &rb) == DSP_SA_FAIL, "resume cap 2000"); }
    CHECK(DspScmNext(2, &ra, &rb) == DSP_SA_FAIL, "waitq not expected on sm8250");
    CHECK(DspScmRc(0) == 0 && DspScmRc(1) == 1 && DspScmRc(0xFFFFFFFFFFFFFFF4ULL) == -12 && DspScmRc(0xFFFFFFF4ULL) == -0x10001 &&
          DspScmRc(0x8000000000000000ULL) == -0x10001, "x0 as signed long (EBUSY only sign-extended)");
    TestScmWl();

    memset(&v, 0, sizeof(v));
    CHECK(DspVoteSet(&v, 1, 384, 384) == 1 && v.Agg[0] == 384, "slpi vote");
    CHECK(DspVoteSet(&v, 0, 256, 128) == 0 && v.Agg[0] == 384 && v.Agg[1] == 384, "adsp lower: no TCS write");
    CHECK(DspVoteDrop(&v, 1) == 1 && v.Agg[0] == 256 && v.Agg[1] == 128, "drop slpi -> adsp level");
    CHECK(DspVoteDrop(&v, 0) == 1 && v.Agg[0] == 0 && v.Agg[1] == 0, "all dropped");
    CHECK(DspVoteSet(&v, 2, 1, 1) == 2 && DspVoteSet(&v, 0, 385, 0) == 2 && v.Agg[0] == 0, "refuse bad client / above cap");
}

int main(int argc, char **argv)
{
    TestElf();
    TestSmem();
    TestMisc();
    if (argc >= 3) {
        TestReal(argv[1], DSP_SS_ADSP, 20, 0x2500000ULL);
        TestReal(argv[2], DSP_SS_SLPI, 22, 0x2F00000ULL);
    }
    printf("dspcore%s%s: %d checks, %d failed\n", DSP_SMC_ALLOWED ? " (SMC allowed)" : "", DSP_SMC_PROBE ? " (probe)" : "", gChecks, gFail);
    return gFail != 0;
}
