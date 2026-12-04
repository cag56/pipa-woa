/*
 * gpuprobe_core.c -- pipagpuprobe 1a: levels P1..P6, gates, write whitelist, rollback and "before = after".
 * Plain C11, no WDK and no libc calls: every hardware access, delay and log line goes through struct gp_io.
 *
 * Order of one run (probe plan 1a; stop conditions 1-9, rollback 1-7):
 *   validate mask -> windows mapped? -> P1 GCC -> cfg_ahb (bit 2) -> P2 GPUCC -> P3 CX/ahb/SMMU vote -> P4 SMMU GR0
 *   -> P5 cmd-db -> P6 GMU clocks -> P6 GMU/RSCC reads -> rollback (reverse order) -> compare -> verdict.
 * Safety rules kept here:
 *   - GPUCC is read only with gcc_gpu_cfg_ahb enabled; the rollback reads GPUCC "after" BEFORE it restores cfg_ahb.
 *   - SMMU only with CX on and the SMMU vote clock running; GMU/RSCC only with gds_hw_ctrl bit 31 = 1, cx_gmu and
 *     gpu_cc_ahb running (review Z1; gpu_cc_ahb is an extra condition from UniXNU gpb_gmu_regs_readable).
 *   - every write goes through gp_write_checked (whitelist: window+offset, bits that may change, mask bit).
 *   - every access is preceded by io->intent (registry Intent + flush, file "WILL ..." + flush in the wrapper).
 *   - the rollback undoes only bits this run changed (orig captured at the first write of each register).
 */
#include "gpuprobe_core.h"
#if defined(_MSC_VER) && !defined(__clang__)
#include <string.h>
#define __builtin_memset memset   /* GpuPowerBoard.h gpb_run (unused here) */
#endif
#include "GpuPowerBoard.h"

/* Compile-time checks (C89-style, also for MSVC C). */
typedef char gp_chk_gmu_window[(GPB_GMU_BASE + 0x26000ULL == GPB_GPUCC_BASE) ? 1 : -1];
typedef char gp_chk_rcg_clear[(GPB_RCG_CFG_CLEAR == 0x10371Fu) ? 1 : -1];
typedef char gp_chk_gmu_far[(GPB_GMU_AHB_FENCE_STATUS + 4u <= 0x26000u) ? 1 : -1];

const struct gp_window gp_windows[GP_WINDOWS] = {
    {(uint32_t)GPB_GCC_GPU_PAGE, 0x1000u, 0, "gcc-gpu"},
    {(uint32_t)GPB_GCC_VOTE_PAGE, 0x1000u, 0, "gcc-vote"},
    {(uint32_t)GPB_GPUCC_BASE, (uint32_t)GPB_GPUCC_SIZE, 0, "gpucc"},
    {(uint32_t)GPB_SMMU_BASE, (uint32_t)GPB_SMMU_GR0_SIZE, 0, "smmu-gr0"},
    {(uint32_t)GPB_GMU_BASE, 0x26000u, 0, "gmu"},
    {(uint32_t)GPB_RSCC_BASE, 0x1000u, 0, "rscc"},
    {(uint32_t)GPB_CMD_DB_BASE, GPB_CMD_DB_BYTES, 1, "cmd-db"},
};

const struct gp_wl gp_whitelist[GP_TRACKED] = {
    {GP_W_GCC, GPB_GCC_GPU_CFG_AHB, GPB_CBCR_ENABLE, GP_B_CFGAHB, "CfgAhb", GPB_CBCR_CLK_OFF},      /* hwcg */
    {GP_W_GCC, GPB_GCC_GPU_MEMNOC_GFX, GPB_CBCR_ENABLE, GP_B_CX | GP_B_GMUCLK, "Memnoc", GPB_CBCR_CLK_OFF},    /* voted */
    {GP_W_GCC, GPB_GCC_DDRSS_GPU_AXI, GPB_CBCR_ENABLE, GP_B_GMUCLK, "Axi", GPB_CBCR_CLK_OFF},         /* voted */
    {GP_W_VOTE, GPB_GCC_PLL_VOTE, GPB_GPLL0_VOTES, GP_B_GMUCLK, "PllVote", 0},
    {GP_W_GPUCC, GPB_CC_CX_GDSCR, GPB_GDSC_SW_COLLAPSE, GP_B_CX, "CxGdscr", 0},
    {GP_W_GPUCC, GPB_CC_AHB_CLK, GPB_CBCR_ENABLE, GP_B_CX | GP_B_GMUCLK, "CcAhb", GPB_CBCR_CLK_OFF},   /* HALT_DELAY */
    {GP_W_GPUCC, GPB_CC_SMMU_VOTE_CLK, GPB_CBCR_ENABLE, GP_B_CX, "SmmuVote", GPB_CBCR_CLK_OFF}, /* voted */
    {GP_W_GPUCC, GPB_CC_GMU_RCGR, GPB_RCG_UPDATE | GPB_RCG_ROOT_EN, GP_B_GMUCLK, "RcgCmd", 0},
    {GP_W_GPUCC, GPB_CC_GMU_RCGR + 4, GPB_RCG_CFG_CLEAR, GP_B_GMUCLK, "RcgCfg", 0},
    {GP_W_GPUCC, GPB_CC_CX_GMU_CLK, GPB_CX_GMU_WAKE_SLEEP | GPB_CBCR_ENABLE, GP_B_GMUCLK, "CxGmu", 0},
    {GP_W_GPUCC, GPB_CC_CXO_CLK, GPB_CBCR_ENABLE, GP_B_GMUCLK, "Cxo", 0},
    {GP_W_GCC, GPB_GCC_GPU_SNOC_DVM_GFX, GPB_CBCR_ENABLE, GP_B_CX, "SnocDvm", 0},
};

/* Rollback before/after values: "Rb0_<name>" / "Rb1_<name>", same order as gp_whitelist. */
static const char *const rb0_names[GP_TRACKED] = {"Rb0_CfgAhb", "Rb0_Memnoc", "Rb0_Axi", "Rb0_PllVote", "Rb0_CxGdscr",
    "Rb0_CcAhb", "Rb0_SmmuVote", "Rb0_RcgCmd", "Rb0_RcgCfg", "Rb0_CxGmu", "Rb0_Cxo", "Rb0_SnocDvm"};
static const char *const rb1_names[GP_TRACKED] = {"Rb1_CfgAhb", "Rb1_Memnoc", "Rb1_Axi", "Rb1_PllVote", "Rb1_CxGdscr",
    "Rb1_CcAhb", "Rb1_SmmuVote", "Rb1_RcgCmd", "Rb1_RcgCfg", "Rb1_CxGmu", "Rb1_Cxo", "Rb1_SnocDvm"};
static const char *const smr_names[6] = {"L4_Smr0", "L4_Smr1", "L4_Smr2", "L4_Smr3", "L4_Smr4", "L4_Smr5"};
static const char *const s2cr_names[6] = {"L4_S2cr0", "L4_S2cr1", "L4_S2cr2", "L4_S2cr3", "L4_S2cr4", "L4_S2cr5"};

