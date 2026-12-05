/*
 * pipadsp_run.h -- pipadsp 0.1.0.5: the sequence of one boot (modes 0/1/2) on top of a HAL. Included ONCE:
 * in pipadsp.c (HAL = WDK) and in test/dspdrv.c (HAL = a model with an access log). No new threads, timers or IRQs.
 *
 * HAL provided by the includer (everything at PASSIVE):
 *   int   DspHalGet(name, *v)          0 = a value is present in Device Parameters
 *   void  DspHalPut(name, v)           write without flush (results)
 *   int   DspHalPutDurable(name, v)    write + ZwFlushKey; 0 = on disk
 *   int   DspHalOtherRisky(*who)       1 = another risky module of this boot is active (pipapep RpmhMode/AopMode/EpssMode>=2,
 *                                      pipaaw AwMode); *who -- the code
 *   int   DspHalReadHead(ss, buf, max, *got, *fileSize)  0 = the first *got bytes of the firmware file of ss were read
 *   int   DspHalRamHit(pa, len)        1 = overlaps Windows RAM (MmGetPhysicalMemoryRanges), -1 = no map, 0 = no
 *   void *DspHalMap(pa, len)           MmMapIoSpaceEx(PAGE_READONLY | PAGE_NOCACHE); NULL = failed
 *   void  DspHalUnmap(va, len)
 *   int   DspHalRd32(va, off, *v)      read under SEH; 0 = ok
 *   DSP_SMC_PROBE only (mode 2):
 *   int   DspHalScmBegin(void)         0 = PASSIVE_LEVEL and the thread is pinned to CPU0; otherwise no SMC is made
 *   void  DspHalScmEnd(void)           unpin
 *   void  DspHalScmLock/Unlock(void)   one SMC chain at a time (KMUTEX, IRQL stays PASSIVE); held for the duration of
 *                                      INTERRUPTED resumes, released for the EBUSY sleep (as qcom_scm-smc.c:131-145)
 *   int   DspHalSmc(in, out)           dspsmc.asm: the ONLY smc instruction; 0 = executed, otherwise the asm refused (nothing happened)
 *   dsp_u32 DspHalMs(void), void DspHalSleepMs(ms)   time (KeQueryInterruptTime) and sleep (KeDelayExecutionThread)
 *
 * Rules (built in here, checked by test/dspdrv.c):
 *   - mode 0: only Dsp_Ver/Dsp_Mode/Dsp_Why, no file, RAM query or MMIO;
 *   - mode 1, FW bit: only files from disk and a RAM map query (no MMIO);
 *   - mode 1, MMIO (0.1.0.3): the DspMmioSet set -- SMEM and/or TCSR together, or SMR alone; only addresses from gDspPaRd, read
 *     only; the RAM check of ALL regions of the set before the first mapping (all or nothing); Dsp_Pend=1 on disk BEFORE the first
 *     mapping, Dsp_RdStep = the bit in flight on disk before each region; SEH => stop (the next bits are not read);
 *     Dsp_Pend from the previous boot => Dsp_AutoKill=1 and no MMIO in this boot (Dsp_RdStep of the previous boot is kept for analysis);
 *     SEH during a read => Dsp_AutoKill=1 at once -- this is only an ADDITIONAL guard: on ARM64 an SEA/XPU violation (external
 *     abort) is not caught by SEH, the result is a bugcheck or a TZ reset; then the main guard is Dsp_Pend from the previous boot + AutoKill;
 *   - SMEM: the header page, the TOC page, then one APPS/global partition at a time are mapped; partitions of other hosts --
 *     never (Linux smem.c:1065-1073, :1030-1039);
 *   - 0.1.0.4 (analysis of S1-A: Dsp_RdErr 5 = DSP_SE_ENTRY on entry 0): the raw TOC goes to the registry (Dsp_TocPa, Dsp_SmemSize,
 *     Dsp_TocM0..M3 = the first 16 bytes, Dsp_TocNum, Dsp_TocN<i>O/S/H for i < 16, Dsp_TocBad/BadIdx/BadWhy/BadW0..WB); an entry outside
 *     the bounds is skipped (not mapped), the remaining partitions are read; Dsp_RdErr stays 5 if anything was skipped;
 *   - 0.1.0.5 (analysis of S1-A2: entry 0 = the TOC page itself, hosts 0xFFFF/0xFFFF): entries of other hosts are skipped BEFORE the bounds
 *     (as Linux does), counted in Dsp_TocSkipHost, not in Dsp_TocBad; Dsp_SmemParts = only APPS/global entries within the bounds
 *     (in 0.1.0.4 -- all entries within the bounds, foreign ones too); the bounds are not relaxed;
 *   - mode 2 (SCM probe, DSP_SMC_PROBE 1): only DspMode = 2 AND DspSmcProbe = 1 (otherwise as 1, Dsp_Rej |= 0x10); the MMIO bits
 *     are ignored (Dsp_Rej |= 0x8); DspSmcProbe = 0 with ZwFlushKey AT ONCE (one attempt per human "yes", even if the gates
 *     refuse); the DspGateScm gate (kill, Pend of the previous boot, another module); BEFORE the first SMC Dsp_Pend = 1 with ZwFlushKey
 *     (if anything was not written -- no SMC); then only the gDspScmWl tuples, one by one,
 *     EBUSY -- up to 20 x 30 ms, INTERRUPTED -- up to 2000 resumes (abandoned => Dsp_AutoKill = 1), overall timeout 3 s;
 *     afterwards Dsp_Pend = 0; results in Dsp_Scm_*;
 *   - modes 3/4 (PIL): not in the build (DSP_SMC_ALLOWED 0) => act as 1, Dsp_Rej |= 0x2 (bit 1); the PIL gates are only "shadow" ones.
 */
