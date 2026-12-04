/*
 * gpuprobe_core.h -- pipagpuprobe 1a (pipa, SM8250, Adreno 650): levels, gates, write whitelist and rollback in plain C.
 * No WDK dependency: the KMDF wrapper (gpuprobe_kmdf.c) and the host tests (tests/gpuprobe_core_tests.c) give the
 * callbacks. Spec: probe plan 1a + verification notes (review Z1-Z7).
 * Offsets come from vendor/unixnu/pipa/GpuPowerBoard.h (BSD-2-Clause-Patent), which names their Linux sources.
 */
#ifndef PIPA_GPUPROBE_CORE_H
#define PIPA_GPUPROBE_CORE_H
#include <stdint.h>
#include <stddef.h>

/* Physical windows (MmMapIoSpaceEx, PAGE_NOCACHE; cmd-db read-only). The GMU window is 0x26000 (review Z3): it ends
 * where GPUCC starts. The RSCC window is its first page only (1a reads 0x010 and 0x404). */
enum {GP_W_GCC = 0, GP_W_VOTE, GP_W_GPUCC, GP_W_SMMU, GP_W_GMU, GP_W_RSCC, GP_W_CMDDB, GP_WINDOWS};
struct gp_window {uint32_t base; uint32_t bytes; int readonly; const char *name;};
extern const struct gp_window gp_windows[GP_WINDOWS];

/* Parameters\RunMask bits. */
#define GP_B_GCC     (1u << 0)   /* P1 read GCC */
#define GP_B_GPUCC   (1u << 1)   /* P2 read GPUCC (only with cfg_ahb on) */
#define GP_B_CFGAHB  (1u << 2)   /* write: gcc_gpu_cfg_ahb enable */
#define GP_B_CX      (1u << 3)   /* P3 write: CX GDSC, gpu_cc_ahb, SMMU vote */
#define GP_B_CMDDB   (1u << 4)   /* P5 read cmd-db RAM (explicit mode only) */
#define GP_B_SMMU    (1u << 5)   /* P4 read SMMU GR0 */
#define GP_B_GMUCLK  (1u << 6)   /* P6 write: GMU clocks */
#define GP_B_GMURD   (1u << 7)   /* P6 read GMU/RSCC (needs bit 6 in the mask) */
#define GP_B_KEEPON  (1u << 8)   /* keep what was turned on (no rollback) after a clean PASS */
#define GP_MASK_VALID 0x1FFu
#define GP_MASK_DEFAULT 0x03u
/* g1a-run.cmd modes. cmd-db (bit 4) is only in ro-cmddb (review Z2), so the old 0x33/0x3F/0xFF lose bit 4. */
#define GP_MODE_RO       0x03u
#define GP_MODE_RO_CMDDB 0x13u
#define GP_MODE_RO2      0x23u
#define GP_MODE_CX       0x2Fu
#define GP_MODE_GMU      0xEFu

/* Verdict (registry Verdict). */
#define GP_V_PASS   1u
#define GP_V_STOP   2u
#define GP_V_FAIL   3u
#define GP_V_REJECT 4u

/* GX CFG_GDSCR = GDSCR + 4 (0x3D91010): the register Linux polls for the GX GDSC (gdsc.c POLL_CFG_GDSCR, gpucc-sm8250.c gx_gdsc):
 * bit 16 power-up complete, bit 15 power-down complete. Not in GpuPowerBoard.h. Read and logged only. */
#define GP_CC_GX_CFG_GDSCR 0x1010u

/* Stop / failure codes (registry Stop and Code): high nibble = stop condition 1..9 of the spec, A = failure, B = rollback. */
#define GP_S_NOMAP        0x10u  /* 1: a needed window was not mapped -> nothing touched */
#define GP_S_CFGAHB_OFF   0x20u  /* 2: cfg_ahb off and bit 2 not allowed -> GPUCC not read */
#define GP_S_CFGAHB_FAIL  0x21u  /* 2: cfg_ahb write did not read back enabled */
#define GP_S_NOT_COLD     0x30u  /* 3: CX already on -> P3/P6 not written */
#define GP_S_GX_ON        0x40u  /* 4: GX on -> no writes */
#define GP_S_CX_TIMEOUT   0x51u  /* 5: P3 CX GDSC poll timeout -> rollback */
#define GP_S_SMMU_TIMEOUT 0x52u  /* 5: P3 SMMU vote clock poll timeout -> rollback */
#define GP_S_DVM_TIMEOUT  0x53u  /* 5: P3 gcc_gpu_snoc_dvm_gfx poll timeout -> rollback */
#define GP_S_SCR0         0x61u  /* 6: sCR0 & 0x407 != 0x406 */
#define GP_S_SMR          0x62u  /* 6: an SMR with bit 31 (foreign owner) */
#define GP_S_GFSR         0x63u  /* 6: sGFSR != 0 */
#define GP_S_SMMU_SKIP    0x64u  /* 6: P4 not done, P6 requested */
#define GP_S_CMDDB_MAGIC  0x70u  /* 7: cmd-db magic wrong -> no P6 */
#define GP_S_BIT7_NO6     0x81u  /* 8: mask bit 7 without bit 6 (reject) */
#define GP_S_P6_TIMEOUT   0x82u  /* 8: P6 poll timeout -> rollback */
#define GP_S_GMU_GATE     0x83u  /* 8: GMU/RSCC read gate (hw_ctrl bit 31 = 1, cx_gmu/ahb bit 31 = 0) not met */
#define GP_S_GMU_ALIVE    0x84u  /* 8: CM3_SYSRESET != 1 or HFI_CTRL_STATUS bit 0 or RSCC_SEQ_BUSY -> GMU alive */
#define GP_S_BADVAL       0x90u  /* 9: 0xFFFFFFFF or 0xDEADxxxx from any window (GCC and the vote page too) */
#define GP_F_MASK         0xA0u  /* reject: unknown mask bits */
#define GP_F_IO           0xA1u  /* read/write callback error before the rollback (in the rollback: GP_F_RB_IO) */
#define GP_F_DEPEND       0xA2u  /* reject: bit dependency (see gp_check_mask) */
#define GP_F_WHITELIST    0xA3u  /* a write outside the whitelist / its bits / its mask bit -> refused */
#define GP_F_DISARM       0xA4u  /* wrapper: RunMask = 0 not written / not flushed (ZwFlushKey) / not read back -> no run, no MMIO */
#define GP_F_EARLY        0xA5u  /* wrapper: RunMask found armed less than 180 s after the start of Windows -> disarmed, no run, no MMIO */
#define GP_F_RB_CTL       0xB1u  /* rollback: a control (whitelisted) bit differs from "before" */
#define GP_F_RB_STATUS    0xB2u  /* rollback: only status bits differ (bit 31 of the voted/hwcg branches is not compared) */
#define GP_F_RB_CXON      0xB3u  /* rollback: CX was off before and is still on after (VOTABLE: another voter?) */
#define GP_F_RB_IO        0xB4u  /* rollback: a write refused / failed, a bad value (not written back), or an RCG poll timed out */

