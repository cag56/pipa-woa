/* smmu_core.c -- see smmu_core.h. No globals, no WDK, no reads outside sm_rd_ok(), no writes outside sm_wr_ok(). */
#include "smmu_core.h"

#define DIFF_SCTLR    0x200u
#define DIFF_S2CR0    0x400u            /* << k */

static int smr_matches(sm_u32 smr, sm_u32 sid)
{
    return (smr & SM_SMR_VALID) && (((smr ^ sid) & 0xFFFFu & ~((smr >> 16) & 0x7FFFu)) == 0);
}
static sm_u32 cbpage(const struct sm_rec *r, sm_u32 cb) { return (r->numpage + cb) << r->pg; }
static int cbpage_ok(const struct sm_rec *r, sm_u32 cb)
{
    return cb < r->numcb && cbpage(r, cb) + (1u << r->pg) <= SM_WINDOW;
}

static void zero(struct sm_rec *r)
{
    sm_u32 i;
    for (i = 0; i < sizeof(*r); i++) ((volatile unsigned char *)r)[i] = 0;
    r->cb = r->wcb = r->disp_cb = r->disp_idx = r->free_first = r->free_idx = r->sctlr = SM_NOTREAD;
    r->sid_idx[0] = r->sid_idx[1] = r->e[0].idx = r->e[1].idx = SM_NOTREAD;
}

/* One valid SMR matches 0x820, it is TRANS, and its bank is a stage 1 bank with a page inside the window. */
static sm_u32 disp_place(const struct sm_rec *r)
{
    if (r->disp_cnt != 1 || r->disp_cb == SM_NOTREAD) return SM_W_NODISP;
    if (r->disp_cb < r->nums2cb || !cbpage_ok(r, r->disp_cb)) return SM_W_DISPCB;
    return SM_OK;
}
sm_u32 sm_disp_eval(const struct sm_rec *r)
{
    sm_u32 e = disp_place(r);
    if (e != SM_OK) return e;
    if (!r->sctlr_ok) return SM_NONE;
    return (r->sctlr & SM_SCTLR_M) ? SM_W_DISPCB : SM_OK;              /* 0xFFFFFFFF has M too */
}

/* The only read path: ID0, ID1, the two tables, and SCTLR of the display bank. */
int sm_rd_ok(const struct sm_rec *r, sm_u32 off)
{
    if (off == SM_ID0 || off == SM_ID1) return 1;
    if ((off & 3u) || !r->layout_ok) return 0;
    if (off >= SM_SMR(0) && off < SM_SMR(r->n)) return 1;
    if (off >= SM_S2CR(0) && off < SM_S2CR(r->n)) return 1;
    return disp_place(r) == SM_OK && off == cbpage(r, r->disp_cb) + SM_CB_SCTLR;
}
static sm_u32 rd(const struct sm_io *io, struct sm_rec *r, sm_u32 off)
{
    if (!sm_rd_ok(r, off)) { r->rblocked++; return SM_NOTREAD; }
    return io->rd(io->ctx, off);
}
/* Breadcrumb before an access. Once it failed, everything stops. */
static int crumb(const struct sm_io *io, struct sm_rec *r, sm_u32 step, sm_u32 off)
{
    if (!r->nocrumb && !io->step(io->ctx, step, off)) r->nocrumb = 1;
    return !r->nocrumb;
}

static int layout(const struct sm_io *io, struct sm_rec *r)
{
    if (!crumb(io, r, SM_ST_GR0, SM_ID0)) return 0;
    r->id0 = rd(io, r, SM_ID0);
    r->nid = 1;
    if (!crumb(io, r, SM_ST_GR0, SM_ID1)) return 0;
    r->id1 = rd(io, r, SM_ID1);
    r->nid = 2;
    r->n       = r->id0 & 0xFFu;
    r->numcb   = r->id1 & 0xFFu;
    r->nums2cb = (r->id1 >> 16) & 0xFFu;
    r->pg      = (r->id1 & 0x80000000u) ? 16u : 12u;
    r->numpage = 1u << (((r->id1 >> 28) & 7u) + 1u);
    return (r->id0 & SM_ID0_SMS) &&                /* all ones fails at n and numcb */
           r->n >= 4 && r->n <= SM_MAX_SMR &&
           r->numcb != 0 && r->numcb <= SM_MAX_CB && r->nums2cb < r->numcb && r->numcb <= r->numpage;
}