const char *const gp_value_names[] = {
    "RunMaskSeen", "Need", "Have", "Step", "Stop", "Code", "Verdict", "NoSmmu", "Writes", "WrRefused", "WrRefAddr", "BadAddr",
    "IoAddr", "Rb", "RbCxUs", "RbCxTo", "RbCxOn", "RbFloat", "RbDiffN", "RbDiffAddr", "RbDiffXor", "RbHwCtrl0", "RbHwCtrl1",
    "L1_CfgAhb", "L1_Memnoc", "L1_SnocDvm", "L1_Misc", "L1_DdrssAxi", "L1_PllVote", "L1_AhbOn", "L1_CfgAhbAfter",
    "L2_CxGdscr", "L2_GxGdscr", "L2_GxPollCfg", "L2_CcAhb", "L2_SmmuVote", "L2_CxGmu", "L2_CxHwCtrl", "L2_GmuRcgCmd", "L2_GmuRcgCfg",
    "L2_Cxo", "L2_CxoAon", "L2_Pll1Mode", "L2_Cold", "L2_GxOn",
    "L3_CxUs", "L3_CxHwCtrl", "L3_CxGdscr", "L3_DvmUs", "L3_Memnoc", "L3_SnocDvm", "L3_SmmuUs", "L3_CcAhb", "L3_SmmuVote", "L3_Done",
    "L4_Skip", "L4_Gate", "L4_Scr0", "L4_Id0", "L4_Id1", "L4_Id2", "L4_Gfsr", "L4_NumSmr", "L4_SmrValid", "L4_SmrFirst",
    "L4_Smr0", "L4_Smr1", "L4_Smr2", "L4_Smr3", "L4_Smr4", "L4_Smr5",
    "L4_S2cr0", "L4_S2cr1", "L4_S2cr2", "L4_S2cr3", "L4_S2cr4", "L4_S2cr5",
    "L5_Version", "L5_Magic", "L5_Sh0", "L5_Mc0", "L5_Acv", "L5_Cn0", "L5_GfxN", "L5_MxN", "L5_CxN",
    "L5_GfxTop", "L5_MxTop", "L5_CxTop", "L5_Mismatch",
    "L6_WStep", "L6_RcgUs", "L6_BranchUs", "L6_Vote", "L6_GmuRcgCmd", "L6_GmuRcgCfg", "L6_CxGmu", "L6_CcAhb", "L6_Cxo",
    "L6_Axi", "L6_Memnoc", "L6_Pll1Mode", "L6_Gate", "L6_Sysreset", "L6_FwInit", "L6_GxStatus", "L6_HfiStatus",
    "L6_General7", "L6_AoIrq", "L6_Fence", "L6_RsccBusy", "L6_RsccStatus", "L6_Alive",
    "Rb0_CfgAhb", "Rb0_Memnoc", "Rb0_Axi", "Rb0_PllVote", "Rb0_CxGdscr", "Rb0_CcAhb", "Rb0_SmmuVote", "Rb0_RcgCmd",
    "Rb0_RcgCfg", "Rb0_CxGmu", "Rb0_Cxo", "Rb0_SnocDvm",
    "Rb1_CfgAhb", "Rb1_Memnoc", "Rb1_Axi", "Rb1_PllVote", "Rb1_CxGdscr", "Rb1_CcAhb", "Rb1_SmmuVote", "Rb1_RcgCmd",
    "Rb1_RcgCfg", "Rb1_CxGmu", "Rb1_Cxo", "Rb1_SnocDvm",
    0
};

/* ---- text ---- */
struct gp_buf {char s[128]; unsigned n;};
static void bs(struct gp_buf *b, const char *t) {while (*t && b->n + 1 < sizeof b->s) b->s[b->n++] = *t++; b->s[b->n] = 0;}
static void bx(struct gp_buf *b, uint32_t v)
{
    static const char hex[] = "0123456789ABCDEF";
    char t[11];
    t[0] = '0'; t[1] = 'x';
    for (int i = 0; i < 8; ++i) t[2 + i] = hex[(v >> (28 - 4 * i)) & 0xF];
    t[10] = 0;
    bs(b, t);
}
static void bu(struct gp_buf *b, uint32_t v)
{
    char t[11]; int i = 10;
    t[i] = 0;
    do {t[--i] = (char)('0' + v % 10); v /= 10;} while (v && i > 0);
    bs(b, t + i);
}
static void binit(struct gp_buf *b) {b->n = 0; b->s[0] = 0;}

/* ---- context helpers ---- */
static uint32_t pa(unsigned w, uint32_t off) {return gp_windows[w].base + off;}
static void put(struct gp_ctx *c, const char *n, uint32_t v) {if (c->io->put) c->io->put(c->io->ctx, n, v);}
static void note(struct gp_ctx *c, struct gp_buf *b) {if (c->io->note) c->io->note(c->io->ctx, b->s);}
static void intent(struct gp_ctx *c, struct gp_buf *b, uint32_t a) {if (c->io->intent) c->io->intent(c->io->ctx, b->s, a);}
static void delay(struct gp_ctx *c, unsigned us) {if (c->io->delay_us && us) c->io->delay_us(c->io->ctx, us);}

static void set_step(struct gp_ctx *c, unsigned s, const char *what)
{
    struct gp_buf b; binit(&b);
    c->r->step = s;
    put(c, "Step", s);
    bs(&b, "STEP "); bx(&b, s); bs(&b, " "); bs(&b, what);
    note(c, &b);
}
static void stop(struct gp_ctx *c, unsigned code, int halt)
{
    struct gp_buf b; binit(&b);
    if (!c->r->stop) {
        c->r->stop = code;
        put(c, "Stop", code);
        bs(&b, "STOP "); bx(&b, code); bs(&b, halt ? " halt" : " writes-skipped");
        note(c, &b);
    }
    if (halt) c->r->halted = 1;
}
static void fail(struct gp_ctx *c, unsigned code)
{
    struct gp_buf b; binit(&b);
    if (!c->r->fail) c->r->fail = code;
    bs(&b, "FAIL "); bx(&b, code);
    note(c, &b);
    if (!c->in_rollback) c->r->halted = 1;
}
static int badval(uint32_t v) {return v == 0xFFFFFFFFu || (v >> 16) == 0xDEADu;}
static int window_ok(const struct gp_ctx *c, unsigned w, uint32_t off)
{
    return w < GP_WINDOWS && ((c->r->have >> w) & 1u) && !(off & 3u) && off <= gp_windows[w].bytes - 4u;
}

/* Raw read, no intent (poll loops log one intent for the whole loop). */
static int raw_rd(struct gp_ctx *c, unsigned w, uint32_t off, uint32_t *v)
{
    *v = 0;
    if (!window_ok(c, w, off) || c->io->read32(c->io->ctx, w, off, v)) {
        *v = 0;
        c->r->io_error = 1;
        put(c, "IoAddr", w < GP_WINDOWS ? pa(w, off) : off);
        fail(c, c->in_rollback ? GP_F_RB_IO : GP_F_IO);          /* same rule as the write path */
        return -1;
    }
    return 0;
}
/* Logged read. checked != 0: 0xFFFFFFFF / 0xDEADxxxx is stop condition 9, in every window (GCC and the vote page too, review 2 N2).
 * Only the rollback reads unchecked: it judges the value itself. */
