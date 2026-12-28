/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* pipa_smmu_sid.h -- route one stream ID through the APPS SMMU the way that worked for Wi-Fi on pipa (UEFI r12 PipaPcieDxe,
 * pipasmmu 1.0.0.5): exact SMR (mask 0) in the LOWEST free index (never the last), its S2CR = TRANS to the
 * display bank (the context bank of SID 0x820, which the firmware leaves running with SCTLR.M = 0), order S2CR -> SMR,
 * readback after each write, rollback in reverse order on any mismatch. Never BYPASS (the pipa hypervisor does not take it),
 * never a new context bank, never a CB/CBAR/SCTLR write (elish wrote CBAR 0x00210000 into a free bank -- removed).
 * Pure C, no WDK (host test: tests/smmu_sid_test.c). The caller holds the SoC IPC lock (L) and runs this at DISPATCH_LEVEL. */
#pragma once

typedef unsigned int pss_u32;

#define PSS_WINDOW        0x000D0000u   /* SMMU RegisterMap of the base firmware: nothing outside is touched */
#define PSS_SID_DISP      0x820u
#define PSS_ID0           0x020u
#define   PSS_ID0_SMS       0x08000000u
#define PSS_ID1           0x024u
#define PSS_SMR(i)        (0x800u + 4u * (i))
#define   PSS_SMR_VALID     0x80000000u
#define PSS_S2CR(i)       (0xC00u + 4u * (i))
#define   PSS_S2_TYPE(v)    (((v) >> 16) & 3u)   /* 0 TRANS, 1 BYPASS, 2 FAULT */
#define   PSS_S2_MASK       0x000300FFu
#define PSS_CB_SCTLR      0x000u
#define   PSS_SCTLR_M       0x1u
#define PSS_MAX           128u
#define PSS_NONE          0xFFFFFFFFu

/* results: CREATED / EXISTS = go on; anything else = stop the driver, no SLPI, no QMP */
#define PSS_CREATED       1u
#define PSS_EXISTS        2u            /* exactly our SMR on the display bank is already there (e.g. second start) */
#define PSS_E_LAYOUT      0x20u
#define PSS_E_NODISP      0x21u         /* not exactly one valid TRANS SMR matching 0x820 */
#define PSS_E_DISPCB      0x22u         /* its bank out of range, or SCTLR.M = 1 (translating) */
#define PSS_E_OTHER       0x23u         /* some SMR already matches our SID in another form: not touched */
#define PSS_E_NOFREE      0x24u
#define PSS_E_OLDS2       0x25u         /* free entry's S2CR is BYPASS/3: could not be put back exactly -> not written */
#define PSS_E_S2CR        0x26u         /* S2CR readback is neither ours, nor the old value, nor FAULT -> rolled back */
#define PSS_E_SMR         0x27u         /* SMR readback != written (write ignored) -> rolled back */
#define PSS_E_FINAL       0x28u         /* after the SMR: S2CR is not ours, or the display entry / its SCTLR moved -> rolled back */
#define PSS_E_MOVED       0x29u         /* the table changed between read and write -> not written */
#define PSS_F_NOTRESTORED 0x100u        /* OR-ed into an error: rollback readback differs from the old values */

typedef struct {
    void   *ctx;
    pss_u32 (*rd)(void *ctx, pss_u32 off);
    void    (*wr)(void *ctx, pss_u32 off, pss_u32 v);   /* includes dsb */
} PSS_IO;

typedef struct {
    pss_u32 n, numcb, nums2cb, pg, numpage;
    pss_u32 disp_idx, disp_cb, sctlr;
    pss_u32 idx, smr_old, s2_old, s2_mid, smr_new, s2_new, smr_back, s2_back;
    pss_u32 nwr, res;
    pss_u32 smr[PSS_MAX], s2cr[PSS_MAX];
} PSS_REC;

/* the only results after which the driver goes on to SLPI/QMP */
static int pss_ok(pss_u32 r) { return r == PSS_CREATED || r == PSS_EXISTS; }

static int pss_match(pss_u32 smr, pss_u32 sid)
{
    return (smr & PSS_SMR_VALID) && (((smr ^ sid) & 0x7FFFu & ~((smr >> 16) & 0x7FFFu)) == 0);
}
static pss_u32 pss_cbpage(const PSS_REC *r, pss_u32 cb) { return (r->numpage + cb) << r->pg; }

static void pss_wr(const PSS_IO *io, PSS_REC *r, pss_u32 off, pss_u32 v) { r->nwr++; io->wr(io->ctx, off, v); }

/* Reverse order: SMR back to its old (invalid) value first, then S2CR. */
static pss_u32 pss_rollback(const PSS_IO *io, PSS_REC *r, pss_u32 err, int did_smr)
{
    if (did_smr) pss_wr(io, r, PSS_SMR(r->idx), r->smr_old);
    if (!(io->rd(io->ctx, PSS_SMR(r->idx)) & PSS_SMR_VALID)) pss_wr(io, r, PSS_S2CR(r->idx), r->s2_old);
    r->smr_back = io->rd(io->ctx, PSS_SMR(r->idx));
    r->s2_back  = io->rd(io->ctx, PSS_S2CR(r->idx));
    if (r->smr_back != r->smr_old || r->s2_back != r->s2_old) err |= PSS_F_NOTRESTORED;
    return r->res = err;
}