/* First entry from `from` with VALID = 0, whatever its S2CR is (as in UEFI r12), but never the last index. */
static sm_u32 next_free(const struct sm_rec *r, sm_u32 from)
{
    sm_u32 i;
    for (i = from; i + 1 < r->n; i++) if (!(r->smr[i] & SM_SMR_VALID)) return i;
    return SM_NOTREAD;
}

/* The CB of our SIDs is the bank of 0x820, M = 0. CFCFG = 1 is the firmware's own setting and must not be changed under the running
 * display; it matters only if a context fault comes up, and whether DMA above 4 GB faults depends on VA64, which is not read. */
static sm_u32 eval_display(struct sm_rec *r, sm_u32 users)
{
    r->note |= SM_N_DISPLAY | SM_N_UNKNOWN;
    if (users > 3) r->note |= SM_N_USERS;
    if (r->sctlr & SM_SCTLR_CFCFG) r->note |= SM_N_STALL;
    if (r->sctlr & ~(SM_SCTLR_PLAIN | SM_SCTLR_M)) r->note |= SM_N_ATTR;
    if (sm_disp_eval(r) != SM_OK) return SM_E_SCTLR;                   /* M = 1, or not read */
    return r->va_ok == 1 ? SM_OK : SM_E_VAUNK;
}

sm_u32 sm_eval(struct sm_rec *r)
{
    static const sm_u32 sid[2] = {SM_SID_RP, SM_SID_EP};
    sm_u32 i, k;

    r->note = 0;
    if (r->nocrumb) return r->eval = SM_E_CRUMB;
    if (!r->layout_ok) return r->eval = SM_E_LAYOUT;
    if (r->unstable || r->rblocked) return r->eval = SM_E_UNSTABLE;
    for (k = 0; k < 2; k++) {
        if (r->sid_cnt[k] == 0) return r->eval = SM_E_NOSMR;
        if (r->sid_cnt[k] > 1) return r->eval = SM_E_MULTI;
    }
    for (k = 0; k < 2; k++) {
        if (r->smr[r->sid_idx[k]] != SM_NEW_SMR(sid[k])) return r->eval = SM_E_WIDE;       /* exactly 0x80001C00 / 0x80001C01 */
        if (SM_S2_TYPE(r->s2cr[r->sid_idx[k]]) != 0) return r->eval = SM_E_TYPE;
    }
    if (((r->s2cr[r->sid_idx[0]] ^ r->s2cr[r->sid_idx[1]]) & 0xFFu) != 0) return r->eval = SM_E_TWOCB;
    if (r->cb != (r->s2cr[r->sid_idx[0]] & 0xFFu) || r->cb < r->nums2cb || !cbpage_ok(r, r->cb)) return r->eval = SM_E_CBRANGE;
    if ((r->s2cr[r->sid_idx[0]] | r->s2cr[r->sid_idx[1]]) & ~0xFFu) return r->eval = SM_E_S2EXTRA;
    if (r->disp_cnt != 1 || r->disp_cb != r->cb) return r->eval = SM_E_NOTDISP;
    for (i = 0, k = 0; i < r->n; i++)
        if ((r->smr[i] & SM_SMR_VALID) && SM_S2_TYPE(r->s2cr[i]) == 0 && (r->s2cr[i] & 0xFFu) == r->cb) k++;
    return r->eval = eval_display(r, k);
}