static int rd_(struct gp_ctx *c, unsigned w, uint32_t off, uint32_t *v, const char *name, int checked)
{
    struct gp_buf b; binit(&b);
    bs(&b, "WILL read "); bx(&b, pa(w, off));
    intent(c, &b, pa(w, off));
    if (raw_rd(c, w, off, v)) return -1;
    binit(&b); bs(&b, "VAL "); bx(&b, pa(w, off)); bs(&b, " "); bx(&b, *v);
    if (name) {bs(&b, " "); bs(&b, name);}
    note(c, &b);
    if (name) put(c, name, *v);
    if (checked && badval(*v)) {
        put(c, "BadAddr", pa(w, off));
        stop(c, GP_S_BADVAL, 1);
        return -1;
    }
    return 0;
}
static int rd(struct gp_ctx *c, unsigned w, uint32_t off, uint32_t *v, const char *name)
{return rd_(c, w, off, v, name, 1);}

/* Poll (v & mask) == want every step_us up to max_us. 0 match, 1 timeout, -1 I/O or bad value. */
static int poll(struct gp_ctx *c, unsigned w, uint32_t off, uint32_t mask, uint32_t want, unsigned max_us, unsigned step_us,
                uint32_t *last, unsigned *waited)
{
    struct gp_buf b; binit(&b);
    uint32_t v = 0;
    *waited = 0;
    bs(&b, "WILL poll "); bx(&b, pa(w, off)); bs(&b, " mask "); bx(&b, mask); bs(&b, " want "); bx(&b, want);
    bs(&b, " max "); bu(&b, max_us); bs(&b, "us");
    intent(c, &b, pa(w, off));
    for (;;) {
        if (raw_rd(c, w, off, &v)) {*last = 0; return -1;}
        if (badval(v)) {
            *last = v; put(c, "BadAddr", pa(w, off)); stop(c, GP_S_BADVAL, 1); return -1;
        }
        if ((v & mask) == want) break;
        if (*waited >= max_us) {
            *last = v;
            binit(&b); bs(&b, "POLL-TIMEOUT "); bx(&b, pa(w, off)); bs(&b, " "); bx(&b, v); note(c, &b);
            return 1;
        }
        delay(c, step_us);
        *waited += step_us;
    }
    *last = v;
    binit(&b); bs(&b, "POLL-OK "); bx(&b, pa(w, off)); bs(&b, " "); bx(&b, v); bs(&b, " after "); bu(&b, *waited);
    bs(&b, "us"); note(c, &b);
    return 0;
}

void gp_ctx_init(struct gp_ctx *c, const struct gp_io *io, unsigned mask, unsigned have, struct gp_result *r)
{
    unsigned char *p = (unsigned char *)r;
    for (size_t i = 0; i < sizeof *r; ++i) p[i] = 0;
    p = (unsigned char *)c;
    for (size_t i = 0; i < sizeof *c; ++i) p[i] = 0;
    c->io = io; c->r = r;
    r->mask = mask; r->have = have;
}

/* The only path to io->write32. */
int gp_write_checked(struct gp_ctx *c, unsigned w, uint32_t off, uint32_t cur, uint32_t value)
{
    struct gp_buf b; binit(&b);
    unsigned i;
    const char *why = 0;
    for (i = 0; i < GP_TRACKED; ++i) if (gp_whitelist[i].win == w && gp_whitelist[i].off == off) break;
    if (i == GP_TRACKED) why = "not-whitelisted";
    else if ((cur ^ value) & ~gp_whitelist[i].bits) why = "bits";
    else if (!c->in_rollback && !(c->r->mask & gp_whitelist[i].need)) why = "mask";
    else if (!c->in_rollback && c->r->writes_blocked) why = "blocked";
    else if (!window_ok(c, w, off) || gp_windows[w].readonly) why = "window";
    if (why) {
        ++c->r->refused;
        put(c, "WrRefused", c->r->refused);
        put(c, "WrRefAddr", w < GP_WINDOWS ? pa(w, off) : off);
        bs(&b, "REFUSED write "); bx(&b, w < GP_WINDOWS ? pa(w, off) : off); bs(&b, " "); bx(&b, value);
        bs(&b, " "); bs(&b, why);
        note(c, &b);
        fail(c, c->in_rollback ? GP_F_RB_IO : GP_F_WHITELIST);
        return -2;
    }
    bs(&b, "WILL write "); bx(&b, pa(w, off)); bs(&b, " "); bx(&b, value); bs(&b, " was "); bx(&b, cur);
    intent(c, &b, pa(w, off));
    if (c->io->write32(c->io->ctx, w, off, value)) {
        c->r->io_error = 1;
        put(c, "IoAddr", pa(w, off));
        fail(c, c->in_rollback ? GP_F_RB_IO : GP_F_IO);
        return -1;
    }
    ++c->r->writes;
    if (!c->t[i].touched) {c->t[i].touched = 1; c->t[i].orig = cur;}
    c->t[i].changed |= cur ^ value;
    return 0;
}

/* Read-modify-write of a whitelisted register: new = (cur & ~clr) | set; no write if equal. */
static int rmw(struct gp_ctx *c, unsigned ti, uint32_t clr, uint32_t set)
{
    const struct gp_wl *wl = &gp_whitelist[ti];
    uint32_t cur, nv;
    if (rd(c, wl->win, wl->off, &cur, 0)) return -1;
    nv = (cur & ~clr) | set;
    if (nv == cur) return 0;
    return gp_write_checked(c, wl->win, wl->off, cur, nv);
}
/* Put back only the bits this run changed. A bad value (0xFFFFFFFF / 0xDEADxxxx: block gated or dead) is never used as the
 * base of a write: nothing is written and the rollback ends as FAIL 0xB4 (review Z1). */
static int restore(struct gp_ctx *c, unsigned ti)
{
    const struct gp_wl *wl = &gp_whitelist[ti];
    struct gp_track *t = &c->t[ti];
    uint32_t cur, nv;
    if (!t->touched || !t->changed) return 0;
    if (rd_(c, wl->win, wl->off, &cur, 0, 0)) return -1;
    if (badval(cur)) {
        struct gp_buf b; binit(&b);
        put(c, "BadAddr", pa(wl->win, wl->off));
        bs(&b, "ROLLBACK bad value, NOT written "); bx(&b, pa(wl->win, wl->off));
        note(c, &b);
        fail(c, GP_F_RB_IO);
        return -1;
    }
    nv = (cur & ~t->changed) | (t->orig & t->changed);
    if (nv == cur) return 0;
    return gp_write_checked(c, wl->win, wl->off, cur, nv);
}
static void before(struct gp_ctx *c, unsigned ti, uint32_t v) {c->t[ti].before = v; c->t[ti].have_before = 1;}

