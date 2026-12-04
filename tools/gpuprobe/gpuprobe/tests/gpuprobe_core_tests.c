/*
 * gpuprobe_core_tests.c -- host tests for gpuprobe_core.c over a register model of the pipa GPU clock/power blocks.
 * The model reacts as GpuPowerBoardTests.c describes the hardware (GDSC powers once SW_COLLAPSE clears, branches whose
 * CLK_OFF follows the enable bit, an RCG whose root turns on and whose UPDATE self-clears) and it counts a "bus hang"
 * for every access the real hardware could answer with an SError: GPUCC with gcc_gpu_cfg_ahb off, SMMU without CX, its
 * vote clock, gpu_cc_ahb, memnoc_gfx or snoc_dvm_gfx, GMU/RSCC without CX, cx_gmu or gpu_cc_ahb. It also checks that every access was announced by an intent
 * for that address and that every registry name is in gp_value_names.
 * Build: cc -std=c11 -Wall -Wextra -Werror -I.. -I../../vendor/unixnu/pipa gpuprobe_core_tests.c ../gpuprobe_core.c
 */
#include "gpuprobe_core.h"
#include "GpuPowerBoard.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(c) do {if (!(c)) {printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); exit(1);}} while (0)

static struct {
    uint32_t w[GP_WINDOWS][0x26000 / 4];
    uint8_t db[GPB_CMD_DB_BYTES];
    uint32_t init[GP_WINDOWS][0x9000 / 4];        /* GCC, VOTE, GPUCC at the start of a run */
    int dvm_stuck, ahb_stuck, cx_stuck, smmu_stuck, rcg_stuck, upd_stuck, gmu_stuck;
    uint32_t rfail_pa; int rfail_rb;               /* the read callback fails at this address (rfail_rb: only in the rollback) */
    unsigned reads, writes, gpucc_reads, gpucc_writes, hang, intents, intent_miss, snapshots, bad_names;
    uint32_t last_intent, wlog_pa[512], wlog_val[512];
    unsigned nw;
    unsigned long long us;
    const char *late_step; int late_on; unsigned late_w; uint32_t late_off, late_v;   /* from that STEP line on, this register reads late_v */
    int floats;                        /* voted / hwcg / HALT_DELAY branches: bit 31 stays 0 after the disable */
    int cx_held, cx_late, hw_bit0;     /* collapse: CX held by another voter / off only after the poll / hw_ctrl bit 0 flips */
    unsigned long long cx_off_at;
    uint32_t ign_pa, half_pa;          /* a disable write that is ignored (bit 0 stays) / whose bit 31 stays 0 */
    char verdict[96];                  /* the last VERDICT line of the log */
    uint32_t rb_bad[2]; int in_rb; unsigned gpucc_wr_rb;   /* value GPUCC / GCC reads return once the rollback starts (0 = normal) */
    FILE *log;
} m;

#define R(win, off) m.w[win][(off) / 4]

static int cfg_ahb_on(void) {return (R(GP_W_GCC, GPB_GCC_GPU_CFG_AHB) & 1u) != 0;}
static int cx_on(void) {return (R(GP_W_GPUCC, GPB_CC_CX_GDS_HW_CTRL) >> 31) != 0;}
static int clk_on(uint32_t off) {return (R(GP_W_GPUCC, off) >> 31) == 0;}
/* An access the hardware could answer with an SError. */
static void hang_check(unsigned w)
{
    if ((w == GP_W_GPUCC || w == GP_W_SMMU || w == GP_W_GMU || w == GP_W_RSCC) && !cfg_ahb_on()) ++m.hang;
    if (w == GP_W_SMMU && (!cx_on() || !clk_on(GPB_CC_SMMU_VOTE_CLK) || (R(GP_W_GPUCC, GPB_CC_AHB_CLK) & 0x80000001u) != 1u ||
        !(R(GP_W_GCC, GPB_GCC_GPU_MEMNOC_GFX) & 1u) || (R(GP_W_GCC, GPB_GCC_GPU_SNOC_DVM_GFX) & 0x80000001u) != 1u)) ++m.hang;
    if ((w == GP_W_GMU || w == GP_W_RSCC) && (!cx_on() || !clk_on(GPB_CC_CX_GMU_CLK) || !clk_on(GPB_CC_AHB_CLK))) ++m.hang;
}
static void access_check(unsigned w, uint32_t off)
{
    CHECK(w < GP_WINDOWS && off + 4 <= gp_windows[w].bytes && !(off & 3));
    if (m.last_intent != gp_windows[w].base + off) ++m.intent_miss;
    hang_check(w);
}
static int mrd(void *ctx, unsigned w, uint32_t off, uint32_t *out)
{
    CHECK(ctx == &m);
    access_check(w, off);
    ++m.reads;
    if (m.rfail_pa == gp_windows[w].base + off && m.in_rb >= m.rfail_rb) return -1;
    if (w == GP_W_GPUCC) ++m.gpucc_reads;
    *out = R(w, off);
    if (m.late_on && w == m.late_w && off == m.late_off) *out = m.late_v;
    if (m.in_rb && w == GP_W_GPUCC && m.rb_bad[0]) *out = m.rb_bad[0];
    if (m.in_rb && w == GP_W_GCC && m.rb_bad[1]) *out = m.rb_bad[1];
    return 0;
}
static void branch(unsigned w, uint32_t off, uint32_t v, int stuck)
{
    uint32_t a = gp_windows[w].base + off;
    int fl = off == GPB_CC_AHB_CLK || off == GPB_CC_SMMU_VOTE_CLK || (w == GP_W_GCC && off != GPB_GCC_GPU_SNOC_DVM_GFX);
    if (!(v & 1u) && a == m.ign_pa) return;
    if (!(v & 1u) && ((m.floats && fl) || a == m.half_pa)) {R(w, off) = v & ~0x80000000u; return;}
    R(w, off) = (v & 1u) && !stuck ? (v & ~0x80000000u) : (v | 0x80000000u);
}
static int mwr(void *ctx, unsigned w, uint32_t off, uint32_t v)
{
    CHECK(ctx == &m);
    access_check(w, off);
    ++m.writes;
    if (w == GP_W_GPUCC) {++m.gpucc_writes; m.gpucc_wr_rb += (unsigned)m.in_rb;}
    if (m.nw < 512) {m.wlog_pa[m.nw] = gp_windows[w].base + off; m.wlog_val[m.nw] = v; ++m.nw;}
    if (w == GP_W_GCC && (off == GPB_GCC_GPU_CFG_AHB || off == GPB_GCC_GPU_MEMNOC_GFX || off == GPB_GCC_DDRSS_GPU_AXI)) {
        branch(w, off, v, 0); return 0;
    }
    if (w == GP_W_GCC && off == GPB_GCC_GPU_SNOC_DVM_GFX) {branch(w, off, v, m.dvm_stuck); return 0;}
    if (w == GP_W_GPUCC && off == GPB_CC_CX_GDSCR) {
        if (!(v & 1u)) {
            R(w, off) = v;
            if (!m.cx_stuck) {R(w, off) |= 0xF8000000u; R(w, GPB_CC_CX_GDS_HW_CTRL) |= 0x80000000u;}
        } else {
            if (m.hw_bit0) R(w, GPB_CC_CX_GDS_HW_CTRL) ^= 1u;
            if (gp_windows[w].base + off == m.ign_pa) return 0;
            if (m.cx_held || m.cx_late) {
                R(w, off) = v;
                if (m.cx_late) m.cx_off_at = m.us + GPB_GDSC_POLL_US + 50;
                return 0;
            }
            R(w, off) = v & ~0xF8000000u;
            R(w, GPB_CC_CX_GDS_HW_CTRL) &= ~0x80000000u;
        }
        return 0;
    }
    if (w == GP_W_GPUCC && (off == GPB_CC_AHB_CLK || off == GPB_CC_CXO_CLK)) {branch(w, off, v, off == GPB_CC_AHB_CLK && m.ahb_stuck); return 0;}
    if (w == GP_W_GPUCC && off == GPB_CC_SMMU_VOTE_CLK) {branch(w, off, v, m.smmu_stuck); return 0;}
    if (w == GP_W_GPUCC && off == GPB_CC_CX_GMU_CLK) {branch(w, off, v, m.gmu_stuck); return 0;}
    if (w == GP_W_GPUCC && off == GPB_CC_GMU_RCGR) {
        uint32_t cmd = v & ~GPB_RCG_ROOT_OFF;
        if (!m.upd_stuck) cmd &= ~GPB_RCG_UPDATE;
        if (!((v & GPB_RCG_ROOT_EN) && !m.rcg_stuck) && !(R(w, GPB_CC_CX_GMU_CLK) & 1u)) cmd |= GPB_RCG_ROOT_OFF;
        if (m.rcg_stuck) cmd |= GPB_RCG_ROOT_OFF;
        R(w, off) = cmd;
        return 0;
    }
    R(w, off) = v;
    return 0;
}
static void mdelay(void *ctx, unsigned us)
{
    CHECK(ctx == &m); m.us += us;
    if (m.cx_off_at && m.us >= m.cx_off_at) {
        m.cx_off_at = 0; R(GP_W_GPUCC, GPB_CC_CX_GDSCR) &= ~0xF8000000u; R(GP_W_GPUCC, GPB_CC_CX_GDS_HW_CTRL) &= ~0x80000000u;
    }
}
static void mintent(void *ctx, const char *line, uint32_t pa)
{
    CHECK(ctx == &m && line && !strncmp(line, "WILL ", 5));
    ++m.intents; m.last_intent = pa;
    if (m.log) fprintf(m.log, "%s\n", line);
}
static void mnote(void *ctx, const char *line) {CHECK(ctx == &m); if (!strncmp(line, "VERDICT ", 8)) snprintf(m.verdict, sizeof m.verdict, "%s", line); if (!strncmp(line, "STEP 0x00000009", 15)) m.in_rb = 1; if (m.late_step && !strncmp(line, m.late_step, 15)) m.late_on = 1; if (m.log) fprintf(m.log, "  %s\n", line);}
static struct {char name[32]; uint32_t v;} vals[256];
static unsigned nvals;
static void mput(void *ctx, const char *name, uint32_t v)
{
    unsigned i, known = 0;
    CHECK(ctx == &m);
    for (i = 0; gp_value_names[i]; ++i) if (!strcmp(gp_value_names[i], name)) known = 1;
    if (!known) {printf("unknown value name %s\n", name); ++m.bad_names;}
    for (i = 0; i < nvals; ++i) if (!strcmp(vals[i].name, name)) {vals[i].v = v; return;}
    CHECK(nvals < 256 && strlen(name) < 32);
    strcpy(vals[nvals].name, name); vals[nvals].v = v; ++nvals;
}
static int got(const char *name, uint32_t *v) {for (unsigned i = 0; i < nvals; ++i) if (!strcmp(vals[i].name, name)) {*v = vals[i].v; return 1;} return 0;}
static uint32_t val(const char *name) {uint32_t v = 0; CHECK(got(name, &v)); return v;}
static const uint8_t *msnap(void *ctx, unsigned w, uint32_t bytes)
{
    CHECK(ctx == &m && w == GP_W_CMDDB && bytes == GPB_CMD_DB_BYTES && m.last_intent == gp_windows[w].base);
    ++m.snapshots;
    return m.db;
}
static const struct gp_io io = {&m, mrd, mwr, mdelay, mintent, mnote, mput, msnap};
#define ALL ((1u << GP_WINDOWS) - 1u)

