/* bdf_core.c -- see bdf_core.h. No globals, no WDK, no writes outside bdf_wr_ok(). */
#include "bdf_core.h"

static const sm_u32 gcc_off[BDF_NGCC] = {BDF_GCC_GDSCR, BDF_GCC_BCR, BDF_GCC_VOTE, 0x6B024u, 0x6B028u, 0x6B014u, 0x6B01Cu};
static const unsigned char vote_bit[BDF_NGCC] = {0, 0, 0, 2, 3, 0, 1};

static sm_u32 wanted(sm_u32 i) { return i == BDF_EP_IDX ? BDF_EP_VAL : 0u; }

sm_u32 bdf_clocks(const struct bdf_io *io, struct bdf_rec *r)
{
    sm_u32 i;
    for (i = 0; i < BDF_NGCC; i++) r->gcc[i] = io->gcc(io->ctx, gcc_off[i]);
    if (!(r->gcc[0] & 0x80000000u) || (r->gcc[0] & 1u) || (r->gcc[1] & 1u)) return BD_E_GDSC;    /* all ones has bit 0 too */
    if (r->gcc[2] == SM_NOTREAD) return BD_E_CLK;
    for (i = 3; i < BDF_NGCC; i++) {
        if (r->gcc[i] & BDF_CLK_OFF) return BD_E_CLK;                  /* no exception for HW_CTL (bit 1) or the FSM state */
        if (!(r->gcc[i] & 1u) && !((r->gcc[2] >> vote_bit[i]) & 1u)) return BD_E_CLK;    /* running by chance: can stop at any moment */
    }
    return SM_OK;
}
/* For a write a hardware gated bus clock is not good enough, even if it runs right now. Uses the last bdf_clocks() values. */
static int hwctl(const struct bdf_rec *r) { return ((r->gcc[3] | r->gcc[5]) & BDF_HW_CTL) != 0; }     /* CFG_AHB, SLV_AXI */

/* Clocks, then one read of PARF_LTSSM: the link cannot be seen without the controller. */
static sm_u32 alive(const struct bdf_io *io, struct bdf_rec *r)
{
    sm_u32 e = bdf_clocks(io, r);
    if (e != SM_OK) return e;
    r->ltssm = io->rd(io->ctx, BDF_LTSSM);
    return (r->ltssm & BDF_LTSSM_MASK) == BDF_LTSSM_L0 && r->ltssm != SM_NOTREAD ? SM_OK : BD_E_LINK;
}

sm_u32 bdf_read(const struct bdf_io *io, struct bdf_rec *r)
{
    sm_u32 i, other = 0;
    for (i = 0; i < sizeof(*r); i++) ((volatile unsigned char *)r)[i] = 0;
    r->bad_idx = SM_NOTREAD;
    io->step(io->ctx, BD_ST_GCC);
    if ((r->verdict = bdf_clocks(io, r)) != SM_OK) return r->verdict;
    io->step(io->ctx, BD_ST_LTSSM);                                    /* takes time: the clocks are looked at again */
    if ((r->verdict = alive(io, r)) != SM_OK) return r->verdict;
    io->step(io->ctx, BD_ST_TABLE);
    if ((r->verdict = alive(io, r)) != SM_OK) return r->verdict;
    r->cfg = io->rd(io->ctx, BDF_CFG);
    if (r->cfg == SM_NOTREAD) return r->verdict = BD_E_ONES;
    for (i = 0; i < BDF_N; i++) {
        r->tab[i] = io->rd(io->ctx, BDF_TABLE(i));
        if (r->tab[i] == SM_NOTREAD) return r->verdict = BD_E_ONES;
        if (r->tab[i]) r->nonzero++;
        if (r->tab[i] != wanted(i)) other++;
    }
    r->dumped = 1;
    if (r->cfg & BDF_CFG_BYPASS) return r->verdict = BD_E_BYPASS;
    if (!other) return r->verdict = SM_OK;
    return r->verdict = r->nonzero ? BD_V_OTHER : BD_V_ZERO;
}

/* Only the 256 entries; only 0, the wanted value or the saved old value of that entry. Never CFG. */
int bdf_wr_ok(const struct bdf_rec *r, sm_u32 off, sm_u32 v)
{
    sm_u32 i;
    if (!r->dumped || (off & 3u) || off < BDF_TABLE(0) || off > BDF_TABLE(BDF_N - 1u)) return 0;
    i = (off - BDF_TABLE(0)) / 4u;
    return v == 0 || v == wanted(i) || v == r->tab[i];
}
static void wr(const struct bdf_io *io, struct bdf_rec *r, sm_u32 off, sm_u32 v)
{
    if (!io->wr || !bdf_wr_ok(r, off, v)) { r->wblocked++; return; }
    r->nwrites++;
    io->wr(io->ctx, off, v);
}