unsigned gp_check_mask(unsigned mask)
{
    if (!mask || (mask & ~GP_MASK_VALID)) return GP_F_MASK;
    if ((mask & GP_B_GMURD) && !(mask & GP_B_GMUCLK)) return GP_S_BIT7_NO6;           /* spec stop 8 / review Z1 */
    if ((mask & (GP_B_GPUCC | GP_B_CFGAHB | GP_B_CX | GP_B_SMMU | GP_B_GMUCLK | GP_B_GMURD | GP_B_KEEPON)) &&
        !(mask & GP_B_GCC)) return GP_F_DEPEND;                                       /* everything needs P1 */
    if ((mask & (GP_B_CX | GP_B_SMMU)) && !(mask & GP_B_GPUCC)) return GP_F_DEPEND;   /* P3/P4 need P2 */
    if ((mask & GP_B_GMUCLK) && (mask & (GP_B_CX | GP_B_SMMU)) != (GP_B_CX | GP_B_SMMU)) return GP_F_DEPEND;  /* P6 after P3+P4 */
    if ((mask & GP_B_KEEPON) && !(mask & (GP_B_CFGAHB | GP_B_CX | GP_B_GMUCLK))) return GP_F_DEPEND;
    return 0;
}

unsigned gp_windows_needed(unsigned mask)
{
    unsigned n = 0;
    if (mask & GP_B_GCC) n |= 1u << GP_W_GCC | 1u << GP_W_VOTE;
    if (mask & (GP_B_GPUCC | GP_B_CX)) n |= 1u << GP_W_GPUCC;
    if (mask & GP_B_CFGAHB) n |= 1u << GP_W_GCC;
    if (mask & GP_B_CMDDB) n |= 1u << GP_W_CMDDB;
    if (mask & GP_B_SMMU) n |= 1u << GP_W_SMMU;
    if (mask & GP_B_GMUCLK) n |= 1u << GP_W_GCC | 1u << GP_W_VOTE | 1u << GP_W_GPUCC;
    if (mask & GP_B_GMURD) n |= 1u << GP_W_GMU | 1u << GP_W_RSCC | 1u << GP_W_GPUCC;
    return n;
}

/* ---- levels ---- */
static void p1_gcc(struct gp_ctx *c)
{
    struct gp_result *r = c->r;
    uint32_t v = 0;
    set_step(c, 0x01, "P1 GCC read");
    if (rd(c, GP_W_GCC, GPB_GCC_GPU_CFG_AHB, &v, "L1_CfgAhb")) return;
    before(c, GP_T_CFGAHB, v);
    r->ahb_on = gpb_cfg_ahb_enabled(v);
    if (rd(c, GP_W_GCC, GPB_GCC_GPU_MEMNOC_GFX, &v, "L1_Memnoc")) return;
    before(c, GP_T_MEMNOC, v);
    if (rd(c, GP_W_GCC, GPB_GCC_GPU_SNOC_DVM_GFX, &v, "L1_SnocDvm")) return;
    before(c, GP_T_SNOCDVM, v);
    if (rd(c, GP_W_GCC, GPB_GCC_GPU_MISC, &v, "L1_Misc")) return;
    if (rd(c, GP_W_GCC, GPB_GCC_DDRSS_GPU_AXI, &v, "L1_DdrssAxi")) return;
    before(c, GP_T_AXI, v);
    if (rd(c, GP_W_VOTE, GPB_GCC_PLL_VOTE, &v, "L1_PllVote")) return;
    before(c, GP_T_VOTE, v);
    put(c, "L1_AhbOn", r->ahb_on);
}

static void cfg_ahb(struct gp_ctx *c)
{
    struct gp_result *r = c->r;
    uint32_t v = 0;
    if (r->ahb_on) return;
    if (r->mask & GP_B_CFGAHB) {
        set_step(c, 0x02, "cfg_ahb enable");
        if (rmw(c, GP_T_CFGAHB, 0, GPB_CBCR_ENABLE)) return;
        if (rd(c, GP_W_GCC, GPB_GCC_GPU_CFG_AHB, &v, "L1_CfgAhbAfter")) return;
        if (!gpb_cfg_ahb_enabled(v)) {stop(c, GP_S_CFGAHB_FAIL, 1); return;}
        r->ahb_on = 1;
    } else if (r->mask & (GP_B_GPUCC | GP_B_CX | GP_B_SMMU | GP_B_GMUCLK | GP_B_GMURD)) {
        stop(c, GP_S_CFGAHB_OFF, 0);          /* stop 2: no GPUCC access at all; cmd-db may still run */
    }
}

static void p2_gpucc(struct gp_ctx *c)
{
    struct gp_result *r = c->r;
    uint32_t cx = 0, gx = 0, hw = 0, v = 0;
    set_step(c, 0x03, "P2 GPUCC read");
    if (rd(c, GP_W_GPUCC, GPB_CC_CX_GDSCR, &cx, "L2_CxGdscr")) return;
    before(c, GP_T_CXGDSCR, cx);
    if (rd(c, GP_W_GPUCC, GPB_CC_GX_GDSCR, &gx, "L2_GxGdscr")) return;
    if (rd(c, GP_W_GPUCC, GP_CC_GX_CFG_GDSCR, &v, "L2_GxPollCfg")) return;   /* log only */
    if (rd(c, GP_W_GPUCC, GPB_CC_AHB_CLK, &v, "L2_CcAhb")) return;
    before(c, GP_T_CCAHB, v);
    if (rd(c, GP_W_GPUCC, GPB_CC_SMMU_VOTE_CLK, &v, "L2_SmmuVote")) return;
    before(c, GP_T_SMMUVOTE, v);
    if (rd(c, GP_W_GPUCC, GPB_CC_CX_GMU_CLK, &v, "L2_CxGmu")) return;
    before(c, GP_T_CXGMU, v);
    if (rd(c, GP_W_GPUCC, GPB_CC_CX_GDS_HW_CTRL, &hw, "L2_CxHwCtrl")) return;
    r->hwctrl_before = hw; r->have_hw_before = 1;
    if (rd(c, GP_W_GPUCC, GPB_CC_GMU_RCGR, &v, "L2_GmuRcgCmd")) return;
    before(c, GP_T_RCGCMD, v);
    if (rd(c, GP_W_GPUCC, GPB_CC_GMU_RCGR + 4, &v, "L2_GmuRcgCfg")) return;
    before(c, GP_T_RCGCFG, v);
    if (rd(c, GP_W_GPUCC, GPB_CC_CXO_CLK, &v, "L2_Cxo")) return;
    before(c, GP_T_CXO, v);
    if (rd(c, GP_W_GPUCC, GPB_CC_CXO_AON_CLK, &v, "L2_CxoAon")) return;
    if (rd(c, GP_W_GPUCC, GPB_CC_PLL1_MODE, &v, "L2_Pll1Mode")) return;
    r->cx_on = gpb_gdsc_on(cx) || gpb_gdsc_on(hw);
    r->gx_on = gpb_gdsc_on(gx);
    r->cold = !r->cx_on;
    r->gpucc_ok = 1;
    put(c, "L2_Cold", r->cold);
    put(c, "L2_GxOn", r->gx_on);
    if (r->gx_on) {
        r->writes_blocked = 1;                                   /* stop 4: no further writes (rollback still allowed) */
        if (r->mask & (GP_B_CX | GP_B_GMUCLK)) stop(c, GP_S_GX_ON, 0);
    } else if (!r->cold && (r->mask & (GP_B_CX | GP_B_GMUCLK))) {
        stop(c, GP_S_NOT_COLD, 0);                               /* stop 3: P3/P6 not written */
    }
}