static void put16(uint8_t *p, unsigned v) {p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8);}
static void put32(uint8_t *p, uint32_t v) {put16(p, v & 0xffff); put16(p + 2, v >> 16);}
/* A cmd-db like pipa's: ARC slave 3 (gfx.lvl 11 levels, mx.lvl 9, cx.lvl 9), BCM slave 5 (MC0, SH0, CN0, ACV). */
static void make_db(void)
{
    static const char *const arc[3] = {"gfx.lvl", "mx.lvl", "cx.lvl"};
    static const unsigned nlv[3] = {11, 9, 9}, top[3] = {416, 416, 416};
    static const char *const bcm[4] = {"MC0", "SH0", "CN0", "ACV"};
    static const uint32_t addr[4] = {0x50000, 0x50004, 0x50074, 0x5007C};
    memset(m.db, 0, sizeof m.db);
    put32(m.db, 1); put32(m.db + 4, GPB_CMD_DB_MAGIC);
    put16(m.db + 8, 3); put16(m.db + 10, 0); put16(m.db + 12, 0x400); put16(m.db + 14, 3);
    put16(m.db + 24, 5); put16(m.db + 26, 0x100); put16(m.db + 28, 0x800); put16(m.db + 30, 4);
    for (unsigned i = 0; i < 3; ++i) {
        uint8_t *e = m.db + GPB_CMD_DB_DATA + 24 * i, *aux = m.db + GPB_CMD_DB_DATA + 0x400 + 32 * i;
        memcpy(e, arc[i], strlen(arc[i]));
        put32(e + 16, 0x30000 + 0x10 * i); put16(e + 20, 2 * nlv[i]); put16(e + 22, 32 * i);
        for (unsigned k = 0; k < nlv[i]; ++k) put16(aux + 2 * k, k + 1 == nlv[i] ? top[i] : 16 * k);
    }
    for (unsigned i = 0; i < 4; ++i) {
        uint8_t *e = m.db + GPB_CMD_DB_DATA + 0x100 + 24 * i;
        memcpy(e, bcm[i], 3); put32(e + 16, addr[i]); put16(e + 20, 4); put16(e + 22, 0);
    }
}