static pss_u32 pss_route(const PSS_IO *io, PSS_REC *r, pss_u32 sid)
{
    pss_u32 i, id0, id1, ndisp = 0, nsid = 0, sid_idx = PSS_NONE, want, v;

    for (i = 0; i < sizeof(*r); i++) ((volatile unsigned char *)r)[i] = 0;
    r->disp_idx = r->disp_cb = r->idx = PSS_NONE;
    id0 = io->rd(io->ctx, PSS_ID0);
    id1 = io->rd(io->ctx, PSS_ID1);
    r->n = id0 & 0xFFu;
    r->numcb = id1 & 0xFFu;
    r->nums2cb = (id1 >> 16) & 0xFFu;
    r->pg = (id1 & 0x80000000u) ? 16u : 12u;
    r->numpage = 1u << (((id1 >> 28) & 7u) + 1u);
    if (!(id0 & PSS_ID0_SMS) || r->n < 4u || r->n > PSS_MAX || r->numcb == 0 || r->numcb > PSS_MAX ||
        r->nums2cb >= r->numcb || r->numcb > r->numpage) return r->res = PSS_E_LAYOUT;

    for (i = 0; i < r->n; i++) { r->smr[i] = io->rd(io->ctx, PSS_SMR(i)); r->s2cr[i] = io->rd(io->ctx, PSS_S2CR(i)); }
    for (i = 0; i < r->n; i++) {
        if (pss_match(r->smr[i], PSS_SID_DISP)) {
            if (ndisp++ == 0) { r->disp_idx = i; if (PSS_S2_TYPE(r->s2cr[i]) == 0) r->disp_cb = r->s2cr[i] & 0xFFu; }
        }
        if (pss_match(r->smr[i], sid) && nsid++ == 0) sid_idx = i;
    }
    if (ndisp != 1 || r->disp_cb == PSS_NONE) return r->res = PSS_E_NODISP;
    if (r->disp_cb < r->nums2cb || r->disp_cb >= r->numcb ||
        pss_cbpage(r, r->disp_cb) + (1u << r->pg) > PSS_WINDOW) return r->res = PSS_E_DISPCB;
    r->sctlr = io->rd(io->ctx, pss_cbpage(r, r->disp_cb) + PSS_CB_SCTLR);
    if (r->sctlr & PSS_SCTLR_M) return r->res = PSS_E_DISPCB;          /* also all ones */
    want = r->disp_cb;                                                  /* TYPE TRANS = 0, CBNDX, nothing else */

    if (nsid == 1 && r->smr[sid_idx] == (PSS_SMR_VALID | sid) && r->s2cr[sid_idx] == want) { r->idx = sid_idx; return r->res = PSS_EXISTS; }
    if (nsid != 0) return r->res = PSS_E_OTHER;

    for (i = 0; i + 1u < r->n; i++) if (!(r->smr[i] & PSS_SMR_VALID)) break;   /* lowest free, never the last */
    if (i + 1u >= r->n) return r->res = PSS_E_NOFREE;
    if (PSS_S2_TYPE(r->s2cr[i]) & 1u) return r->res = PSS_E_OLDS2;
    r->idx = i; r->smr_old = r->smr[i]; r->s2_old = r->s2cr[i];

    /* fresh look right before the first write */
    if (io->rd(io->ctx, PSS_SMR(i)) != r->smr_old || io->rd(io->ctx, PSS_S2CR(i)) != r->s2_old ||
        io->rd(io->ctx, PSS_SMR(r->disp_idx)) != r->smr[r->disp_idx] || io->rd(io->ctx, PSS_S2CR(r->disp_idx)) != r->s2cr[r->disp_idx])
        return r->res = PSS_E_MOVED;

    /* 1. S2CR (the entry is unmatched while its SMR is invalid: nothing flows yet) */
    pss_wr(io, r, PSS_S2CR(i), want);
    r->s2_mid = io->rd(io->ctx, PSS_S2CR(i));
    /* pipasmmu put_s2cr: ours, the old value (a write that shows only with a valid SMR) or FAULT; anything else = stop */
    if (((r->s2_mid ^ want) & PSS_S2_MASK) && r->s2_mid != r->s2_old && PSS_S2_TYPE(r->s2_mid) != 2u)
        return pss_rollback(io, r, PSS_E_S2CR, 0);

    /* 2. SMR: exact SID, mask 0 */
    if (io->rd(io->ctx, PSS_SMR(i)) != r->smr_old) return pss_rollback(io, r, PSS_E_MOVED, 0);
    pss_wr(io, r, PSS_SMR(i), PSS_SMR_VALID | sid);
    r->smr_new = io->rd(io->ctx, PSS_SMR(i));
    r->s2_new  = io->rd(io->ctx, PSS_S2CR(i));
    if (r->smr_new != (PSS_SMR_VALID | sid)) return pss_rollback(io, r, PSS_E_SMR, 1);
    if ((r->s2_new ^ want) & PSS_S2_MASK) return pss_rollback(io, r, PSS_E_FINAL, 1);

    /* 3. the display entry and its bank are as they were */
    v = io->rd(io->ctx, pss_cbpage(r, r->disp_cb) + PSS_CB_SCTLR);
    if (io->rd(io->ctx, PSS_SMR(r->disp_idx)) != r->smr[r->disp_idx] || io->rd(io->ctx, PSS_S2CR(r->disp_idx)) != r->s2cr[r->disp_idx] ||
        v != r->sctlr) return pss_rollback(io, r, PSS_E_FINAL, 1);
    return r->res = PSS_CREATED;
}