static void p3_cx(struct gp_ctx *c)
{
    struct gp_result *r = c->r;
    uint32_t v = 0;
    unsigned us = 0;
    int e;
    set_step(c, 0x04, "P3 CX GDSC + ahb + memnoc + snoc_dvm + SMMU vote");
    /* gdsc_enable for a VOTABLE GDSC with gds_hw_ctrl: clear SW_COLLAPSE, 1 us, poll gds_hw_ctrl PWR_ON. */
    if (rmw(c, GP_T_CXGDSCR, GPB_GDSC_SW_COLLAPSE, 0)) return;
    delay(c, 1);
    e = poll(c, GP_W_GPUCC, GPB_CC_CX_GDS_HW_CTRL, GPB_GDSC_PWR_ON, GPB_GDSC_PWR_ON, GPB_GDSC_POLL_US, 10, &v, &us);
    put(c, "L3_CxUs", us);
    if (e < 0) return;
    if (rd(c, GP_W_GPUCC, GPB_CC_CX_GDS_HW_CTRL, &v, "L3_CxHwCtrl")) return;
    if (rd(c, GP_W_GPUCC, GPB_CC_CX_GDSCR, &v, "L3_CxGdscr")) return;
    if (e) {stop(c, GP_S_CX_TIMEOUT, 1); return;}
    r->cx_on = 1;
    if (rmw(c, GP_T_CCAHB, 0, GPB_CBCR_ENABLE)) return;
    /* The SMMU's own clocks in Linux (sm8250.dtsi adreno_smmu: GPU_CC_AHB, GCC_GPU_MEMNOC_GFX "bus", GCC_GPU_SNOC_DVM_GFX
     * "iface"). memnoc is voted: its bit 31 is not polled. */
    if (rmw(c, GP_T_MEMNOC, 0, GPB_CBCR_ENABLE)) return;
    if (rmw(c, GP_T_SNOCDVM, 0, GPB_CBCR_ENABLE)) return;
    e = poll(c, GP_W_GCC, GPB_GCC_GPU_SNOC_DVM_GFX, GPB_CBCR_CLK_OFF, 0, 500, 10, &v, &us);
    put(c, "L3_DvmUs", us);
    if (e < 0) return;
    if (rd(c, GP_W_GCC, GPB_GCC_GPU_MEMNOC_GFX, &v, "L3_Memnoc")) return;
    if (rd(c, GP_W_GCC, GPB_GCC_GPU_SNOC_DVM_GFX, &v, "L3_SnocDvm")) return;
    if (e) {stop(c, GP_S_DVM_TIMEOUT, 1); return;}
    if (rmw(c, GP_T_SMMUVOTE, 0, GPB_CBCR_ENABLE)) return;
    e = poll(c, GP_W_GPUCC, GPB_CC_SMMU_VOTE_CLK, GPB_CBCR_CLK_OFF, 0, 500, 10, &v, &us);
    put(c, "L3_SmmuUs", us);
    if (e < 0) return;
    if (rd(c, GP_W_GPUCC, GPB_CC_AHB_CLK, &v, "L3_CcAhb")) return;
    if (rd(c, GP_W_GPUCC, GPB_CC_SMMU_VOTE_CLK, &v, "L3_SmmuVote")) return;
    if (e) {stop(c, GP_S_SMMU_TIMEOUT, 1); return;}
    r->p3_done = 1;
    put(c, "L3_Done", 1);
}

static void p4_smmu(struct gp_ctx *c)
{
    struct gp_result *r = c->r;
    uint32_t cx = 0, hw = 0, vote = 0, ahb = 0, mnoc = 0, dvm = 0, g, scr0 = 0, id0 = 0, v = 0, gfsr = 0, valid = 0, first = 0xFFFFFFFFu;
    unsigned n, i;
    set_step(c, 0x05, "P4 SMMU GR0 read");
    /* Fresh gate: CX on, the SMMU vote clock running, gpu_cc_ahb enabled and running (review Z3), memnoc_gfx
     * enabled (voted: bit 31 not judged), snoc_dvm_gfx enabled and running (review 3 M1: the clocks Linux gives the SMMU). */
    if (rd(c, GP_W_GPUCC, GPB_CC_CX_GDSCR, &cx, 0) || rd(c, GP_W_GPUCC, GPB_CC_CX_GDS_HW_CTRL, &hw, 0) ||
        rd(c, GP_W_GPUCC, GPB_CC_SMMU_VOTE_CLK, &vote, 0) || rd(c, GP_W_GPUCC, GPB_CC_AHB_CLK, &ahb, 0) ||
        rd(c, GP_W_GCC, GPB_GCC_GPU_MEMNOC_GFX, &mnoc, 0) || rd(c, GP_W_GCC, GPB_GCC_GPU_SNOC_DVM_GFX, &dvm, 0)) return;
    g = (gpb_gdsc_on(cx) || gpb_gdsc_on(hw) ? 1u : 0u) | (gpb_clock_on(vote) ? 2u : 0u) |
        ((ahb & GPB_CBCR_ENABLE) && gpb_clock_on(ahb) ? 4u : 0u) | ((mnoc & GPB_CBCR_ENABLE) ? 8u : 0u) |
        ((dvm & GPB_CBCR_ENABLE) && gpb_clock_on(dvm) ? 0x10u : 0u);
    put(c, "L4_Gate", g);
    if (g != 0x1Fu) {
        put(c, "L4_Skip", 1);
        if ((r->mask & GP_B_GMUCLK) && r->p3_done) stop(c, GP_S_SMMU_SKIP, 1);
        return;
    }
    if (rd(c, GP_W_SMMU, GPB_SMMU_SCR0, &scr0, "L4_Scr0")) return;
    if (rd(c, GP_W_SMMU, GPB_SMMU_ID0, &id0, "L4_Id0")) return;
    if (rd(c, GP_W_SMMU, GPB_SMMU_ID1, &v, "L4_Id1")) return;
    if (rd(c, GP_W_SMMU, GPB_SMMU_ID2, &v, "L4_Id2")) return;
    if (rd(c, GP_W_SMMU, GPB_SMMU_GFSR, &gfsr, "L4_Gfsr")) return;
    n = gpb_smmu_num_smr(id0);
    if (n > GPB_SMMU_MAX_SMR) n = GPB_SMMU_MAX_SMR;
    put(c, "L4_NumSmr", n);
    for (i = 0; i < n; ++i) {
        if (rd(c, GP_W_SMMU, GPB_SMMU_SMR(i), &v, i < 6 ? smr_names[i] : 0)) return;
        if (v & (1u << 31)) {++valid; if (first == 0xFFFFFFFFu) first = i;}
    }
    for (i = 0; i < n && i < 6; ++i)
        if (rd(c, GP_W_SMMU, GPB_SMMU_S2CR(i), &v, s2cr_names[i])) return;
    put(c, "L4_SmrValid", valid);
    put(c, "L4_SmrFirst", first);
    r->p4_done = 1;
    if ((scr0 & 0x407u) != 0x406u) stop(c, GP_S_SCR0, 1);
    else if (valid) stop(c, GP_S_SMR, 1);
    else if (gfsr) stop(c, GP_S_GFSR, 1);
}