/* The tablet's cold state (j716f / gpu-gap-analysis): cfg_ahb on, CX collapsed 0x00222001, GX off, branches off. */
static void reset_model(int ahb_on)
{
    FILE *log = m.log;
    memset(&m, 0, sizeof m);
    m.log = log;
    nvals = 0;
    R(GP_W_GCC, GPB_GCC_GPU_CFG_AHB) = ahb_on ? 0x80000001u : 0x80000000u;
    R(GP_W_GCC, GPB_GCC_GPU_MEMNOC_GFX) = 0x80000000u;
    R(GP_W_GCC, GPB_GCC_GPU_SNOC_DVM_GFX) = 0x80000000u;
    R(GP_W_GCC, GPB_GCC_GPU_MISC) = 0x3u;
    R(GP_W_GCC, GPB_GCC_DDRSS_GPU_AXI) = 0x80000000u;
    R(GP_W_VOTE, GPB_GCC_PLL_VOTE) = 0x00000001u;                /* another voter's bit stays */
    R(GP_W_GPUCC, GPB_CC_CX_GDSCR) = 0x00222001u;
    R(GP_W_GPUCC, GPB_CC_GX_GDSCR) = 0x00222001u;
    R(GP_W_GPUCC, GP_CC_GX_CFG_GDSCR) = 0x00008000u;
    R(GP_W_GPUCC, GPB_CC_AHB_CLK) = 0x80000000u;
    R(GP_W_GPUCC, GPB_CC_SMMU_VOTE_CLK) = 0x80000000u;
    R(GP_W_GPUCC, GPB_CC_CX_GMU_CLK) = 0x80000000u;
    R(GP_W_GPUCC, GPB_CC_CXO_CLK) = 0x80000000u;
    R(GP_W_GPUCC, GPB_CC_CXO_AON_CLK) = 0x00000000u;
    R(GP_W_GPUCC, GPB_CC_GMU_RCGR) = GPB_RCG_ROOT_OFF;
    R(GP_W_GPUCC, GPB_CC_GMU_RCGR + 4) = 0x00000000u;
    R(GP_W_GPUCC, GPB_CC_PLL1_MODE) = 0x00000000u;
    R(GP_W_SMMU, GPB_SMMU_SCR0) = 0x00230406u;
    R(GP_W_SMMU, GPB_SMMU_ID0) = 0x4C017E06u;
    R(GP_W_SMMU, GPB_SMMU_ID1) = 0x20000005u;
    R(GP_W_SMMU, GPB_SMMU_ID2) = 0x00005511u;
    for (unsigned i = 0; i < 6; ++i) R(GP_W_SMMU, GPB_SMMU_S2CR(i)) = 0x000203FFu;
    R(GP_W_GMU, GPB_GMU_CM3_SYSRESET) = 1;
    R(GP_W_GMU, GPB_GMU_SPTPRAC_PWR_CLK_STATUS) = 0xC0;
    make_db();
}
static void smmu_bus_on(void) {R(GP_W_GCC, GPB_GCC_GPU_MEMNOC_GFX) = 1u; R(GP_W_GCC, GPB_GCC_GPU_SNOC_DVM_GFX) = 1u;}
static void snap_init(void) {for (unsigned w = 0; w <= GP_W_GPUCC; ++w) memcpy(m.init[w], m.w[w], sizeof m.init[w]);}
static int quiet;
static int same_as_init(void)
{
    for (unsigned w = 0; w <= GP_W_GPUCC; ++w)
        for (unsigned i = 0; i < 0x9000 / 4; ++i)
            if (m.init[w][i] != m.w[w][i]) {if (!quiet) printf("  differs: %s +0x%X 0x%08X -> 0x%08X\n", gp_windows[w].name, i * 4, m.init[w][i], m.w[w][i]); return 0;}
    return 1;
}
static int wrote(uint32_t a) {for (unsigned i = 0; i < m.nw; ++i) if (m.wlog_pa[i] == a) return 1; return 0;}

static struct gp_result r;
static unsigned run(unsigned mask, unsigned have)
{
    snap_init();
    gp_run(&io, mask, have, &r);
    CHECK(m.hang == 0);              /* never an access that could SError */
    CHECK(m.intent_miss == 0);       /* every access announced first */
    CHECK(m.bad_names == 0);
    CHECK(r.writes == m.writes);     /* the core counted every write the model saw */
    return r.verdict;
}
static unsigned passed;
static void ok(const char *name)
{
    printf("ok %-58s verdict %u code 0x%02X writes %3u rb %u reads %3u\n", name, r.verdict, r.code, r.writes, r.rb, m.reads);
    ++passed;
}
#define GPUCC_PA(off) ((uint32_t)GPB_GPUCC_BASE + (off))