#include "dspcore.h"

#define DSP_HEAD_MAX     0x10000u      /* ehdr + phdr + hash (in pipa the hash is up to 0x3000) */
#define DSP_E_FILE       0x40u         /* no file / could not be read */
#define DSP_ERR_RUN      0xFFFFu       /* Dsp_Err at start; if it stays => the boot died in the middle of PrepareHardware */

typedef struct _DSP_WIN { dsp_u32 Off, Len; void *Va; } DSP_WIN;
typedef struct _DSP_RUN {
    DSP_WIN Win;                       /* one open SMEM window (offset from DSP_PA_SMEM) */
    dsp_u32 Seh;                       /* an exception occurred during a read */
    dsp_u32 Reads;
} DSP_RUN;

static int DspSmemRd(void *ctx, dsp_u32 off, void *dst, dsp_u32 len)
{
    DSP_RUN *r = (DSP_RUN *)ctx;
    dsp_u32 i, v;
    if (r->Seh || r->Win.Va == 0 || (off & 3u) || (len & 3u) || off < r->Win.Off ||
        (dsp_u64)off + len > (dsp_u64)r->Win.Off + r->Win.Len) return -1;
    for (i = 0; i < len; i += 4) {
        if (DspHalRd32(r->Win.Va, off - r->Win.Off + i, &v) != 0) { r->Seh = 1; return -1; }
        ((dsp_u8 *)dst)[i] = (dsp_u8)v; ((dsp_u8 *)dst)[i + 1] = (dsp_u8)(v >> 8);
        ((dsp_u8 *)dst)[i + 2] = (dsp_u8)(v >> 16); ((dsp_u8 *)dst)[i + 3] = (dsp_u8)(v >> 24);
        r->Reads++;
    }
    return 0;
}

static int DspWinOpen(DSP_RUN *r, dsp_u32 off, dsp_u32 len)
{
    r->Win.Va = 0;
    if (!DspPaAllowed(DSP_PA_SMEM + off, len)) return -1;
    r->Win.Va = DspHalMap(DSP_PA_SMEM + off, len);
    if (r->Win.Va == 0) return -1;
    r->Win.Off = off; r->Win.Len = len;
    return 0;
}
static void DspWinClose(DSP_RUN *r) { if (r->Win.Va) DspHalUnmap(r->Win.Va, r->Win.Len); r->Win.Va = 0; }