static void cmd_db_entry(struct gp_ctx *c, const uint8_t *db, const char *id, const char *name, uint32_t expect,
                         uint32_t bit, uint32_t *mismatch)
{
    struct gpb_cmd_db_entry e;
    uint32_t a = 0xFFFFFFFFu;
    if (!gpb_cmd_db_find(db, GPB_CMD_DB_BYTES, id, &e)) a = e.address;
    put(c, name, a);
    if (expect && a != expect) *mismatch |= bit;
}
static void cmd_db_levels(struct gp_ctx *c, const uint8_t *db, const char *id, const char *nname, const char *tname,
                          uint32_t bit, uint32_t *mismatch)
{
    struct gpb_cmd_db_entry e;
    if (gpb_cmd_db_find(db, GPB_CMD_DB_BYTES, id, &e) || e.aux_bytes < 2) {
        put(c, nname, 0); put(c, tname, 0xFFFFFFFFu); *mismatch |= bit; return;
    }
    put(c, nname, e.aux_bytes / 2);
    put(c, tname, gpb_le16(e.aux + (e.aux_bytes / 2 - 1) * 2));
}
static void p5_cmddb(struct gp_ctx *c)
{
    struct gp_result *r = c->r;
    struct gp_buf b; binit(&b);
    const uint8_t *db;
    uint32_t magic, mm = 0;
    set_step(c, 0x06, "P5 cmd-db read");
    bs(&b, "WILL read-block "); bx(&b, gp_windows[GP_W_CMDDB].base); bs(&b, " "); bx(&b, GPB_CMD_DB_BYTES);
    intent(c, &b, gp_windows[GP_W_CMDDB].base);
    db = c->io->snapshot ? c->io->snapshot(c->io->ctx, GP_W_CMDDB, GPB_CMD_DB_BYTES) : 0;
    if (!db) {r->io_error = 1; put(c, "IoAddr", gp_windows[GP_W_CMDDB].base); fail(c, GP_F_IO); return;}
    magic = gpb_le32(db + 4);
    put(c, "L5_Version", gpb_le32(db));
    put(c, "L5_Magic", magic);
    if (magic != GPB_CMD_DB_MAGIC) {stop(c, GP_S_CMDDB_MAGIC, 1); return;}
    cmd_db_entry(c, db, "SH0", "L5_Sh0", 0x50004u, 1u << 0, &mm);
    cmd_db_entry(c, db, "MC0", "L5_Mc0", 0x50000u, 1u << 1, &mm);
    cmd_db_entry(c, db, "ACV", "L5_Acv", 0x5007Cu, 1u << 2, &mm);
    cmd_db_entry(c, db, "CN0", "L5_Cn0", 0x50074u, 1u << 3, &mm);
    cmd_db_levels(c, db, "gfx.lvl", "L5_GfxN", "L5_GfxTop", 1u << 4, &mm);
    cmd_db_levels(c, db, "mx.lvl", "L5_MxN", "L5_MxTop", 1u << 5, &mm);
    cmd_db_levels(c, db, "cx.lvl", "L5_CxN", "L5_CxTop", 1u << 6, &mm);
    put(c, "L5_Mismatch", mm);                               /* log only; stop 7 is the magic */
    r->p5_done = 1;
}

static void p6_clocks(struct gp_ctx *c)
{
    struct gp_result *r = c->r;
    uint32_t v = 0;
    unsigned us = 0;
    int e;
    set_step(c, 0x07, "P6 GMU clocks write");
    put(c, "L6_WStep", 1);
    if (rmw(c, GP_T_VOTE, 0, GPB_GPLL0_VOTES)) return;                       /* 1: GPLL0 votes, 10 us */
    delay(c, 10);
    put(c, "L6_WStep", 2);
    if (rmw(c, GP_T_RCGCMD, 0, GPB_RCG_ROOT_EN)) return;                     /* 2: ROOT_EN, root on */
    e = poll(c, GP_W_GPUCC, GPB_CC_GMU_RCGR, GPB_RCG_ROOT_OFF, 0, 500, 1, &v, &us);
    put(c, "L6_RcgUs", us);
    if (e < 0) return;
    if (e) {stop(c, GP_S_P6_TIMEOUT, 1); return;}
    put(c, "L6_WStep", 3);                                                   /* 3: sel 6 (GPLL0 div), hid 2: 200 MHz */
    if (rmw(c, GP_T_RCGCFG, GPB_RCG_CFG_CLEAR, GPB_GMU_SRC_SEL << 8 | GPB_GMU_SRC_HID)) return;
    put(c, "L6_WStep", 4);                                                   /* 4: UPDATE, wait, drop ROOT_EN */
    if (rmw(c, GP_T_RCGCMD, 0, GPB_RCG_UPDATE)) return;
    e = poll(c, GP_W_GPUCC, GPB_CC_GMU_RCGR, GPB_RCG_UPDATE, 0, 500, 1, &v, &us);
    if (e < 0) return;
    if (e) {stop(c, GP_S_P6_TIMEOUT, 1); return;}
    if (!(c->t[GP_T_RCGCMD].orig & GPB_RCG_ROOT_EN) && rmw(c, GP_T_RCGCMD, GPB_RCG_ROOT_EN, 0)) return;
    put(c, "L6_WStep", 5);                                                   /* 5: cx_gmu wake/sleep fields */
    if (rmw(c, GP_T_CXGMU, 0, GPB_CX_GMU_WAKE_SLEEP)) return;
    put(c, "L6_WStep", 6);                                                   /* 6: the five branches */
    if (rmw(c, GP_T_CCAHB, 0, GPB_CBCR_ENABLE) || rmw(c, GP_T_CXGMU, 0, GPB_CBCR_ENABLE) ||
        rmw(c, GP_T_CXO, 0, GPB_CBCR_ENABLE) || rmw(c, GP_T_AXI, 0, GPB_CBCR_ENABLE) ||
        rmw(c, GP_T_MEMNOC, 0, GPB_CBCR_ENABLE)) return;
    put(c, "L6_WStep", 7);                                                   /* 7: cx_gmu running */
    e = poll(c, GP_W_GPUCC, GPB_CC_CX_GMU_CLK, GPB_CBCR_CLK_OFF, 0, 500, 1, &v, &us);
    put(c, "L6_BranchUs", us);
    if (e < 0) return;
    if (rd(c, GP_W_VOTE, GPB_GCC_PLL_VOTE, &v, "L6_Vote") ||
        rd(c, GP_W_GPUCC, GPB_CC_GMU_RCGR, &v, "L6_GmuRcgCmd") ||
        rd(c, GP_W_GPUCC, GPB_CC_GMU_RCGR + 4, &v, "L6_GmuRcgCfg") ||
        rd(c, GP_W_GPUCC, GPB_CC_CX_GMU_CLK, &v, "L6_CxGmu") ||
        rd(c, GP_W_GPUCC, GPB_CC_AHB_CLK, &v, "L6_CcAhb") ||
        rd(c, GP_W_GPUCC, GPB_CC_CXO_CLK, &v, "L6_Cxo") ||
        rd(c, GP_W_GCC, GPB_GCC_DDRSS_GPU_AXI, &v, "L6_Axi") ||
        rd(c, GP_W_GCC, GPB_GCC_GPU_MEMNOC_GFX, &v, "L6_Memnoc") ||
        rd(c, GP_W_GPUCC, GPB_CC_PLL1_MODE, &v, "L6_Pll1Mode")) return;
    if (e) {stop(c, GP_S_P6_TIMEOUT, 1); return;}
    put(c, "L6_WStep", 8);
    r->p6w_done = 1;
}