int main(int argc, char **argv)
{
    if (argc > 1) {m.log = fopen(argv[1], "w"); CHECK(m.log);}

    /* --- mask validation --- */
    CHECK(gp_check_mask(GP_MODE_RO) == 0 && gp_check_mask(GP_MODE_RO_CMDDB) == 0 && gp_check_mask(GP_MODE_RO2) == 0);
    CHECK(gp_check_mask(GP_MODE_CX) == 0 && gp_check_mask(GP_MODE_GMU) == 0 && gp_check_mask(GP_MODE_GMU | GP_B_KEEPON) == 0);
    CHECK(GP_MASK_DEFAULT == GP_MODE_RO && !(GP_MODE_RO2 & GP_B_CMDDB) && !(GP_MODE_CX & GP_B_CMDDB) && !(GP_MODE_GMU & GP_B_CMDDB));
    CHECK(GP_MODE_CX == (GP_B_GCC | GP_B_GPUCC | GP_B_CFGAHB | GP_B_CX | GP_B_SMMU));       /* old 0x3F without bit 4 */
    CHECK(GP_MODE_GMU == (GP_MODE_CX | GP_B_GMUCLK | GP_B_GMURD));                         /* old 0xFF without bit 4 */
    ok("mask table (ro 0x03, ro-cmddb 0x13, ro2 0x23, cx 0x2F, gmu 0xEF)");

    /* --- 1. mask 0x03: reads only, zero writes --- */
    reset_model(1);
    CHECK(run(GP_MODE_RO, ALL) == GP_V_PASS && r.code == 0 && r.writes == 0 && m.writes == 0 && r.rb == GP_RB_NONE);
    CHECK(m.gpucc_reads > 0 && val("L2_CxGdscr") == 0x00222001u && val("L2_Cold") == 1 && val("L1_AhbOn") == 1);
    CHECK(val("L2_GxPollCfg") == 0x00008000u && val("NoSmmu") == 0);
    CHECK(same_as_init());
    ok("ro 0x03: no write at all");
    reset_model(1);
    CHECK(run(GP_MODE_RO2, ALL) == GP_V_PASS && m.writes == 0 && val("L4_Skip") == 1);     /* cold: SMMU clock off -> skip */
    CHECK(val("NoSmmu") == 1 && !strncmp(m.verdict, "VERDICT PASS NOSMMU ", 20));
    ok("ro2 0x23 cold: SMMU skipped (clock off), no write");

    /* --- 2. cfg_ahb = 0 without bit 2: GPUCC never read --- */
    reset_model(0);
    CHECK(run(GP_MODE_RO, ALL) == GP_V_STOP && r.code == GP_S_CFGAHB_OFF && m.gpucc_reads == 0 && m.writes == 0);
    ok("ro 0x03, cfg_ahb off: STOP 0x20, GPUCC not read");
    reset_model(0);
    CHECK(run(GP_MODE_RO2, ALL) == GP_V_STOP && r.code == GP_S_CFGAHB_OFF && m.gpucc_reads == 0 && m.writes == 0);
    ok("ro2 0x23, cfg_ahb off: STOP 0x20, GPUCC/SMMU not read");
    reset_model(0);
    CHECK(run(GP_MODE_RO_CMDDB, ALL) == GP_V_STOP && r.code == GP_S_CFGAHB_OFF && m.gpucc_reads == 0 && m.snapshots == 1);
    CHECK(val("L5_Magic") == GPB_CMD_DB_MAGIC);
    ok("ro-cmddb 0x13, cfg_ahb off: STOP 0x20, cmd-db still read");

    /* --- 3. CX already on: P3 and P6 not written --- */
    for (unsigned ahb = 0; ahb < 2; ++ahb) {
        static const unsigned modes[2] = {GP_MODE_CX, GP_MODE_GMU};
        for (unsigned k = 0; k < 2; ++k) {
            reset_model((int)ahb);
            R(GP_W_GPUCC, GPB_CC_CX_GDSCR) = 0xF8222000u; R(GP_W_GPUCC, GPB_CC_CX_GDS_HW_CTRL) = 0x80000000u;
            CHECK(run(modes[k], ALL) == GP_V_STOP && r.code == GP_S_NOT_COLD && m.gpucc_writes == 0 && r.cold == 0);
            CHECK(ahb ? m.writes == 0 : (m.writes == 2 && r.rb == GP_RB_EQUAL));   /* only cfg_ahb on and back off */
            CHECK(same_as_init());
            CHECK(!got("L6_Sysreset", &(uint32_t){0}));                           /* gate: cx_gmu off -> no GMU read */
            ok(k ? (ahb ? "gmu 0xEF, CX already on: STOP 0x30, no write" : "gmu 0xEF, CX on, cfg_ahb off: only cfg_ahb, restored")
                 : (ahb ? "cx 0x2F, CX already on: STOP 0x30, no write" : "cx 0x2F, CX on, cfg_ahb off: only cfg_ahb, restored"));
        }
    }
    /* CX on with a running SMMU clock: P4 reads, still no P3/P6 write. */
    reset_model(1);
    R(GP_W_GPUCC, GPB_CC_CX_GDSCR) = 0xF8222000u; R(GP_W_GPUCC, GPB_CC_CX_GDS_HW_CTRL) = 0x80000000u;
    R(GP_W_GPUCC, GPB_CC_SMMU_VOTE_CLK) = 0x00000001u; R(GP_W_GPUCC, GPB_CC_AHB_CLK) = 0x00000001u; smmu_bus_on();
    CHECK(run(GP_MODE_GMU, ALL) == GP_V_STOP && r.code == GP_S_NOT_COLD && m.writes == 0 && r.p4_done);
    ok("gmu 0xEF, CX + SMMU clock on (not cold): P4 read, no write");

    /* Review Z3: CX and the SMMU clock run but gpu_cc_ahb is disabled / halted / running by hwcg only: no SMMU access. */
    {
        static const uint32_t ahbv[3] = {0x80000000u, 0x80000001u, 0x00000000u};
        for (unsigned i = 0; i < 3; ++i) {
            reset_model(1);
            R(GP_W_GPUCC, GPB_CC_CX_GDSCR) = 0xF8222000u; R(GP_W_GPUCC, GPB_CC_CX_GDS_HW_CTRL) = 0x80000000u;
            R(GP_W_GPUCC, GPB_CC_SMMU_VOTE_CLK) = 0x00000001u; R(GP_W_GPUCC, GPB_CC_AHB_CLK) = ahbv[i]; smmu_bus_on();
            CHECK(run(GP_MODE_RO2, ALL) == GP_V_PASS && m.writes == 0 && val("L4_Skip") == 1 && val("L4_Gate") == 0x1B && !r.p4_done);
        }
        ok("ro2 0x23, CX + SMMU clock on, gpu_cc_ahb not running: P4 skipped");
        reset_model(1); m.ahb_stuck = 1;
        CHECK(run(GP_MODE_GMU, ALL) == GP_V_STOP && r.code == GP_S_SMMU_SKIP && val("L4_Gate") == 0x1B && !wrote(GPUCC_PA(GPB_CC_GMU_RCGR)));
        CHECK(r.rb == GP_RB_EQUAL && same_as_init());
        ok("gmu 0xEF, gpu_cc_ahb never runs: STOP 0x64 before P6, rollback");
        reset_model(1); m.ahb_stuck = 1;                                       /* review 2 N4 */
        CHECK(run(GP_MODE_CX, ALL) == GP_V_PASS && val("L4_Gate") == 0x1B && val("L4_Skip") == 1 && val("NoSmmu") == 1 && r.rb == GP_RB_EQUAL);
        CHECK(!strncmp(m.verdict, "VERDICT PASS NOSMMU ", 20));
        ok("cx 0x2F, gpu_cc_ahb never runs: PASS NOSMMU, rollback equal");
        /* Review 3 M1: memnoc_gfx disabled / snoc_dvm_gfx disabled, halted, or only un-halted: no SMMU access (ro2). */
        static const struct {uint32_t mn, dv, gate;} bus[5] = {{0x80000000u, 1u, 0x17u}, {0u, 1u, 0x17u}, {1u, 0x80000000u, 0x0Fu},
            {1u, 0x80000001u, 0x0Fu}, {1u, 0u, 0x0Fu}};
        for (unsigned i = 0; i < 6; ++i) {
            reset_model(1);
            R(GP_W_GPUCC, GPB_CC_CX_GDSCR) = 0xF8222000u; R(GP_W_GPUCC, GPB_CC_CX_GDS_HW_CTRL) = 0x80000000u;
            R(GP_W_GPUCC, GPB_CC_SMMU_VOTE_CLK) = 1u; R(GP_W_GPUCC, GPB_CC_AHB_CLK) = 1u;
            if (i < 5) {R(GP_W_GCC, GPB_GCC_GPU_MEMNOC_GFX) = bus[i].mn; R(GP_W_GCC, GPB_GCC_GPU_SNOC_DVM_GFX) = bus[i].dv;}
            else {R(GP_W_GCC, GPB_GCC_GPU_MEMNOC_GFX) = 0x80000001u; R(GP_W_GCC, GPB_GCC_GPU_SNOC_DVM_GFX) = 1u;}   /* voted: bit 31 ignored */
            CHECK(run(GP_MODE_RO2, ALL) == GP_V_PASS && m.writes == 0 && val("L4_Gate") == (i < 5 ? bus[i].gate : 0x1Fu));
            CHECK(r.p4_done == (i == 5) && val("NoSmmu") == (i < 5) && got("L4_Scr0", &(uint32_t){0}) == (i == 5));
        }
        ok("ro2 0x23, memnoc / snoc_dvm not on: P4 skipped; memnoc bit 31 ignored");
        {   /* the model itself: an SMMU read without either branch is a hang */
            uint32_t x;
            for (unsigned i = 0; i < 3; ++i) {
                reset_model(1);
                R(GP_W_GPUCC, GPB_CC_CX_GDS_HW_CTRL) = 0x80000000u; R(GP_W_GPUCC, GPB_CC_SMMU_VOTE_CLK) = 1u; R(GP_W_GPUCC, GPB_CC_AHB_CLK) = 1u;
                smmu_bus_on();
                if (i == 1) R(GP_W_GCC, GPB_GCC_GPU_MEMNOC_GFX) = 0x80000000u;
                if (i == 2) R(GP_W_GCC, GPB_GCC_GPU_SNOC_DVM_GFX) = 0x80000000u;
                CHECK(mrd(&m, GP_W_SMMU, GPB_SMMU_SCR0, &x) == 0 && m.hang == (i ? 1u : 0u));
            }
            ok("model: SMMU read without memnoc or without snoc_dvm counts as a hang");
        }
        for (unsigned k = 0; k < 2; ++k) {
            reset_model((int)k); m.dvm_stuck = 1;
            CHECK(run(k ? GP_MODE_GMU : GP_MODE_CX, ALL) == GP_V_STOP && r.code == GP_S_DVM_TIMEOUT && val("L3_DvmUs") == 500);
            CHECK(!wrote(GPUCC_PA(GPB_CC_SMMU_VOTE_CLK)) && !got("L4_Gate", &(uint32_t){0}) && r.rb == GP_RB_EQUAL && same_as_init());
        }
        ok("cx / gmu, snoc_dvm_gfx never runs: STOP 0x53, rollback, equal");
    }

    /* --- 4. bit 7 without bit 6 and other rejects: nothing touched --- */
    {
        static const unsigned bad[] = {0x80, 0x83, 0xAF, 0x183};
        for (unsigned i = 0; i < sizeof bad / sizeof bad[0]; ++i) {
            reset_model(1);
            CHECK(run(bad[i], ALL) == GP_V_REJECT && r.code == GP_S_BIT7_NO6 && m.reads == 0 && m.writes == 0 && m.intents == 0);
        }
        ok("bit 7 without bit 6 (0x80 0x83 0xAF 0x183): REJECT 0x81, no access");
        static const unsigned dep[] = {0x02, 0x08, 0x29, 0x21, 0x4F, 0x47, 0x101, 0x103};
        for (unsigned i = 0; i < sizeof dep / sizeof dep[0]; ++i) {
            reset_model(1);
            CHECK(run(dep[i], ALL) == GP_V_REJECT && r.code == GP_F_DEPEND && m.reads == 0 && m.writes == 0);
        }
        reset_model(1);
        CHECK(run(0x200, ALL) == GP_V_REJECT && r.code == GP_F_MASK && m.reads == 0);
        reset_model(1);
        CHECK(run(0, ALL) == GP_V_REJECT && r.code == GP_F_MASK && m.reads == 0);
        ok("dependency / unknown-bit masks: REJECT 0xA2 / 0xA0, no access");
    }

    /* --- 5. timeouts: rollback --- */
    reset_model(1); m.cx_stuck = 1;
    CHECK(run(GP_MODE_CX, ALL) == GP_V_STOP && r.code == GP_S_CX_TIMEOUT && r.rb == GP_RB_EQUAL && same_as_init());
    CHECK(val("L3_CxUs") == GPB_GDSC_POLL_US && !wrote(GPUCC_PA(GPB_CC_AHB_CLK)));
    ok("cx 0x2F, CX GDSC never on: STOP 0x51, rollback, before = after");
    reset_model(0); m.cx_stuck = 1;
    CHECK(run(GP_MODE_GMU, ALL) == GP_V_STOP && r.code == GP_S_CX_TIMEOUT && r.rb == GP_RB_EQUAL && same_as_init());
    ok("gmu 0xEF (cfg_ahb off), CX never on: STOP 0x51, rollback, before = after");
    reset_model(1); m.smmu_stuck = 1;
    CHECK(run(GP_MODE_CX, ALL) == GP_V_STOP && r.code == GP_S_SMMU_TIMEOUT && r.rb == GP_RB_EQUAL && same_as_init());
    ok("cx 0x2F, SMMU vote clock never on: STOP 0x52, rollback, before = after");
    reset_model(1); m.rcg_stuck = 1;
    CHECK(run(GP_MODE_GMU, ALL) == GP_V_STOP && r.code == GP_S_P6_TIMEOUT && r.rb == GP_RB_EQUAL && same_as_init());
    CHECK(!wrote(GPUCC_PA(GPB_CC_GMU_RCGR + 4)) && val("L6_WStep") == 2);
    ok("gmu 0xEF, RCG root never on: STOP 0x82 at step 2, cfg untouched, equal");
    reset_model(1); m.gmu_stuck = 1;
    CHECK(run(GP_MODE_GMU, ALL) == GP_V_STOP && r.code == GP_S_P6_TIMEOUT && r.rb == GP_RB_EQUAL && same_as_init());
    CHECK(val("L6_WStep") == 7 && !got("L6_Sysreset", &(uint32_t){0}));
    ok("gmu 0xEF, cx_gmu never runs: STOP 0x82 at step 7, rollback, equal");
    reset_model(1); m.upd_stuck = 1;
    CHECK(run(GP_MODE_GMU, ALL) == GP_V_FAIL && r.stop == GP_S_P6_TIMEOUT && r.code == GP_F_RB_IO && r.rb == GP_RB_IOERR);
    CHECK(R(GP_W_GPUCC, GPB_CC_GMU_RCGR + 4) == 0 && R(GP_W_GPUCC, GPB_CC_CX_GDSCR) == 0x00222001u && R(GP_W_GCC, 4) == 0x80000001u);
    ok("gmu 0xEF, RCG UPDATE stuck: STOP 0x82, rollback reports FAIL 0xB4 honestly");

    /* --- 6. before = after for cx (0x2F) and gmu (0xEF), cfg_ahb off and on --- */
    for (unsigned ahb = 0; ahb < 2; ++ahb) {
        reset_model((int)ahb);
        CHECK(run(GP_MODE_CX, ALL) == GP_V_PASS && r.p3_done && r.p4_done && r.rb == GP_RB_EQUAL && r.rb_diff_n == 0);
        CHECK(val("L3_CxGdscr") == 0xF8222000u && val("L4_Scr0") == 0x00230406u && val("L4_NumSmr") == 6);
        CHECK(same_as_init() && m.writes >= 6);
        CHECK(val("NoSmmu") == 0 && !strncmp(m.verdict, "VERDICT PASS 0x00000000 ", 24));
        CHECK(val("Rb0_CxGdscr") == val("Rb1_CxGdscr") && val("Rb0_CfgAhb") == val("Rb1_CfgAhb"));
        ok(ahb ? "cx 0x2F cold, cfg_ahb on: PASS, before = after" : "cx 0x2F cold, cfg_ahb off: PASS, before = after");
        reset_model((int)ahb);
        if (!ahb && m.log) fprintf(m.log, "=== gmu 0xEF cold, cfg_ahb off: full journal ===\n");
        CHECK(run(GP_MODE_GMU, ALL) == GP_V_PASS && r.p6w_done && r.p6r_done && !r.gmu_alive && r.rb == GP_RB_EQUAL);
        if (!ahb && m.log) fprintf(m.log, "=== end ===\n");
        CHECK(val("L6_Sysreset") == 1 && val("L6_Gate") == 7 && val("L6_GmuRcgCfg") == 0x602 && val("L6_CxGmu") == 0x00000FF1u);
        CHECK((val("L6_Vote") & GPB_GPLL0_VOTES) == GPB_GPLL0_VOTES && R(GP_W_VOTE, 0) == 0x00000001u);
        CHECK(same_as_init());
        ok(ahb ? "gmu 0xEF cold, cfg_ahb on: PASS, before = after" : "gmu 0xEF cold, cfg_ahb off: PASS, before = after");
    }
    /* KeepOn: nothing rolled back after a clean PASS. */
    reset_model(1);
    quiet = 1;
    CHECK(run(GP_MODE_GMU | GP_B_KEEPON, ALL) == GP_V_PASS && r.rb == GP_RB_KEPT && !same_as_init() && cx_on());
    quiet = 0;
    ok("gmu 0x1EF (KeepOn): PASS, left on, no rollback");
    /* KeepOn after a stop still rolls back. */
    reset_model(1); m.gmu_stuck = 1;
    CHECK(run(GP_MODE_GMU | GP_B_KEEPON, ALL) == GP_V_STOP && r.rb == GP_RB_EQUAL && same_as_init());
    ok("gmu 0x1EF with a P6 timeout: rollback anyway");

    /* --- review 2 N2: a bad GCC / vote value stops the run before any write --- */
    {
        static const unsigned modes[5] = {GP_MODE_RO, GP_MODE_RO_CMDDB, GP_MODE_RO2, GP_MODE_CX, GP_MODE_GMU};
        static const uint32_t bad[2] = {0xFFFFFFFFu, 0xDEAD0001u};
        static const struct {unsigned w; uint32_t off;} reg[6] = {{GP_W_GCC, GPB_GCC_GPU_CFG_AHB}, {GP_W_GCC, GPB_GCC_GPU_MEMNOC_GFX},
            {GP_W_GCC, GPB_GCC_GPU_SNOC_DVM_GFX}, {GP_W_GCC, GPB_GCC_GPU_MISC}, {GP_W_GCC, GPB_GCC_DDRSS_GPU_AXI}, {GP_W_VOTE, GPB_GCC_PLL_VOTE}};
        for (unsigned i = 0; i < 60; ++i) {
            unsigned q = i / 10;
            reset_model(1);
            R(reg[q].w, reg[q].off) = bad[i & 1];
            CHECK(run(modes[(i % 10) / 2], ALL) == GP_V_STOP && r.code == GP_S_BADVAL && m.gpucc_reads == 0 && m.writes == 0);
            CHECK(m.snapshots == 0 && val("BadAddr") == gp_windows[reg[q].w].base + reg[q].off);
        }
        ok("bad 0x171004..0x171154 / 0x152000 in P1, 5 modes: STOP 0x90, no GPUCC");
        /* the value goes bad only between P1 and the read-modify-write */
        reset_model(0); m.late_step = "STEP 0x00000002"; m.late_w = GP_W_GCC; m.late_off = GPB_GCC_GPU_CFG_AHB; m.late_v = 0xFFFFFFFFu;
        CHECK(run(GP_MODE_GMU, ALL) == GP_V_STOP && r.code == GP_S_BADVAL && m.writes == 0 && m.gpucc_reads == 0);
        ok("cfg_ahb bad only at its read-modify-write: STOP 0x90, no write");
        reset_model(1); m.late_step = "STEP 0x00000007"; m.late_w = GP_W_VOTE; m.late_off = GPB_GCC_PLL_VOTE; m.late_v = 0xDEAD1234u;
        CHECK(run(GP_MODE_GMU, ALL) == GP_V_FAIL && r.stop == GP_S_BADVAL && r.code == GP_F_RB_IO);   /* "after" is bad too */
        CHECK(!wrote((uint32_t)GPB_GCC_VOTE_PAGE) && !wrote(GPUCC_PA(GPB_CC_GMU_RCGR)) && R(GP_W_GPUCC, GPB_CC_CX_GDSCR) == 0x00222001u && same_as_init());
        ok("0x152000 = 0xDEADxxxx at P6: no vote write, P3 rolled back, FAIL 0xB4");
    }

    /* --- 6a. bad values during the rollback (review Z1): never written back, FAIL 0xB4 --- */
    for (unsigned k = 0; k < 4; ++k) {
        static const unsigned modes[2] = {GP_MODE_CX, GP_MODE_GMU};
        reset_model(0); m.rb_bad[0] = k & 2 ? 0xDEAD0000u : 0xFFFFFFFFu;
        CHECK(run(modes[k & 1], ALL) == GP_V_FAIL && r.code == GP_F_RB_IO && r.rb == GP_RB_IOERR && m.gpucc_wr_rb == 0);
        CHECK((val("BadAddr") & 0xFFFF0000u) == (uint32_t)GPB_GPUCC_BASE && val("Rb1_CxGdscr") == m.rb_bad[0]);
        CHECK(R(GP_W_GCC, GPB_GCC_GPU_CFG_AHB) == 0x80000000u && R(GP_W_VOTE, 0) == 0x00000001u);  /* the GCC part is still put back */
        CHECK(R(GP_W_GCC, GPB_GCC_GPU_MEMNOC_GFX) == 0x80000000u && R(GP_W_GCC, GPB_GCC_DDRSS_GPU_AXI) == 0x80000000u);
    }
    ok("GPUCC 0xFFFFFFFF / 0xDEADxxxx in rollback: no GPUCC write, FAIL 0xB4");
    reset_model(0); m.rb_bad[1] = 0xFFFFFFFFu;
    CHECK(run(GP_MODE_CX, ALL) == GP_V_FAIL && r.code == GP_F_RB_IO && val("BadAddr") == gp_windows[GP_W_GCC].base + GPB_GCC_GPU_CFG_AHB);
    CHECK(R(GP_W_GCC, GPB_GCC_GPU_CFG_AHB) == 1u && R(GP_W_GPUCC, GPB_CC_CX_GDSCR) == 0x00222001u);   /* cfg_ahb left, GPUCC restored */
    ok("GCC 0xFFFFFFFF in rollback: cfg_ahb not written, FAIL 0xB4");

    /* Review 2 N5: a read error is 0xA1 before the rollback and 0xB4 in it; the first failure keeps the Code. */
    reset_model(1); m.rfail_pa = GPUCC_PA(GPB_CC_CX_GDSCR); m.rfail_rb = 1;
    CHECK(run(GP_MODE_CX, ALL) == GP_V_FAIL && r.code == GP_F_RB_IO && r.rb == GP_RB_IOERR && val("IoAddr") == m.rfail_pa);
    ok("read error in the rollback: FAIL 0xB4 (not 0xA1)");
    reset_model(1); m.rfail_pa = gp_windows[GP_W_SMMU].base + GPB_SMMU_ID0;
    CHECK(run(GP_MODE_CX, ALL) == GP_V_FAIL && r.code == GP_F_IO && r.rb == GP_RB_EQUAL && same_as_init());
    ok("read error before the rollback: FAIL 0xA1, rolled back, equal");
    reset_model(1); m.rfail_pa = gp_windows[GP_W_SMMU].base + GPB_SMMU_ID0; m.rb_bad[0] = 0xFFFFFFFFu;
    CHECK(run(GP_MODE_CX, ALL) == GP_V_FAIL && r.code == GP_F_IO && r.rb == GP_RB_IOERR && m.gpucc_wr_rb == 0);
    ok("read error, then a failed rollback: Code 0xA1 (first), Rb 4");

    /* --- 6b. classification of the rollback (review Z2/Z4/Z5) --- */
    for (unsigned k = 0; k < 2; ++k) {                                        /* bit 31 of the voted/hwcg/HALT_DELAY branches floats */
        reset_model(0); m.floats = 1;
        CHECK(run(k ? GP_MODE_GMU : GP_MODE_CX, ALL) == GP_V_PASS && r.rb == GP_RB_EQUAL && r.rb_diff_n == 0);
        CHECK(val("RbFloat") == (k ? 1u << GP_T_CFGAHB | 1u << GP_T_MEMNOC | 1u << GP_T_AXI | 1u << GP_T_CCAHB | 1u << GP_T_SMMUVOTE
                                   : 1u << GP_T_CFGAHB | 1u << GP_T_MEMNOC | 1u << GP_T_CCAHB | 1u << GP_T_SMMUVOTE));
        CHECK(val("Rb0_CcAhb") == 0x80000000u && val("Rb1_CcAhb") == 0u);        /* still logged */
    }
    ok("bit 31 floats on memnoc/axi/smmu vote/cfg_ahb/cc_ahb: PASS, logged");
    {
        static const struct {uint32_t off; unsigned t; const char *rb1;} b[5] = {
            {GPB_CC_AHB_CLK, GP_T_CCAHB, "Rb1_CcAhb"}, {GPB_CC_SMMU_VOTE_CLK, GP_T_SMMUVOTE, "Rb1_SmmuVote"},
            {GPB_CC_CX_GMU_CLK, GP_T_CXGMU, "Rb1_CxGmu"}, {GPB_CC_CXO_CLK, GP_T_CXO, "Rb1_Cxo"},
            {GPB_CC_CX_GDSCR, GP_T_CXGDSCR, "Rb1_CxGdscr"}};
        for (unsigned i = 0; i < 5; ++i) {                                    /* an ignored disable: the control bit stays */
            reset_model(1); m.ign_pa = GPUCC_PA(b[i].off);
            CHECK(run(GP_MODE_GMU, ALL) == GP_V_FAIL && r.code == GP_F_RB_CTL && r.rb == GP_RB_CTL);
            CHECK(val("RbDiffAddr") == GPUCC_PA(b[i].off) && (val("RbDiffXor") & 1u) && val(b[i].rb1) == R(GP_W_GPUCC, b[i].off));
        }
        reset_model(1); m.ign_pa = gp_windows[GP_W_GCC].base + GPB_GCC_GPU_MEMNOC_GFX;
        CHECK(run(GP_MODE_GMU, ALL) == GP_V_FAIL && r.code == GP_F_RB_CTL && val("RbDiffXor") == 1u);
        reset_model(1); m.ign_pa = gp_windows[GP_W_GCC].base + GPB_GCC_GPU_SNOC_DVM_GFX;
        CHECK(run(GP_MODE_CX, ALL) == GP_V_FAIL && r.code == GP_F_RB_CTL && val("RbDiffAddr") == m.ign_pa && val("Rb0_SnocDvm") == 0x80000000u &&
              val("Rb1_SnocDvm") == 1u);
        ok("control bit not restored (7 registers, voted ones too): FAIL 0xB1");
        for (unsigned i = 2; i < 4; ++i) {                                    /* cx_gmu, cxo: bit 31 is judged */
            reset_model(1); m.half_pa = GPUCC_PA(b[i].off);
            CHECK(run(GP_MODE_GMU, ALL) == GP_V_FAIL && r.code == GP_F_RB_STATUS && r.rb == GP_RB_STATUS);
            CHECK(val("RbDiffXor") == 0x80000000u && val("RbDiffN") == 1 && val("RbFloat") == 0);
        }
        reset_model(1); m.half_pa = gp_windows[GP_W_GCC].base + GPB_GCC_GPU_SNOC_DVM_GFX;
        CHECK(run(GP_MODE_CX, ALL) == GP_V_FAIL && r.code == GP_F_RB_STATUS && val("RbDiffAddr") == m.half_pa && val("RbFloat") == 0);
        ok("cx_gmu / cxo / snoc_dvm bit 31 differs: FAIL 0xB2");
    }
    reset_model(1); m.hw_bit0 = 1;
    CHECK(run(GP_MODE_CX, ALL) == GP_V_FAIL && r.code == GP_F_RB_STATUS && val("RbHwCtrl0") == 0 && val("RbHwCtrl1") == 1);
    CHECK(val("RbDiffAddr") == GPUCC_PA(GPB_CC_CX_GDS_HW_CTRL) && val("RbDiffXor") == 1 && val("RbCxOn") == 0);
    ok("gds_hw_ctrl differs (not bit 31): RbHwCtrl0/1, FAIL 0xB2");
    for (unsigned k = 0; k < 2; ++k) {
        reset_model((int)k); m.cx_held = 1;
        CHECK(run(k ? GP_MODE_GMU : GP_MODE_CX, ALL) == GP_V_FAIL && r.code == GP_F_RB_CXON && r.rb == GP_RB_CXON);
        CHECK(val("RbCxTo") == 1 && val("RbCxOn") == 1 && val("RbHwCtrl1") == 0x80000000u && (R(GP_W_GPUCC, GPB_CC_CX_GDSCR) & 1u));
    }
    ok("CX held on by another voter after the collapse: FAIL 0xB3, RbCxTo 1");
    reset_model(1); m.cx_late = 1;
    CHECK(run(GP_MODE_CX, ALL) == GP_V_PASS && r.rb == GP_RB_EQUAL && val("RbCxTo") == 1 && val("RbCxOn") == 0 && same_as_init());
    ok("CX off only after the 2000 us poll: RbCxTo 1, before = after, PASS");

    /* --- 7. writes outside the whitelist are refused before the callback --- */
    {
        struct gp_ctx c;
        reset_model(1);
        m.last_intent = 0;
        gp_ctx_init(&c, &io, GP_MODE_GMU, ALL, &r);
        CHECK(gp_write_checked(&c, GP_W_GPUCC, GPB_CC_GX_GDSCR, 0x00222001u, 0x00222000u) == -2);   /* GX GDSC */
        CHECK(gp_write_checked(&c, GP_W_GPUCC, GPB_CC_CX_GDSCR, 0x00222001u, 0x00222003u) == -2);   /* bit 1 not allowed */
        CHECK(gp_write_checked(&c, GP_W_GPUCC, GPB_CC_GMU_RCGR + 4, 0, 0x00800602u) == -2);         /* bit 23 not allowed */
        CHECK(gp_write_checked(&c, GP_W_GMU, GPB_GMU_CM3_SYSRESET, 1, 0) == -2);                    /* GMU never written */
        CHECK(gp_write_checked(&c, GP_W_SMMU, GPB_SMMU_SCR0, 0x00230406u, 0) == -2);                /* SMMU never written */
        CHECK(gp_write_checked(&c, GP_W_CMDDB, 0, 0, 1) == -2);                                     /* RAM never written */
        CHECK(gp_write_checked(&c, GP_W_GCC, 0x008, 0, 1) == -2);                                   /* neighbour offset */
        CHECK(m.writes == 0 && r.refused == 7 && r.fail == GP_F_WHITELIST);
        gp_ctx_init(&c, &io, GP_MODE_RO, ALL, &r);
        CHECK(gp_write_checked(&c, GP_W_GPUCC, GPB_CC_CX_GDSCR, 0x00222001u, 0x00222000u) == -2);   /* mask has no bit 3 */
        CHECK(gp_write_checked(&c, GP_W_GCC, GPB_GCC_GPU_CFG_AHB, 0x80000000u, 0x80000001u) == -2); /* mask has no bit 2 */
        CHECK(gp_write_checked(&c, GP_W_GCC, GPB_GCC_GPU_SNOC_DVM_GFX, 0x80000000u, 0x80000001u) == -2);  /* no bit 3 */
        CHECK(gp_write_checked(&c, GP_W_GCC, GPB_GCC_GPU_MEMNOC_GFX, 0x80000000u, 0x80000001u) == -2);    /* no bit 3 / 6 */
        gp_ctx_init(&c, &io, GP_MODE_CX, ALL, &r);
        CHECK(gp_write_checked(&c, GP_W_GCC, GPB_GCC_GPU_SNOC_DVM_GFX, 0x80000000u, 0x80000003u) == -2);  /* bit 1 */
        CHECK(gp_write_checked(&c, GP_W_GCC, GPB_GCC_DDRSS_GPU_AXI, 0x80000000u, 0x80000001u) == -2);     /* axi stays bit 6 only */
        CHECK(m.writes == 0);
        gp_ctx_init(&c, &io, GP_B_GCC | GP_B_CFGAHB, ALL, &r);
        m.last_intent = 0;
        CHECK(gp_write_checked(&c, GP_W_GCC, GPB_GCC_GPU_CFG_AHB, 0x80000000u, 0x80000001u) == 0 && m.writes == 1);
        CHECK(m.intent_miss == 0 && m.hang == 0);
        r.verdict = 0; r.code = GP_F_WHITELIST; r.writes = 1; r.rb = 0;
        ok("whitelist: 13 refusals (offset/bits/mask/window), 1 allowed write");
    }

    /* --- 8. SMMU foreign owner: stop before P6 --- */
    reset_model(1);
    R(GP_W_SMMU, GPB_SMMU_SMR(2)) = 0x80000400u;
    CHECK(run(GP_MODE_GMU, ALL) == GP_V_STOP && r.code == GP_S_SMR && val("L4_SmrValid") == 1 && val("L4_SmrFirst") == 2);
    CHECK(!wrote((uint32_t)GPB_GCC_VOTE_PAGE) && !wrote(GPUCC_PA(GPB_CC_GMU_RCGR)) && !wrote(GPUCC_PA(GPB_CC_CX_GMU_CLK)));
    CHECK(!got("L6_WStep", &(uint32_t){0}) && r.rb == GP_RB_EQUAL && same_as_init());
    ok("gmu 0xEF, SMR2 bit 31: STOP 0x62 before P6, P3 rolled back");
    reset_model(1); R(GP_W_SMMU, GPB_SMMU_SCR0) = 0x00230407u;
    CHECK(run(GP_MODE_GMU, ALL) == GP_V_STOP && r.code == GP_S_SCR0 && !wrote(GPUCC_PA(GPB_CC_GMU_RCGR)) && same_as_init());
    ok("gmu 0xEF, sCR0 & 0x407 != 0x406: STOP 0x61 before P6");
    reset_model(1); R(GP_W_SMMU, GPB_SMMU_GFSR) = 0x2u;
    CHECK(run(GP_MODE_GMU, ALL) == GP_V_STOP && r.code == GP_S_GFSR && !wrote(GPUCC_PA(GPB_CC_GMU_RCGR)) && same_as_init());
    ok("gmu 0xEF, sGFSR != 0: STOP 0x63 before P6");

    /* --- other stop conditions --- */
    reset_model(1);
    CHECK(run(GP_MODE_RO, ALL & ~(1u << GP_W_GPUCC)) == GP_V_STOP && r.code == GP_S_NOMAP && m.reads == 0);
    ok("ro 0x03, GPUCC not mapped: STOP 0x10, no access");
    reset_model(1); R(GP_W_GPUCC, GPB_CC_GX_GDSCR) = 0x80222000u;
    CHECK(run(GP_MODE_CX, ALL) == GP_V_STOP && r.code == GP_S_GX_ON && m.writes == 0);
    ok("cx 0x2F, GX on: STOP 0x40, no write");
    reset_model(0); R(GP_W_GPUCC, GPB_CC_GX_GDSCR) = 0x80222000u;
    CHECK(run(GP_MODE_CX, ALL) == GP_V_STOP && r.code == GP_S_GX_ON && m.gpucc_writes == 0 && r.rb == GP_RB_EQUAL && same_as_init());
    ok("cx 0x2F, GX on, cfg_ahb off: cfg_ahb restored, no GPUCC write");
    reset_model(1); R(GP_W_GPUCC, GPB_CC_AHB_CLK) = 0xFFFFFFFFu;
    CHECK(run(GP_MODE_CX, ALL) == GP_V_STOP && r.code == GP_S_BADVAL && m.writes == 0 && val("BadAddr") == GPUCC_PA(GPB_CC_AHB_CLK));
    ok("cx 0x2F, GPUCC reads 0xFFFFFFFF: STOP 0x90, no write");
    reset_model(1); R(GP_W_GPUCC, GPB_CC_PLL1_MODE) = 0xDEAD0001u;
    CHECK(run(GP_MODE_RO, ALL) == GP_V_STOP && r.code == GP_S_BADVAL);
    ok("ro 0x03, GPUCC reads 0xDEADxxxx: STOP 0x90");
    reset_model(1); R(GP_W_GMU, GPB_GMU_CM3_SYSRESET) = 0;
    CHECK(run(GP_MODE_GMU, ALL) == GP_V_STOP && r.code == GP_S_GMU_ALIVE && r.gmu_alive && r.rb == GP_RB_EQUAL && same_as_init());
    ok("gmu 0xEF, CM3_SYSRESET = 0: STOP 0x84 (GMU alive), rollback");
    reset_model(1); R(GP_W_RSCC, GPB_RSCC_SEQ_BUSY_DRV0) = 1;
    CHECK(run(GP_MODE_GMU, ALL) == GP_V_STOP && r.code == GP_S_GMU_ALIVE && same_as_init());
    ok("gmu 0xEF, RSCC_SEQ_BUSY = 1: STOP 0x84, rollback");
    reset_model(1); R(GP_W_GMU, GPB_GMU_CM3_SYSRESET) = 0xFFFFFFFFu;
    CHECK(run(GP_MODE_GMU, ALL) == GP_V_STOP && r.code == GP_S_BADVAL && same_as_init());
    ok("gmu 0xEF, GMU reads 0xFFFFFFFF: STOP 0x90, rollback");

    /* --- cmd-db --- */
    reset_model(1);
    CHECK(run(GP_MODE_RO_CMDDB, ALL) == GP_V_PASS && m.writes == 0 && r.p5_done && val("L5_Magic") == GPB_CMD_DB_MAGIC);
    CHECK(val("L5_Sh0") == 0x50004 && val("L5_Mc0") == 0x50000 && val("L5_Acv") == 0x5007C && val("L5_Cn0") == 0x50074);
    CHECK(val("L5_GfxN") == 11 && val("L5_MxN") == 9 && val("L5_CxN") == 9 && val("L5_GfxTop") == 416 && val("L5_Mismatch") == 0);
    ok("ro-cmddb 0x13: PASS, SH0/MC0/ACV/CN0 and level lists");
    reset_model(1); put32(m.db + 4, 0);
    CHECK(run(GP_MODE_RO_CMDDB, ALL) == GP_V_STOP && r.code == GP_S_CMDDB_MAGIC);
    ok("ro-cmddb 0x13, bad magic: STOP 0x70");
    reset_model(1); put32(m.db + 4, 0);
    CHECK(run(GP_MODE_GMU | GP_B_CMDDB, ALL) == GP_V_STOP && r.code == GP_S_CMDDB_MAGIC && !wrote(GPUCC_PA(GPB_CC_GMU_RCGR)));
    CHECK(r.rb == GP_RB_EQUAL && same_as_init());
    ok("0xFF (gmu + cmd-db), bad magic: STOP 0x70 before P6, rollback");

    if (m.log) fclose(m.log);
    printf("PASS: gpuprobe_core %u tests\n", passed);
    return 0;
}