/* ---- FW bit: files + RAM check of the carveout and SMEM (no MMIO) ---- */
static const wchar_t *const gDspTag[DSP_SS_N][9] = {
    { L"Dsp_A_Err", L"Dsp_A_ErrIdx", L"Dsp_A_Phnum", L"Dsp_A_Nload", L"Dsp_A_Span", L"Dsp_A_Lo", L"Dsp_A_Meta", L"Dsp_A_Fnv", L"Dsp_A_Ram" },
    { L"Dsp_S_Err", L"Dsp_S_ErrIdx", L"Dsp_S_Phnum", L"Dsp_S_Nload", L"Dsp_S_Span", L"Dsp_S_Lo", L"Dsp_S_Meta", L"Dsp_S_Fnv", L"Dsp_S_Ram" },
};

static dsp_u32 DspFwOne(dsp_u32 ss, dsp_u8 *buf, DSP_PHDR *ph)
{
    const DSP_SS *s = &gDspSs[ss];
    DSP_IMG m;
    DSP_PLAN p;
    dsp_u32 got = 0, e;
    dsp_u64 fsz = 0;
    int ram = DspHalRamHit(s->Base, s->Size);

    DspHalPut(gDspTag[ss][8], (dsp_u32)(ram < 0 ? 0xFFu : (dsp_u32)ram));
    if (DspHalReadHead(ss, buf, DSP_HEAD_MAX, &got, &fsz) != 0 || got > DSP_HEAD_MAX) {
        DspHalPut(gDspTag[ss][0], DSP_E_FILE);
        return DSP_E_FILE;
    }
    e = DspElfParse(buf, got, fsz, ph, DSP_ELF_MAXPH, &m);
    if (e == DSP_E_OK) e = DspPlan(ph, &m, s->Base, s->Size, &p); else p.ErrIdx = m.ErrIdx;
    DspHalPut(gDspTag[ss][0], e);
    DspHalPut(gDspTag[ss][1], e == DSP_E_OK ? 0 : (m.Err ? m.ErrIdx : p.ErrIdx));
    DspHalPut(gDspTag[ss][2], m.Phnum);
    DspHalPut(gDspTag[ss][3], (m.Nreloc << 16) | m.Nload);
    DspHalPut(gDspTag[ss][4], (dsp_u32)m.Span);
    DspHalPut(gDspTag[ss][5], (dsp_u32)m.Lo);
    DspHalPut(gDspTag[ss][6], m.MetaLen);
    DspHalPut(gDspTag[ss][7], DspMetaFnv(buf, got, &m));
    return (e == DSP_E_OK && ram == 0) ? DSP_E_OK : (e != DSP_E_OK ? e : 0x80u);
}

/* ---- MMIO bits ---- */
/* 0.1.0.4: an indexed name without swprintf: pre + a hexadecimal digit + suf (DspHalPut copies synchronously) */
static void DspPutIdx(const wchar_t *pre, dsp_u32 i, wchar_t suf, dsp_u32 v)
{
    wchar_t n[32];
    dsp_u32 k = 0;
    while (pre[k] != 0 && k < 24) { n[k] = pre[k]; k++; }
    n[k++] = L"0123456789ABCDEF"[i & 15u];
    if (suf != 0) n[k++] = suf;
    n[k] = 0;
    DspHalPut(n, v);
}

static void DspTocPut(const DSP_TOC *t)
{
    dsp_u32 i;
    DspHalPut(L"Dsp_TocPa", (dsp_u32)(DSP_PA_SMEM + DSP_SMEM_TOC_OFF));   /* 0x80AFF000 with 2 MiB */
    DspHalPut(L"Dsp_SmemSize", DSP_SMEM_SIZE);
    for (i = 0; i < 4; i++) DspPutIdx(L"Dsp_TocM", i, 0, t->Hdr[i]);
    DspHalPut(L"Dsp_TocNum", t->Num);
    DspHalPut(L"Dsp_SmemParts", t->N);
    DspHalPut(L"Dsp_TocSkipHost", t->Skip);
    DspHalPut(L"Dsp_TocBad", t->Bad);
    DspHalPut(L"Dsp_TocBadIdx", t->BadIdx);
    DspHalPut(L"Dsp_TocBadWhy", t->BadWhy);
    if (t->Bad != 0)
        for (i = 0; i < 12; i++) DspPutIdx(L"Dsp_TocBadW", i, 0, t->BadRaw[i]);
    for (i = 0; i < t->Num && i < DSP_TOC_DG_N; i++) {
        DspPutIdx(L"Dsp_TocN", i, L'O', t->E[i][0]);
        DspPutIdx(L"Dsp_TocN", i, L'S', t->E[i][1]);
        DspPutIdx(L"Dsp_TocN", i, L'H', t->E[i][2]);
    }
}