sm_u32 sm_read(const struct sm_io *io, struct sm_rec *r, sm_u32 va_ok)
{
    sm_u32 i, s;

    zero(r);
    r->va_ok = va_ok;
    r->layout_ok = layout(io, r) ? 1u : 0u;
    if (!r->layout_ok) return sm_eval(r);

    /* all SMRs under one breadcrumb: this device read all of them in S10 of every UEFI image, also right before the hang of r11 */
    if (!crumb(io, r, SM_ST_SMR, SM_SMR(0))) return sm_eval(r);
    for (i = 0; i < r->n; i++) r->smr[i] = rd(io, r, SM_SMR(i));
    r->nsmr = r->n;

    /* S2CR: one breadcrumb for every entry of a live stream and one for every run of invalid entries (names its first register) */
    for (i = 0; i < r->n; i++) {
        if (i == 0 || ((r->smr[i] | r->smr[i - 1]) & SM_SMR_VALID))
            if (!crumb(io, r, SM_ST_S2CR, SM_S2CR(i))) return sm_eval(r);
        r->s2cr[i] = rd(io, r, SM_S2CR(i));
        r->ns2 = i + 1;
    }

    for (i = 0; i < r->n; i++) {
        if (r->smr[i] == SM_NOTREAD || r->s2cr[i] == SM_NOTREAD) r->unstable++;     /* not a register value */
        if (!(r->smr[i] & SM_SMR_VALID)) {
            if (r->free_first == SM_NOTREAD) r->free_first = i;
            if (SM_S2_TYPE(r->s2cr[i]) != 2) r->skip_s2++;
            continue;
        }
        r->nvalid++;
        if (smr_matches(r->smr[i], SM_SID_RP)) { if (r->sid_cnt[0]++ == 0) r->sid_idx[0] = i; }
        if (smr_matches(r->smr[i], SM_SID_EP)) { if (r->sid_cnt[1]++ == 0) r->sid_idx[1] = i; }
        if (smr_matches(r->smr[i], SM_SID_DISP) && r->disp_cnt++ == 0) {
            r->disp_idx = i;
            if (SM_S2_TYPE(r->s2cr[i]) == 0) r->disp_cb = r->s2cr[i] & 0xFFu;
        }
    }
    r->free_idx = next_free(r, 0);
    for (i = 0; i < 2 && r->cb == SM_NOTREAD; i++) {                   /* the CB of our SIDs: 0x1C00 first, else 0x1C01 */
        if (r->sid_cnt[i] == 0) continue;
        s = r->s2cr[r->sid_idx[i]];
        if (SM_S2_TYPE(s) == 0) r->cb = s & 0xFFu;
    }

    if (!r->unstable && disp_place(r) == SM_OK) {
        s = cbpage(r, r->disp_cb) + SM_CB_SCTLR;
        if (!crumb(io, r, SM_ST_SCTLR, s)) return sm_eval(r);
        r->sctlr = rd(io, r, s);
        r->sctlr_ok = 1;
    }

    if (!crumb(io, r, SM_ST_TABLE2, SM_SMR(0))) return sm_eval(r);     /* the same registers once more; S2CR only of valid entries */
    for (i = 0; i < r->n; i++)
        if (rd(io, r, SM_SMR(i)) != r->smr[i] || ((r->smr[i] & SM_SMR_VALID) && rd(io, r, SM_S2CR(i)) != r->s2cr[i])) r->unstable++;
    (void)crumb(io, r, SM_ST_DONE, 0);
    return sm_eval(r);
}

/* The only write path: the two chosen SMR/S2CR pairs, nothing else; S2CR only TRANS -> display bank or its exact old value if that is TRANS or FAULT, never BYPASS;
 * an SMR only its new value or its old one (VALID = 0). No address of any context bank. */
int sm_wr_ok(const struct sm_rec *r, sm_u32 off, sm_u32 v)
{
    sm_u32 k;
    if (r->cbmode != SM_CB_DISPLAY) return 0;
    for (k = 0; k < 2; k++) {
        if (r->e[k].idx >= r->n - 1u) continue;
        if (off == SM_SMR(r->e[k].idx))
            return v == r->e[k].smr_old ? !(v & SM_SMR_VALID) : v == SM_NEW_SMR(r->e[k].sid);
        if (off == SM_S2CR(r->e[k].idx)) return v == r->wcb || (v == r->e[k].s2_old && !(SM_S2_TYPE(v) & 1u));
    }
    return 0;
}
static void wr(const struct sm_io *io, struct sm_rec *r, sm_u32 off, sm_u32 v)
{
    if (!io->wr || !sm_wr_ok(r, off, v)) { r->wblocked++; return; }
    r->nwrites++;
    io->wr(io->ctx, off, v);
}