static void p6_gmu_read(struct gp_ctx *c)
{
    struct gp_result *r = c->r;
    uint32_t hw = 0, gmu = 0, ahb = 0, g = 0, sys = 0, hfi = 0, busy = 0, v = 0;
    set_step(c, 0x08, "P6 GMU/RSCC read");
    /* Review Z1 gate: gds_hw_ctrl bit 31 = 1 and cx_gmu bit 31 = 0 (+ gpu_cc_ahb bit 31 = 0), read fresh. */
    if (rd(c, GP_W_GPUCC, GPB_CC_CX_GDS_HW_CTRL, &hw, 0) || rd(c, GP_W_GPUCC, GPB_CC_CX_GMU_CLK, &gmu, 0) ||
        rd(c, GP_W_GPUCC, GPB_CC_AHB_CLK, &ahb, 0)) return;
    g = (gpb_gdsc_on(hw) ? 1u : 0u) | (gpb_clock_on(gmu) ? 2u : 0u) | (gpb_clock_on(ahb) ? 4u : 0u);
    put(c, "L6_Gate", g);
    if (g != 7u) {stop(c, GP_S_GMU_GATE, 1); return;}
    if (rd(c, GP_W_GMU, GPB_GMU_CM3_SYSRESET, &sys, "L6_Sysreset") ||
        rd(c, GP_W_GMU, GPB_GMU_CM3_FW_INIT_RESULT, &v, "L6_FwInit") ||
        rd(c, GP_W_GMU, GPB_GMU_SPTPRAC_PWR_CLK_STATUS, &v, "L6_GxStatus") ||
        rd(c, GP_W_GMU, GPB_GMU_HFI_CTRL_STATUS, &hfi, "L6_HfiStatus") ||
        rd(c, GP_W_GMU, GPB_GMU_GENERAL_7, &v, "L6_General7") ||
        rd(c, GP_W_GMU, GPB_GMU_AO_HOST_INTERRUPT_STATUS, &v, "L6_AoIrq") ||
        rd(c, GP_W_GMU, GPB_GMU_AHB_FENCE_STATUS, &v, "L6_Fence") ||
        rd(c, GP_W_RSCC, GPB_RSCC_SEQ_BUSY_DRV0, &busy, "L6_RsccBusy") ||
        rd(c, GP_W_RSCC, GPB_RSCC_RSC_STATUS0_DRV0, &v, "L6_RsccStatus")) return;
    r->p6r_done = 1;
    r->gmu_alive = sys != 1u || (hfi & 1u) || busy != 0;
    put(c, "L6_Alive", r->gmu_alive);
    if (r->gmu_alive) stop(c, GP_S_GMU_ALIVE, 1);
}

/* Rollback 1-6 in the spec order, then "before = after" (7). */
static void rollback(struct gp_ctx *c)
{
    struct gp_result *r = c->r;
    static const unsigned branches[6] = {GP_T_SNOCDVM, GP_T_MEMNOC, GP_T_AXI, GP_T_CXO, GP_T_CXGMU, GP_T_CCAHB};
    uint32_t v = 0;
    unsigned us = 0, i, ctl = 0, n = 0, cxon = 0;
    int err = 0, e;
    c->in_rollback = 1;
    set_step(c, 0x09, "rollback");
    for (i = 0; i < 6; ++i) if (restore(c, branches[i])) err = 1;              /* 1: branches this run enabled */
    if (c->t[GP_T_RCGCFG].touched && c->t[GP_T_RCGCFG].changed) {             /* 2: RCG cfg back, with UPDATE */
        if (rmw(c, GP_T_RCGCMD, 0, GPB_RCG_ROOT_EN)) err = 1;
        else if ((e = poll(c, GP_W_GPUCC, GPB_CC_GMU_RCGR, GPB_RCG_ROOT_OFF, 0, 500, 1, &v, &us)) != 0) err = 1;
        else if (restore(c, GP_T_RCGCFG) || rmw(c, GP_T_RCGCMD, 0, GPB_RCG_UPDATE)) err = 1;
        else if (poll(c, GP_W_GPUCC, GPB_CC_GMU_RCGR, GPB_RCG_UPDATE, 0, 500, 1, &v, &us) != 0) err = 1;
    }
    if (restore(c, GP_T_RCGCMD)) err = 1;                                       /* ROOT_EN back to its original */
    if (restore(c, GP_T_VOTE)) err = 1;                                         /* 3: GPLL0 votes */
    if (restore(c, GP_T_SMMUVOTE)) err = 1;                                     /* 4: SMMU vote */
    if (c->t[GP_T_CXGDSCR].touched && c->t[GP_T_CXGDSCR].changed) {           /* 5: SW_COLLAPSE, poll off */
        if (restore(c, GP_T_CXGDSCR)) err = 1;
        else {
            delay(c, 1);
            e = poll(c, GP_W_GPUCC, GPB_CC_CX_GDS_HW_CTRL, GPB_GDSC_PWR_ON, 0, GPB_GDSC_POLL_US, 10, &v, &us);
            put(c, "RbCxUs", us);
            if (e < 0) err = 1;
            else if (e) put(c, "RbCxTo", 1);
        }
    }
    delay(c, 100);
    set_step(c, 0x0A, "compare");
    /* GPUCC "after" while cfg_ahb is still on (it is restored last). */
    for (i = 0; i < GP_TRACKED; ++i) {
        struct gp_track *t = &c->t[i];
        if (gp_whitelist[i].win != GP_W_GPUCC || !t->have_before) continue;
        if (rd_(c, GP_W_GPUCC, gp_whitelist[i].off, &t->after, 0, 0)) {err = 1; continue;}
        t->have_after = 1;
    }
    if (r->have_hw_before) {
        if (rd_(c, GP_W_GPUCC, GPB_CC_CX_GDS_HW_CTRL, &r->hwctrl_after, 0, 0)) err = 1;
        else {r->have_hw_after = 1; if (badval(r->hwctrl_after)) err = 1;}
    }
    if (restore(c, GP_T_CFGAHB)) err = 1;                                       /* 6: cfg_ahb last */
    for (i = 0; i < GP_TRACKED; ++i) {
        struct gp_track *t = &c->t[i];
        if (gp_whitelist[i].win == GP_W_GPUCC || !t->have_before) continue;
        if (rd_(c, gp_whitelist[i].win, gp_whitelist[i].off, &t->after, 0, 0)) {err = 1; continue;}
        t->have_after = 1;
    }
    for (i = 0; i < GP_TRACKED; ++i) {                                          /* 7: before = after */
        struct gp_track *t = &c->t[i];
        uint32_t x;
        if (!t->have_before) continue;
        put(c, rb0_names[i], t->before);
        if (!t->have_after) {if (t->touched) err = 1; continue;}
        put(c, rb1_names[i], t->after);
        if (badval(t->after)) {err = 1; continue;}                             /* no comparison with a dead block */
        x = t->before ^ t->after;
        if (x && !(x & ~gp_whitelist[i].floats)) r->rb_float |= 1u << i;       /* only a floating bit 31: Rb0/Rb1 show it */
        x &= ~gp_whitelist[i].floats;
        if (!x) continue;
        if (!n || ((x & gp_whitelist[i].bits) && !ctl)) {                      /* RbDiff*: the first control diff, else the first */
            r->rb_diff_win = gp_whitelist[i].win; r->rb_diff_off = gp_whitelist[i].off; r->rb_diff_xor = x;
        }
        ++n;
        if (x & gp_whitelist[i].bits) ctl = 1;
    }
    if (r->have_hw_before && r->have_hw_after) {
        put(c, "RbHwCtrl0", r->hwctrl_before);
        put(c, "RbHwCtrl1", r->hwctrl_after);
        if (r->hwctrl_before != r->hwctrl_after) {
            if (!n) {r->rb_diff_win = GP_W_GPUCC; r->rb_diff_off = GPB_CC_CX_GDS_HW_CTRL;
                     r->rb_diff_xor = r->hwctrl_before ^ r->hwctrl_after;}
            ++n;
        }
    }
    /* CX was off before and is on after: its own code (the GDSC is VOTABLE, another voter may hold it). */
    if (c->t[GP_T_CXGDSCR].touched && c->t[GP_T_CXGDSCR].have_before && r->have_hw_before && !gpb_gdsc_on(c->t[GP_T_CXGDSCR].before) &&
        !gpb_gdsc_on(r->hwctrl_before) && ((c->t[GP_T_CXGDSCR].have_after && gpb_gdsc_on(c->t[GP_T_CXGDSCR].after)) ||
                                           (r->have_hw_after && gpb_gdsc_on(r->hwctrl_after)))) cxon = 1;
    if (c->t[GP_T_CXGDSCR].touched) put(c, "RbCxOn", cxon);
    put(c, "RbFloat", r->rb_float);
    r->rb_diff_n = n;
    put(c, "RbDiffN", n);
    if (n) {put(c, "RbDiffAddr", pa(r->rb_diff_win, r->rb_diff_off)); put(c, "RbDiffXor", r->rb_diff_xor);}
    r->rb = err ? GP_RB_IOERR : ctl ? GP_RB_CTL : cxon ? GP_RB_CXON : n ? GP_RB_STATUS : GP_RB_EQUAL;
    put(c, "Rb", r->rb);
    if (r->rb == GP_RB_IOERR) fail(c, GP_F_RB_IO);
    else if (r->rb == GP_RB_CTL) fail(c, GP_F_RB_CTL);
    else if (r->rb == GP_RB_CXON) fail(c, GP_F_RB_CXON);
    else if (r->rb == GP_RB_STATUS) fail(c, GP_F_RB_STATUS);
    c->in_rollback = 0;
}