static dsp_u32 DspRdSmem(DSP_RUN *r)
{
    static DSP_TOC t;                  /* 64 * 24 bytes + diagnostics, not on the kernel stack */
    static DSP_ITEM it[64];
    dsp_u32 e, te, ver = 0, init = 0, i, n, apps = 0, glob = 0, soc = 0xFFFFFFFFu;
    dsp_u32 mask[DSP_SS_N] = { 0xFFu, 0xFFu };

    if (DspWinOpen(r, 0, DSP_PAGE) != 0) return 0x100u | DSP_W_MAP;
    e = DspSmemHdr(DspSmemRd, r, &ver, &init);
    DspWinClose(r);
    DspHalPut(L"Dsp_SmemVer", ver);
    DspHalPut(L"Dsp_SmemInit", init);
    if (e != DSP_SE_OK) return e;
    if (DspWinOpen(r, DSP_SMEM_TOC_OFF, DSP_PAGE) != 0) return 0x100u | DSP_W_MAP;
    te = DspSmemToc(DspSmemRd, r, &t);
    DspWinClose(r);
    DspTocPut(&t);
    if (te != DSP_SE_OK && te != DSP_SE_ENTRY) return te;          /* ENTRY: rejected entries are skipped, the rest is read */
    for (i = 0; i < t.N; i++) {
        const DSP_PART *p = &t.P[i];
        dsp_u32 ss;
        if (!DspSmemPartAllowed(p->H0, p->H1)) continue;          /* second line of defence: since 0.1.0.5 there are no foreign entries in t.P at all */
        apps++;
        if (DspWinOpen(r, p->Off, p->Size) != 0) return 0x100u | DSP_W_MAP;
        e = DspSmemItems(DspSmemRd, r, p, it, 64, &n);
        if (e == DSP_SE_OK && p->H0 == DSP_SMEM_GLOBAL) {
            dsp_u32 k, w[2];
            glob = n;
            for (k = 0; k < n && k < 64; k++)
                if (it[k].Id == DSP_SMEM_SOCINFO && it[k].Size >= 8 && DspSmemRd(r, it[k].Off, w, 8) == 0) soc = w[1];
        }
        for (ss = 0; ss < DSP_SS_N && e == DSP_SE_OK; ss++) {
            dsp_u32 rem = gDspSs[ss].SmemHost;
            if ((p->H0 == DSP_SMEM_HOST_APPS && p->H1 == rem) || (p->H1 == DSP_SMEM_HOST_APPS && p->H0 == rem))
                mask[ss] = DspItemMask(it, n < 64 ? n : 64, &gDspSs[ss]);
        }
        DspWinClose(r);
        if (e != DSP_SE_OK) return 0x1000u | (i << 8) | e;
    }
    DspHalPut(L"Dsp_SmemApps", apps);
    DspHalPut(L"Dsp_SmemGlob", glob);
    DspHalPut(L"Dsp_SocId", soc);
    DspHalPut(L"Dsp_A_Items", mask[DSP_SS_ADSP]);
    DspHalPut(L"Dsp_S_Items", mask[DSP_SS_SLPI]);
    return te;                                                      /* 0.1.0.4: ENTRY = something was skipped (Dsp_TocBad*) */
}

static dsp_u32 DspRdTcsr(void)
{
    void *va;
    dsp_u32 v = 0xFFFFFFFFu;
    if (!DspPaAllowed(DSP_PA_TCSR_LOCK3, DSP_PAGE) || (va = DspHalMap(DSP_PA_TCSR_LOCK3, DSP_PAGE)) == 0) return 0x100u | DSP_W_MAP;
    if (DspHalRd32(va, 0, &v) != 0) { DspHalUnmap(va, DSP_PAGE); return 0x200u; }
    DspHalUnmap(va, DSP_PAGE);
    DspHalPut(L"Dsp_Lock3", v);         /* 0 free; 1 APPS (someone in Windows, or a leftover); anything else -- a remote processor */
    return 0;
}