/* Strict reverse order of the write: SMR invalid first (the stream is unmatched again), then its S2CR. The bank is not touched.
 * S2CR is written back only if the SMR is seen invalid, or is still ours and the old S2CR is FAULT (stops the stream). Otherwise the entry
 * belongs to somebody else by now, or our stream would go to the bank of an old TRANS value: left alone and reported. */
static void rollback(const struct sm_io *io, struct sm_rec *r)
{
    sm_u32 k, v;
    struct sm_sme *e;
    for (k = 2; k-- > 0;) {
        e = &r->e[k];
        if (!e->did) continue;                     /* never written by us */
        if (e->did & 1u) wr(io, r, SM_SMR(e->idx), e->smr_old);
        v = rd(io, r, SM_SMR(e->idx));
        if (!(v & SM_SMR_VALID) || ((e->did & 1u) && v == SM_NEW_SMR(e->sid) && SM_S2_TYPE(e->s2_old) == 2))
            wr(io, r, SM_S2CR(e->idx), e->s2_old);
        else r->notrestored |= 1u << k;
        e->smr_back = rd(io, r, SM_SMR(e->idx));
        e->s2_back  = rd(io, r, SM_S2CR(e->idx));
        if (e->smr_back != e->smr_old || e->s2_back != e->s2_old) r->notrestored |= 1u << k;
        if ((e->smr_back & SM_SMR_VALID) && SM_S2_TYPE(e->s2_back) != 2) r->cb_kept = 1;    /* still routed to the display bank */
    }
    r->rolled = 1;
}

/* All SMRs, S2CR of every valid entry and of the two chosen ones, and SCTLR are exactly what is expected at this point (the read pass plus
 * our own accepted writes). S2CR of a foreign invalid entry routes nothing: not looked at. Reads only. */
static sm_u32 world(const struct sm_io *io, struct sm_rec *r)
{
    sm_u32 i, ours;
    for (i = 0; i < r->n; i++) {
        ours = i == r->e[0].idx || i == r->e[1].idx;
        if (rd(io, r, SM_SMR(i)) != r->smr[i] || ((ours || (r->smr[i] & SM_SMR_VALID)) && rd(io, r, SM_S2CR(i)) != r->s2cr[i]))
            return !r->nwrites || ours ? SM_W_MOVED : SM_W_FOREIGN;
    }
    if (rd(io, r, cbpage(r, r->wcb) + SM_CB_SCTLR) != r->wsctlr) {
        r->wdiff |= DIFF_SCTLR;
        return r->nwrites ? SM_W_FINAL : SM_W_MOVED;
    }
    return SM_OK;
}