static unsigned finish(struct gp_ctx *c)
{
    struct gp_result *r = c->r;
    struct gp_buf b; binit(&b);
    if (r->fail) {r->verdict = GP_V_FAIL; r->code = r->fail;}
    else if (r->stop) {r->verdict = GP_V_STOP; r->code = r->stop;}
    else {r->verdict = GP_V_PASS; r->code = 0;}
    r->no_smmu = (r->mask & GP_B_SMMU) && !r->p4_done;
    put(c, "NoSmmu", r->no_smmu);
    put(c, "Writes", r->writes);
    put(c, "Code", r->code);
    set_step(c, 0x0F, "done");
    put(c, "Verdict", r->verdict);                         /* last: g1a-run.cmd waits for it */
    bs(&b, "VERDICT ");
    bs(&b, r->verdict == GP_V_PASS ? "PASS" : r->verdict == GP_V_STOP ? "STOP" : r->verdict == GP_V_FAIL ? "FAIL" : "REJECT");
    if (r->verdict == GP_V_PASS && r->no_smmu) bs(&b, " NOSMMU");
    bs(&b, " "); bx(&b, r->code); bs(&b, " writes "); bu(&b, r->writes); bs(&b, " rb "); bu(&b, r->rb);
    note(c, &b);
    return r->verdict;
}

unsigned gp_run(const struct gp_io *io, unsigned mask, unsigned have, struct gp_result *r)
{
    struct gp_ctx ctx, *c = &ctx;
    unsigned rej;
    gp_ctx_init(c, io, mask, have, r);
    r->need = gp_windows_needed(mask);
    put(c, "RunMaskSeen", mask);
    put(c, "Need", r->need);
    put(c, "Have", have);
    rej = gp_check_mask(mask);
    if (rej) {
        struct gp_buf b; binit(&b);
        r->verdict = GP_V_REJECT; r->code = rej; r->stop = rej;
        put(c, "Stop", rej); put(c, "Code", rej); put(c, "Verdict", r->verdict);
        bs(&b, "VERDICT REJECT "); bx(&b, rej); bs(&b, " mask "); bx(&b, mask);
        note(c, &b);
        return r->verdict;                                     /* nothing touched */
    }
    if (r->need & ~have) {stop(c, GP_S_NOMAP, 1); return finish(c);}     /* stop 1: no MMIO at all */
    if (mask & GP_B_GCC) p1_gcc(c);
    if (!r->halted && (mask & GP_B_GCC)) cfg_ahb(c);
    if (!r->halted && (mask & GP_B_GPUCC) && r->ahb_on) p2_gpucc(c);
    if (!r->halted && (mask & GP_B_CX) && r->gpucc_ok && r->cold && !r->gx_on) p3_cx(c);
    if (!r->halted && (mask & GP_B_SMMU) && r->gpucc_ok) p4_smmu(c);
    if (!r->halted && (mask & GP_B_CMDDB)) p5_cmddb(c);
    if (!r->halted && (mask & GP_B_GMUCLK) && r->p3_done) {
        if (!r->p4_done) stop(c, GP_S_SMMU_SKIP, 1);
        else p6_clocks(c);
    }
    if (!r->halted && (mask & GP_B_GMURD) && r->gpucc_ok && r->cx_on) p6_gmu_read(c);
    else if (!r->halted && (mask & GP_B_GMURD)) stop(c, GP_S_GMU_GATE, 1);
    if (r->writes) {
        if ((mask & GP_B_KEEPON) && !r->stop && !r->fail) {
            struct gp_buf b; binit(&b);
            r->rb = GP_RB_KEPT; put(c, "Rb", r->rb);
            bs(&b, "KEEPON: no rollback"); note(c, &b);
        } else rollback(c);
    }
    return finish(c);
}
