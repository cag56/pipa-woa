/*
 * bdf_core.h -- pipasmmu 1.0.0.4 (pipa, SM8250): the BDF->SID table of the PCIe0 wrapper (PARF), read and (armed by hand) written.
 * Plain C, no WDK. The table turns the requester BDF into the SMMU SID: index = crc8(BDF), entry = BDF << 16 | (SID - 0x1C00) << 8 | next.
 * Wanted = what Linux programs for our iommu-map (pcie-qcom.c, qcom_pcie_config_sid_1_9_0): all 0, [0x15] = 0x01000100
 * (01:00.0 -> 0x1C01). The root port (BDF 0) has the value 0 in [0x00]. Own implementation.
 * CFG bit 0 (BYPASS) is never written: only the 256 entries are allowed.
 *
 * PARF without its clocks hangs the SoC, so every phase starts with bdf_clocks() (GCC only, always clocked).
 */
#ifndef PIPA_BDF_CORE_H
#define PIPA_BDF_CORE_H
#include "smmu_core.h"

#define BDF_PARF_PA       0x01C00000u
#define BDF_PARF_SIZE     0x3000u       /* device tree "parf" */
#define BDF_LTSSM         0x1B0u        /* bit 8 = enable, 5:0 = state; 0x111 = enabled and L0 */
#define   BDF_LTSSM_MASK    0x13Fu
#define   BDF_LTSSM_L0      0x111u
#define BDF_TABLE(i)      (0x2000u + 4u * (i))
#define   BDF_N             256u
#define BDF_CFG           0x2C00u
#define   BDF_CFG_BYPASS    0x00000001u
#define BDF_EP_IDX        0x15u
#define BDF_EP_VAL        0x01000100u

#define BDF_GCC_PA        0x00100000u   /* only these registers, read only: */
#define BDF_GCC_BCR       0x6B000u      /* bit 0 = controller in reset */
#define BDF_GCC_GDSCR     0x6B004u      /* bit 31 = PWR_ON, bit 0 = SW_COLLAPSE */
#define BDF_GCC_VOTE      0x52008u      /* bits 0..3 = slv_axi, mstr_axi, cfg_ahb, aux */
#define BDF_NGCC          7u            /* order in r->gcc: GDSCR BCR VOTE CFG_AHB AUX SLV_AXI MSTR_AXI */
#define   BDF_CLK_OFF       0x80000000u
#define   BDF_HW_CTL        0x00000002u

enum {                                  /* 1 = SM_OK: the table is the wanted one */
    BD_E_GDSC  = 0x60,                  /* power domain off or collapsing, or the controller is in reset: PARF not touched */
    BD_E_CLK   = 0x61,                  /* one of the four clocks is off (CLK_OFF) or nobody voted for it: PARF not touched */
    BD_E_LINK  = 0x62,                  /* PARF_LTSSM is not enabled + L0: CFG and table not touched */
    BD_E_ONES  = 0x63,                  /* a register reads all ones */
    BD_E_BYPASS = 0x64,                 /* CFG bit 0 = 1: the table is not used. Not cleared, nothing written */
    BD_V_ZERO  = 0x65,                  /* read: all entries 0 */
    BD_V_OTHER = 0x66,                  /* read: anything else */
    BD_W_MOVED = 0x67,                  /* CFG or table changed between the saving and the write: nothing written */
    BD_W_FAIL  = 0x68,                  /* readback after the write differs: old values are back, verified */
    BD_W_NOTRESTORED = 0x69,            /* after a failed write the old values are NOT (all) back */
    BD_W_BLOCKED = 0x6A,                /* a write outside the whitelist was refused (code bug): rolled back */
    BD_E_NOSAVE = 0x6B,                /* write: the old values could not be put on the disk: nothing written */
    BD_E_HWCTL = 0x6C                   /* write: HW_CTL = 1 in CFG_AHB or SLV_AXI, the clock may gate in the middle: nothing written */
};
/* io->step: flushed breadcrumb before the accesses that follow */
enum {BD_ST_GCC = 10, BD_ST_LTSSM, BD_ST_TABLE, BD_ST_WRITE};

struct bdf_io {
    void *ctx;
    sm_u32 (*gcc)(void *ctx, sm_u32 off);              /* GCC, read only */
    sm_u32 (*rd)(void *ctx, sm_u32 off);               /* PARF */
    void (*wr)(void *ctx, sm_u32 off, sm_u32 v);       /* PARF with a barrier; NULL in a read run */
    void (*step)(void *ctx, sm_u32 step);              /* never between crit(1) and crit(0) */
    int (*save)(void *ctx);                            /* r->tab to the disk, flushed. 1 = certainly there. Called before crit(1) */
    void (*crit)(void *ctx, int enter);
};
struct bdf_rec {
    sm_u32 gcc[BDF_NGCC], ltssm, cfg, dumped, nonzero, verdict;        /* verdict: SM_OK, BD_V_*, BD_E_BYPASS, or the gate */
    sm_u32 tab[BDF_N];                                                 /* old values, saved before any write */
    sm_u32 back[BDF_N], backed;                                        /* readback after the write */
    sm_u32 wres, nwrites, wblocked, rolled, notrestored, bad_idx;      /* notrestored: entries that are not the old ones; BDF_N + 1 = unknown */
};
/* GCC only. SM_OK, BD_E_GDSC or BD_E_CLK. A set HW_CTL bit does not count as "on": CLK_OFF must be 0. */
sm_u32 bdf_clocks(const struct bdf_io *io, struct bdf_rec *r);
sm_u32 bdf_read(const struct bdf_io *io, struct bdf_rec *r);           /* gates, dump, verdict. No writes */
sm_u32 bdf_write(const struct bdf_io *io, struct bdf_rec *r);          /* after bdf_read on the same record */
int bdf_wr_ok(const struct bdf_rec *r, sm_u32 off, sm_u32 v);
int bdf_not_tried(const struct bdf_rec *r);                            /* 1 = nothing was written: the attempt of the boot is not used */
const char *bdf_name(sm_u32 code);
#endif