/* One register write with its checks, between crit(1) and crit(0). */
static sm_u32 put_s2cr(const struct sm_io *io, struct sm_rec *r, sm_u32 k)
{
    struct sm_sme *e = &r->e[k];
    sm_u32 res = world(io, r);
    if (res != SM_OK) return res;
    if (next_free(r, 0) != e->idx) return SM_W_MOVED;               /* the free index is worked out anew for every SID (over the table that world() just compared) */
    e->did |= 2u;
    wr(io, r, SM_S2CR(e->idx), r->wcb);            /* TYPE TRANS = 0, CBNDX */
    e->s2_mid = rd(io, r, SM_S2CR(e->idx));        /* ours, the old value (a write that shows up only with a valid SMR) or FAULT; nothing else */
    if (((e->s2_mid ^ r->wcb) & SM_S2_MASK) && e->s2_mid != e->s2_old && SM_S2_TYPE(e->s2_mid) != 2) return SM_W_S2TYPE;
    r->s2cr[e->idx] = e->s2_mid;
    return SM_OK;
}
static sm_u32 put_smr(const struct sm_io *io, struct sm_rec *r, sm_u32 k)
{
    struct sm_sme *e = &r->e[k];
    sm_u32 res = world(io, r);
    if (res != SM_OK) return res;
    e->did |= 1u;
    wr(io, r, SM_SMR(e->idx), SM_NEW_SMR(e->sid));
    e->smr_new = rd(io, r, SM_SMR(e->idx));
    e->s2_new  = rd(io, r, SM_S2CR(e->idx));
    if (e->smr_new != SM_NEW_SMR(e->sid)) return SM_W_SMR;
    if ((e->s2_new ^ r->wcb) & SM_S2_MASK) return SM_W_S2CR;
    if (e->s2_new != r->wcb) r->wdiff |= DIFF_S2CR0 << k;
    r->smr[e->idx]  = e->smr_new;
    r->s2cr[e->idx] = e->s2_new;
    return world(io, r);                           /* everything once more, also after the last write */
}
/* Breadcrumb at PASSIVE_LEVEL, then one write at DISPATCH_LEVEL; a failure is rolled back before the level is lowered. */
static sm_u32 put(const struct sm_io *io, struct sm_rec *r, sm_u32 k, int smr)
{
    sm_u32 res = SM_W_CRUMB, ok = (sm_u32)crumb(io, r, SM_ST_WRITE, smr ? SM_SMR(r->e[k].idx) : SM_S2CR(r->e[k].idx));
    io->crit(io->ctx, 1);
    if (ok) res = smr ? put_smr(io, r, k) : put_s2cr(io, r, k);
    if (r->wblocked || r->rblocked) res = SM_W_BLOCKED;
    if (res != SM_OK && (r->e[0].did || r->e[1].did)) rollback(io, r);
    io->crit(io->ctx, 0);
    return res;
}

int sm_not_tried(const struct sm_rec *r)
{
    return r->cbmode == SM_CB_DISPLAY && !r->nwrites && !r->wblocked && (r->wres == SM_W_NODISP || r->wres == SM_W_DISPCB);
}

sm_u32 sm_write(const struct sm_io *io, struct sm_rec *r, sm_u32 cbmode)
{
    static const sm_u32 sid[2] = {SM_SID_RP, SM_SID_EP};
    sm_u32 i, k, v, from = 0;

    r->cbmode = cbmode;
    if (cbmode != SM_CB_DISPLAY) return r->wres = SM_W_MODE;
    if (r->nocrumb) return r->wres = SM_W_CRUMB;
    if (!r->layout_ok) return r->wres = SM_E_LAYOUT;
    if (r->unstable || r->rblocked) return r->wres = SM_E_UNSTABLE;
    for (k = 0; k < 2; k++) if (r->sid_cnt[k] && SM_S2_TYPE(r->s2cr[r->sid_idx[k]]) == 2) return r->wres = SM_W_COVFAULT;
    if (r->sid_cnt[0] && r->sid_cnt[1]) return r->wres = SM_W_EXISTS;
    /* one SID is there: the other is added only if that one is exactly our form on the display bank, else the pair could never be good */
    for (k = 0; k < 2; k++)
        if (r->sid_cnt[k] && (r->sid_cnt[k] != 1 || r->smr[r->sid_idx[k]] != SM_NEW_SMR(sid[k]) || r->s2cr[r->sid_idx[k]] != r->disp_cb))
            return r->wres = SM_W_EXISTS;
    if (!crumb(io, r, SM_ST_SELECT, SM_SMR(0))) return r->wres = SM_W_CRUMB;
    for (i = 0; i < r->n; i++) {                           /* fresh: a match that appeared since the read */
        v = rd(io, r, SM_SMR(i));
        if (v != r->smr[i] && (smr_matches(v, SM_SID_RP) || smr_matches(v, SM_SID_EP))) return r->wres = SM_W_EXISTS;
    }
    for (k = 0; k < 2; k++) {                              /* lowest free indices, 0x1C00 gets the lower one */
        if (r->sid_cnt[k]) continue;
        i = next_free(r, from);
        if (i == SM_NOTREAD) return r->wres = SM_W_NOFREE;
        if (SM_S2_TYPE(r->s2cr[i]) & 1u) return r->wres = SM_W_OLDS2;      /* BYPASS or 3 is never written, so it could not be put back */
        r->e[k].idx = i;
        r->e[k].sid = sid[k];
        r->e[k].smr_old = r->smr[i];
        r->e[k].s2_old  = r->s2cr[i];
        from = i + 1;
    }
    v = disp_place(r);
    if (v != SM_OK) return r->wres = v;
    r->sctlr = rd(io, r, cbpage(r, r->disp_cb) + SM_CB_SCTLR);         /* fresh value, not the one of the read pass */
    r->sctlr_ok = 1;
    v = sm_disp_eval(r);
    if (v != SM_OK) return r->wres = v;
    r->wcb = r->disp_cb;
    r->wsctlr = r->sctlr;

    for (k = 0, v = SM_OK; k < 2 && v == SM_OK; k++) {
        if (r->e[k].idx == SM_NOTREAD) continue;
        v = put(io, r, k, 0);                              /* S2CR, dsb */
        if (v == SM_OK) v = put(io, r, k, 1);              /* SMR, dsb, readback of both */
    }
    r->wres = v;
    (void)crumb(io, r, SM_ST_DONE, 0);
    return r->wres;
}