static void rollback(const struct bdf_io *io, struct bdf_rec *r)
{
    sm_u32 i;
    r->rolled = 1;
    if (bdf_clocks(io, r) != SM_OK) { r->notrestored = BDF_N + 1u; return; }       /* PARF must not be touched now */
    for (i = 0; i < BDF_N; i++) wr(io, r, BDF_TABLE(i), r->tab[i]);
    if (bdf_clocks(io, r) != SM_OK) { r->notrestored = BDF_N + 1u; return; }
    for (i = 0; i < BDF_N; i++) if (io->rd(io->ctx, BDF_TABLE(i)) != r->tab[i]) r->notrestored++;
}

/* Between crit(1) and crit(0). */
static sm_u32 apply(const struct bdf_io *io, struct bdf_rec *r)
{
    sm_u32 i, v, e = alive(io, r), res = SM_OK;
    if (e != SM_OK) return e;
    if (hwctl(r)) return BD_E_HWCTL;                                   /* fresh values */
    if (io->rd(io->ctx, BDF_CFG) != r->cfg) return BD_W_MOVED;
    for (i = 0; i < BDF_N; i++) if (io->rd(io->ctx, BDF_TABLE(i)) != r->tab[i]) return BD_W_MOVED;

    for (i = 0; i < BDF_N; i++) wr(io, r, BDF_TABLE(i), 0);            /* Linux order: everything 0, then the entry */
    wr(io, r, BDF_TABLE(BDF_EP_IDX), BDF_EP_VAL);                      /* io->wr ends with a barrier */

    if (bdf_clocks(io, r) != SM_OK) res = BD_W_FAIL;
    else {
        for (i = 0; i < BDF_N; i++) {
            v = r->back[i] = io->rd(io->ctx, BDF_TABLE(i));
            if (v != wanted(i)) { if (res == SM_OK) r->bad_idx = i; res = BD_W_FAIL; }
        }
        r->backed = 1;
        if (io->rd(io->ctx, BDF_CFG) != r->cfg) res = BD_W_FAIL;
    }
    if (r->wblocked) res = BD_W_BLOCKED;
    if (res != SM_OK) {
        rollback(io, r);
        if (r->notrestored) res = BD_W_NOTRESTORED;
    }
    return res;
}

sm_u32 bdf_write(const struct bdf_io *io, struct bdf_rec *r)
{
    if (r->verdict != BD_V_ZERO && r->verdict != BD_V_OTHER) return r->wres = r->verdict;      /* SM_OK: nothing to do; else: refused */
    if (hwctl(r)) return r->wres = BD_E_HWCTL;
    if (!io->save(io->ctx)) return r->wres = BD_E_NOSAVE;              /* no evidence on the disk: no write */
    io->step(io->ctx, BD_ST_WRITE);
    io->crit(io->ctx, 1);
    r->wres = apply(io, r);
    io->crit(io->ctx, 0);
    io->step(io->ctx, SM_ST_DONE);
    return r->wres;
}
int bdf_not_tried(const struct bdf_rec *r) { return !r->nwrites && !r->wblocked; }

const char *bdf_name(sm_u32 c)
{
    switch (c) {
    case SM_OK:            return "BDF_OK";
    case BD_E_GDSC:        return "GDSC_OR_RESET";
    case BD_E_CLK:         return "CLOCK_OFF";
    case BD_E_LINK:        return "LINK_NOT_L0";
    case BD_E_ONES:        return "ALL_ONES";
    case BD_E_BYPASS:      return "CFG_BYPASS_SET";
    case BD_V_ZERO:        return "BDF_ZERO";
    case BD_V_OTHER:       return "BDF_OTHER";
    case BD_W_MOVED:       return "BDF_MOVED";
    case BD_W_FAIL:        return "BDF_READBACK";
    case BD_W_NOTRESTORED: return "BDF_NOT_RESTORED";
    case BD_W_BLOCKED:     return "BDF_WRITE_BLOCKED";
    case BD_E_NOSAVE:      return "BDF_OLD_NOT_SAVED";
    case BD_E_HWCTL:       return "CLOCK_HW_CTL";
    default:               return "NONE";
    }
}