static dsp_u32 DspRdSmr(void)
{
    static const wchar_t *const nm[5] = { L"Dsp_Smr541", L"Dsp_Smr542", L"Dsp_Smr543", L"Dsp_Smr1801", L"Dsp_Smr1803" };
    dsp_u32 hit[5] = { 0, 0, 0, 0, 0 };
    void *va;
    dsp_u32 id0 = 0, n, i, k, v, valid = 0;
    if (!DspPaAllowed(DSP_PA_SMMU_GR0, DSP_PAGE) || (va = DspHalMap(DSP_PA_SMMU_GR0, DSP_PAGE)) == 0) return 0x100u | DSP_W_MAP;
    if (DspHalRd32(va, DSP_SMMU_ID0, &id0) != 0) { DspHalUnmap(va, DSP_PAGE); return 0x200u; }
    n = id0 & 0xFFu;
    DspHalPut(L"Dsp_SmmuId0", id0);
    if (n == 0 || n > DSP_SMMU_MAXSMR || id0 == 0xFFFFFFFFu) { DspHalUnmap(va, DSP_PAGE); return 0x300u; }
    for (i = 0; i < n; i++) {
        if (DspHalRd32(va, DSP_SMMU_SMR(i), &v) != 0) { DspHalUnmap(va, DSP_PAGE); return 0x200u; }
        if (v >> 31) valid++;
        for (k = 0; k < 5; k++) if (hit[k] == 0 && DspSmrMatch(v, gDspSids[k])) hit[k] = i + 1;
    }
    DspHalUnmap(va, DSP_PAGE);
    DspHalPut(L"Dsp_SmrValid", valid);
    for (k = 0; k < 5; k++) DspHalPut(nm[k], hit[k]);   /* SMR index + 1; 0 = the SID is not mapped */
    return 0;
}

/* ---- mode 2: SCM probe ---- */
#if DSP_SMC_PROBE
#define DSP_SCM_X0_TIME  (-0x8001)     /* own codes in Dsp_Scm_<Q> (upper 16 bits 0x7FFF): probe timeout */
#define DSP_SCM_X0_HAL   (-0x8002)     /* 0x7FFE: HAL/asm refused, smc not executed */
typedef struct _DSP_SCMST { dsp_u32 Smc, Busy, Resume, Abandon, T0; } DSP_SCMST;

/* One call from the allow-list. Returns DSP_SA_DONE (and x0, x1 of the answer) or DSP_SA_FAIL. As Linux __scm_smc_do: the lock is held for the whole
 * INTERRUPTED chain (x0 = 1, the same x1..x5, x6 = session from the answer), EBUSY -- release, 30 ms, repeat the whole call. */
static dsp_u32 DspScmCall(dsp_u32 q, DSP_SCMST *st, dsp_u64 *x0, dsp_u64 *x1)
{
    DSP_SMC_IN in;
    DSP_SMC_OUT out;
    dsp_u32 i, resumes = 0, busy = 0, a = DSP_SA_FAIL;

    if (q >= DSP_SCM_WL_N) return DSP_SA_FAIL;
    for (;;) {
        for (i = 0; i < 8; i++) in.X[i] = 0;
        in.X[0] = gDspScmWl[q].Fn; in.X[1] = gDspScmWl[q].ArgInfo; in.X[2] = gDspScmWl[q].Arg;
        if (DspScmProbeOk(&in) != (int)q) return DSP_SA_FAIL;
        if (DspHalMs() - st->T0 > DSP_SCM_TIMEOUT_MS) { *x0 = (dsp_u64)(long long)DSP_SCM_X0_TIME; return DSP_SA_FAIL; }
        DspHalScmLock();
        for (;;) {
            out.X0 = out.X1 = out.X2 = out.X3 = out.X6 = 0;
            if (DspHalSmc(&in, &out) != 0) { DspHalScmUnlock(); *x0 = (dsp_u64)(long long)DSP_SCM_X0_HAL; return DSP_SA_FAIL; }
            st->Smc++;
            a = DspScmNext(DspScmRc(out.X0), &resumes, &busy);
            if (a != DSP_SA_RESUME) break;
            st->Resume++;
            in.X[0] = DSP_SCM_INTERRUPTED;          /* x1..x5 -- the same (qcom_scm-smc.c:45-54) */
            in.X[6] = out.X6;
        }
        DspHalScmUnlock();
        *x0 = out.X0; *x1 = out.X1;
        if (a == DSP_SA_DONE) return DSP_SA_DONE;
        if (a == DSP_SA_SLEEP) { st->Busy++; DspHalSleepMs(DSP_SCM_BUSY_MS); continue; }
        /* the TZ session was abandoned in the middle of a call: INTERRUPTED beyond the limit or (0.1.0.3) WAITQ_SLEEP -- the call stayed in the TZ queue,
         * and pipadsp has no WAITQ_RESUME/WAKE => Dsp_AutoKill, as for INTERRUPTED */
        if (DspScmRc(out.X0) == DSP_SCM_INTERRUPTED || DspScmRc(out.X0) == DSP_SCM_WAITQ_SLEEP) st->Abandon = 1;
        return DSP_SA_FAIL;
    }
}