/* Rollback result (registry Rb). */
#define GP_RB_NONE   0u   /* nothing was written */
#define GP_RB_EQUAL  1u
#define GP_RB_CTL    2u
#define GP_RB_STATUS 3u
#define GP_RB_IOERR  4u
#define GP_RB_KEPT   5u   /* KeepOn after a clean PASS */
#define GP_RB_CXON   6u   /* CX still on */

struct gp_io {
    void *ctx;
    int (*read32)(void *ctx, unsigned win, uint32_t off, uint32_t *out);      /* 0 = ok */
    int (*write32)(void *ctx, unsigned win, uint32_t off, uint32_t value);    /* 0 = ok */
    void (*delay_us)(void *ctx, unsigned us);
    /* BEFORE every access: registry Intent + ZwFlushKey, then the "WILL ..." line in the file + ZwFlushBuffersFile. */
    void (*intent)(void *ctx, const char *line, uint32_t pa);
    void (*note)(void *ctx, const char *line);                                /* file only (values, steps) */
    void (*put)(void *ctx, const char *name, uint32_t value);                 /* registry REG_DWORD */
    /* A private copy of a read-only window (cmd-db), read with aligned 32-bit loads; NULL on failure. */
    const uint8_t *(*snapshot)(void *ctx, unsigned win, uint32_t bytes);
};

/* Write whitelist: the only (window, offset) pairs that may be written, the bits that may change, and the mask bits that
 * allow it. Anything else is refused before the callback is called. `floats` = status bits that may differ after the rollback
 * (bit 31 of branches that other voters or hardware clock gating drive, and of the HALT_DELAY branch): logged, not judged. */
struct gp_wl {unsigned win; uint32_t off; uint32_t bits; unsigned need; const char *name; uint32_t floats;};
enum {GP_T_CFGAHB = 0, GP_T_MEMNOC, GP_T_AXI, GP_T_VOTE, GP_T_CXGDSCR, GP_T_CCAHB, GP_T_SMMUVOTE, GP_T_RCGCMD, GP_T_RCGCFG,
      GP_T_CXGMU, GP_T_CXO, GP_T_SNOCDVM /* last: the RbFloat bits of the others stay */, GP_TRACKED};
extern const struct gp_wl gp_whitelist[GP_TRACKED];

struct gp_track {uint32_t orig, changed, before, after; uint8_t touched, have_before, have_after;};

struct gp_result {
    unsigned mask, need, have;
    unsigned verdict, code, stop, fail, step, rb;
    unsigned writes, refused, io_error, halted, writes_blocked;
    unsigned no_smmu;                                   /* bit 5 asked, P4 not done (registry NoSmmu): a PASS is "PASS NOSMMU" */
    unsigned cold, cx_on, gx_on, ahb_on, gpucc_ok, p3_done, p4_done, p5_done, p6w_done, p6r_done, gmu_alive;
    uint32_t hwctrl_before, hwctrl_after; uint8_t have_hw_before, have_hw_after;
    uint32_t rb_float;                                  /* GP_T_* bitmask: only the not-judged bit 31 differed */
    uint32_t rb_diff_off, rb_diff_xor, rb_diff_n; unsigned rb_diff_win;
};

struct gp_ctx {
    const struct gp_io *io;
    struct gp_result *r;
    struct gp_track t[GP_TRACKED];
    int in_rollback;
};

/* 0 = acceptable; else the reject code (GP_F_MASK, GP_S_BIT7_NO6, GP_F_DEPEND). */
unsigned gp_check_mask(unsigned mask);
/* Bitmask of windows (1 << GP_W_*) the mask needs mapped. */
unsigned gp_windows_needed(unsigned mask);
/* One run: validation, levels P1..P6, rollback, "before = after". `have` = mapped windows. Returns r->verdict. */
unsigned gp_run(const struct gp_io *io, unsigned mask, unsigned have, struct gp_result *r);
/* The checked write path (the only caller of io->write32); exposed for the whitelist tests. 0 = written. */
void gp_ctx_init(struct gp_ctx *c, const struct gp_io *io, unsigned mask, unsigned have, struct gp_result *r);
int gp_write_checked(struct gp_ctx *c, unsigned win, uint32_t off, uint32_t cur, uint32_t value);
/* Every registry value name gp_run may put (the wrapper deletes them at the start of a run). NULL-terminated. */
extern const char *const gp_value_names[];
#endif