static int has(const unsigned short *s, sm_u32 n, const char *what, int at_start)
{
    sm_u32 i, k;
    for (i = 0; i < n; i++) {
        for (k = 0; what[k] && i + k < n; k++) {
            unsigned short ch = s[i + k];
            if (ch >= 'A' && ch <= 'Z') ch = (unsigned short)(ch + 32);
            if (ch != (unsigned short)what[k]) break;
        }
        if (!what[k]) return 1;
        if (at_start) break;
    }
    return 0;
}
int sm_svc_class(const unsigned short *name, sm_u32 n)
{
    if (n == 8 && has(name, n, "pipasmmu", 1)) return SM_SVC_NONE;
    if (has(name, n, "smmu", 0) || (n == 7 && has(name, n, "pipapwr", 1))) return SM_SVC_SMMU;
    return has(name, n, "qcwlan", 1) ? SM_SVC_WLAN : SM_SVC_NONE;
}
int sm_wlan_start_ok(int have_start, sm_u32 start) { return have_start && start == 4u; }

const char *sm_name(sm_u32 c)
{
    switch (c) {
    case SM_OK:         return "OK";
    case SM_E_LAYOUT:   return "LAYOUT";
    case SM_E_NOSMR:    return "NO_SMR";
    case SM_E_MULTI:    return "MULTIPLE_SMR";
    case SM_E_WIDE:     return "WIDE_SMR";
    case SM_E_TYPE:     return "S2CR_NOT_TRANS";
    case SM_E_TWOCB:    return "TWO_CB";
    case SM_E_CBRANGE:  return "CB_RANGE";
    case SM_E_SCTLR:    return "DISPLAY_CB_M";
    case SM_E_UNSTABLE: return "UNSTABLE";
    case SM_E_S2EXTRA:  return "S2CR_EXTRA_BITS";
    case SM_E_VAUNK:    return "VA64_UNKNOWN";
    case SM_E_CRUMB:    return "BREADCRUMB";
    case SM_E_NOTDISP:  return "NOT_DISPLAY_CB";
    case SM_W_EXISTS:   return "EXISTS";
    case SM_W_NOFREE:   return "NO_FREE_SMR";
    case SM_W_MOVED:    return "MOVED";
    case SM_W_SMR:      return "SMR_READBACK";
    case SM_W_S2TYPE:   return "S2CR_NOT_FAULT";
    case SM_W_S2CR:     return "S2CR_READBACK";
    case SM_W_FINAL:    return "FINAL_READBACK";
    case SM_W_BLOCKED:  return "ACCESS_BLOCKED";
    case SM_W_FOREIGN:  return "FOREIGN_CHANGED";
    case SM_W_NODISP:   return "NO_DISPLAY_SMR";
    case SM_W_DISPCB:   return "DISPLAY_CB_STATE";
    case SM_W_MODE:     return "CBMODE";
    case SM_W_CRUMB:    return "BREADCRUMB_WRITE";
    case SM_W_COVFAULT: return "COVERED_BY_FAULT";
    case SM_W_OLDS2:    return "OLD_S2CR_TYPE";
    default:            return "NONE";
    }
}