static const wchar_t *const gDspScmTag[DSP_SCM_WL_N] = {
    L"Dsp_Scm_Self", L"Dsp_Scm_AvSup", L"Dsp_Scm_AvInit", L"Dsp_Scm_AvMem", L"Dsp_Scm_AvAuth", L"Dsp_Scm_AvAssign",
    L"Dsp_Scm_Sup1", L"Dsp_Scm_Sup12",
};

/* The whole probe. *sup -- bit ss = PAS is supported (for the shadow PIL gates). Returns Dsp_Why (DSP_W_ON = passed). */
static dsp_u32 DspScmProbe(dsp_u32 *sup)
{
    DSP_SCMST st;
    dsp_u32 q, avail = 0, done = 0, why = DSP_W_ON;
    int pinned;
    dsp_u64 x0, x1;

    st.Smc = st.Busy = st.Resume = st.Abandon = 0;
    st.T0 = DspHalMs();
    *sup = 0;
    for (q = 0; q < DSP_SCM_WL_N; q++) DspHalPut(gDspScmTag[q], 0xFFFFFFFFu);      /* not asked */
    pinned = DspHalScmBegin() == 0;
    if (!pinned) why = DSP_W_SCMIRQL;
    for (q = 0; q < DSP_SCM_WL_N && why == DSP_W_ON; q++) {
        /* PAS_IS_SUPPORTED -- only if TZ said that such a call exists (qcom_scm.c:791-793) */
        if ((q == DSP_SCM_Q_SUP1 || q == DSP_SCM_Q_SUP12) && !(avail & (1u << DSP_SCM_Q_AVSUP))) continue;
        x0 = x1 = 0;
        if (DspScmCall(q, &st, &x0, &x1) != DSP_SA_DONE) {
            why = st.Abandon ? DSP_W_SCMABAND : (DspScmRc(x0) == DSP_SCM_X0_TIME ? DSP_W_SCMTIME : DSP_W_SCMFAIL);
            DspHalPut(gDspScmTag[q], ((dsp_u32)DspScmRc(x0) & 0xFFFFu) << 16 | ((dsp_u32)x1 & 0xFFFFu));
            break;
        }
        done |= 1u << q;
        DspHalPut(gDspScmTag[q], ((dsp_u32)DspScmRc(x0) & 0xFFFFu) << 16 | (x1 > 0xFFFFu ? 0xFFFFu : (dsp_u32)x1));
        if (x0 == 0 && x1 != 0) avail |= 1u << q;
        if (q == DSP_SCM_Q_SELF && !(x0 == 0 && x1 == 1)) why = DSP_W_SCMSELF;   /* the SMC64 convention is not confirmed */
    }
    if (pinned) DspHalScmEnd();
    if (avail & (1u << DSP_SCM_Q_SUP1)) *sup |= 1u << DSP_SS_ADSP;
    if (avail & (1u << DSP_SCM_Q_SUP12)) *sup |= 1u << DSP_SS_SLPI;
    DspHalPut(L"Dsp_Scm_Avail", avail);
    DspHalPut(L"Dsp_Scm_Done", done);
    DspHalPut(L"Dsp_Scm_Smc", st.Smc);
    DspHalPut(L"Dsp_Scm_Busy", st.Busy);
    DspHalPut(L"Dsp_Scm_Resume", st.Resume);
    DspHalPut(L"Dsp_Scm_Ms", DspHalMs() - st.T0);
    DspHalPut(L"Dsp_Scm_Why", why);
    return why;
}
#endif

static dsp_u64 DspRdPa(dsp_u32 bit) { return bit == DSP_RD_SMEM ? DSP_PA_SMEM : bit == DSP_RD_TCSR ? DSP_PA_TCSR_LOCK3 : DSP_PA_SMMU_GR0; }
static dsp_u32 DspRdLen(dsp_u32 bit) { return bit == DSP_RD_SMEM ? DSP_SMEM_SIZE : DSP_PAGE; }

/* The whole boot. Returns Dsp_Why. */
static dsp_u32 DspRun(dsp_u8 *buf, DSP_PHDR *ph)
{
    dsp_u32 raw = 0, rdm = DSP_RD_FW, kill = 0, killPrev, pendPrev = 0, fails = 0, rej = 0, mode, bit, set, other = 0, who = 0;
    dsp_u32 sp[DSP_SS_N] = { 0, 0 }, fw[DSP_SS_N] = { DSP_E_FILE, DSP_E_FILE }, why, e = 0, ss, probeKey = 0;
#if DSP_SMC_PROBE
    dsp_u32 sup = 0, keyOk;
#endif
    int ram;
    DSP_RUN r;

    r.Win.Va = 0; r.Seh = 0; r.Reads = 0;
    DspHalPut(L"Dsp_Ver", DSP_VER);
    DspHalPut(L"Dsp_Err", DSP_ERR_RUN);
    (void)DspHalGet(L"DspMode", &raw);
    (void)DspHalGet(L"DspRd", &rdm);
    (void)DspHalGet(L"Dsp_AutoKill", &kill);
    (void)DspHalGet(L"Dsp_Pend", &pendPrev);
    (void)DspHalGet(L"Dsp_Fails", &fails);
    (void)DspHalGet(L"AdspStartPending", &sp[DSP_SS_ADSP]);
    (void)DspHalGet(L"SlpiStartPending", &sp[DSP_SS_SLPI]);
    (void)DspHalGet(L"DspSmcProbe", &probeKey);
    mode = DspModeEff(raw, probeKey, &rej);
    killPrev = kill;
    DspHalPut(L"Dsp_Mode", mode);

    /* the previous boot died in the middle of MMIO: auto-kill (only a human clears it) */
    if (pendPrev != 0) {
        if (DspHalPutDurable(L"Dsp_AutoKill", 1) == 0) {
            kill = 1;
            (void)DspHalPutDurable(L"Dsp_Fails", fails + 1);
            (void)DspHalPutDurable(L"Dsp_Pend", 0);
        } else {
            kill = 1;                                   /* not written -- we do nothing in this boot either way */
        }
    }
    if (mode == DSP_M_OFF) {
        DspHalPut(L"Dsp_Rej", rej);
        DspHalPut(L"Dsp_Why", DSP_W_OFF);
        DspHalPut(L"Dsp_Err", 0);
        return DSP_W_OFF;
    }

    /* FW: headers + RAM check (no MMIO) */
    if (rdm & DSP_RD_FW) {
        for (ss = 0; ss < DSP_SS_N; ss++) fw[ss] = DspFwOne(ss, buf, ph);
        ram = DspHalRamHit(DSP_PA_SMEM, DSP_SMEM_SIZE);
        DspHalPut(L"Dsp_SmemRam", (dsp_u32)(ram < 0 ? 0xFFu : (dsp_u32)ram));
    }
    other = (dsp_u32)DspHalOtherRisky(&who);
    DspHalPut(L"Dsp_Other", other ? who : 0);

#if DSP_SMC_PROBE
    /* mode 2: the only risk of this boot is the SMC; there are no MMIO bits */
    if (mode == DSP_M_SCMPROBE) {
        if (rdm & DSP_RD_MMIO) rej |= DSP_REJ_MMIO2;
        DspHalPut(L"Dsp_Rej", rej);
        DspHalPut(L"Dsp_Bit", 0);
        keyOk = DspHalPutDurable(L"DspSmcProbe", 0) == 0;    /* one attempt per human "yes", even if the gates refuse */
        why = DspGateScm(mode, killPrev, pendPrev, other, 1);
        if (why == DSP_W_ON && !keyOk) why = DSP_W_KEYW;
        if (why == DSP_W_ON && DspHalPutDurable(L"Dsp_Pend", 1) != 0) why = DSP_W_PEND;
        if (why == DSP_W_ON) {
            why = DspScmProbe(&sup);
            if (why == DSP_W_SCMABAND) {
                (void)DspHalPutDurable(L"Dsp_AutoKill", 1);
                (void)DspHalPutDurable(L"Dsp_Fails", fails + 1);
            }
            (void)DspHalPutDurable(L"Dsp_Pend", 0);
        }
        for (ss = 0; ss < DSP_SS_N; ss++)
            DspHalPut(ss == DSP_SS_ADSP ? L"Dsp_A_PilWhy" : L"Dsp_S_PilWhy",
                      (DspGatePil(kill, sp[ss], other, 0, fw[ss] == DSP_E_OK, 0, (sup >> ss) & 1u, 0, 0, 0) << 8) |
                      DspGatePilShadow(kill, sp[ss], other, fw[ss] == DSP_E_OK, 0, (sup >> ss) & 1u, 0));
        DspHalPut(L"Dsp_Why", why);
        DspHalPut(L"Dsp_Err", 0);
        return why;
    }
#endif

    /* shadow PIL gates (mode 1): there is no SCM probe in this boot and no vote interface in the build => scmOk = pepIf = 0 */
    for (ss = 0; ss < DSP_SS_N; ss++)
        DspHalPut(ss == DSP_SS_ADSP ? L"Dsp_A_PilWhy" : L"Dsp_S_PilWhy",
                  (DspGatePil(kill, sp[ss], other, 0, fw[ss] == DSP_E_OK, 0, 0, 0, 0, 0) << 8) |
                  DspGatePilShadow(kill, sp[ss], other, fw[ss] == DSP_E_OK, 0, 0, 0));

    set = DspMmioSet(rdm, &rej);
    DspHalPut(L"Dsp_Rej", rej);
    DspHalPut(L"Dsp_Bit", set);                         /* 0.1.0.3: the set mask (previously a single bit) */
    why = DspGateRead(mode, set, killPrev, pendPrev, other, 1, 0);
    /* RAM: all regions of the set -- before the first mapping; any overlap or no map => none */
    for (bit = DSP_RD_SMEM; why == DSP_W_ON && bit <= DSP_RD_SMR; bit <<= 1)
        if ((set & bit) && DspHalRamHit(DspRdPa(bit), DspRdLen(bit)) != 0) why = DSP_W_RAM;
    if (why == DSP_W_ON && DspHalPutDurable(L"Dsp_Pend", 1) != 0) why = DSP_W_PEND;
    if (why == DSP_W_ON) {
        dsp_u32 tried = 0, done = 0, e1 = 0, eb = 0;
        for (bit = DSP_RD_SMEM; bit <= DSP_RD_SMR; bit <<= 1) {
            if (!(set & bit)) continue;
            if (DspHalPutDurable(L"Dsp_RdStep", bit) != 0) { why = DSP_W_PEND; break; }   /* no marker -- we do not read */
            tried |= bit;
            if (bit == DSP_RD_SMEM) e = DspRdSmem(&r);
            else if (bit == DSP_RD_TCSR) e = DspRdTcsr();
            else e = DspRdSmr();
            DspWinClose(&r);
            if (e == 0) done |= bit;
            else if (e1 == 0) { e1 = e; eb = bit; }
            if (r.Seh || e == 0x200u) {
                (void)DspHalPutDurable(L"Dsp_AutoKill", 1);
                (void)DspHalPutDurable(L"Dsp_Fails", fails + 1);
                why = 0x20u;                            /* SEH: exception while reading; nothing is read after it */
                break;
            }
        }
        DspHalPut(L"Dsp_RdErr", e1);                    /* the first error of the set (0 = everything was read) */
        DspHalPut(L"Dsp_RdErrBit", eb);
        DspHalPut(L"Dsp_RdTried", tried);
        DspHalPut(L"Dsp_RdDone", done);
        DspHalPut(L"Dsp_Reads", r.Reads);
        (void)DspHalPutDurable(L"Dsp_RdStep", 0);
        (void)DspHalPutDurable(L"Dsp_Pend", 0);
    }
    DspHalPut(L"Dsp_Why", why);
    DspHalPut(L"Dsp_Err", 0);
    return why;
}
