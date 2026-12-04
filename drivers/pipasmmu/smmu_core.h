/*
 * smmu_core.h -- pipasmmu 1.0.0.5 (pipa, SM8250): apps SMMU (0x15000000, MMU-500 as SMMUv2), the PCIe0 stream mapping on the display bank.
 * Plain C, no WDK: the kernel wrapper (smmu_drv.c) and the host tests (tests/smmu_core_tests.c) give the callbacks.
 *
 * 1.0.0.5 = minimal access set (maintainer decision; the UEFI image r11-halt hung in S11 before its first write). The only registers
 * this code can reach, in every mode (enforced by sm_rd_ok and sm_wr_ok):
 *   read  ID0, ID1, SMR(i) and S2CR(i) for i < NUMSMRG, SCTLR of the one bank that the display stream 0x820 uses
 *   write S2CR and SMR of the two chosen free entries
 * No sCR0, no CBAR/CBA2R (GR1), no other register of that bank, no other bank, no GICD. Removed code, not a switch. So VA64, FSR and the CBAR
 * type of the bank are UNKNOWN here, and the caller has to confirm that (va_ok). "New context bank" (cbmode 0) needs those reads: removed.
 * Own implementation.
 * Register layout: ARM IHI0062D and Linux arm-smmu.h names. All offsets are relative to SM_BASE.
 */
#ifndef PIPA_SMMU_CORE_H
#define PIPA_SMMU_CORE_H

typedef unsigned int sm_u32;            /* 32 bit on LLP64 and LP64 */

#define SM_BASE            0x15000000u
#define SM_WINDOW          0x000D0000u  /* base firmware RegisterMap "SMMU"; nothing outside is ever touched */
#define SM_SID_RP          0x1C00u      /* RID 0x000 */
#define SM_SID_EP          0x1C01u      /* RID 0x100 */
#define SM_SID_DISP        0x820u       /* MDSS: its bank is the one the firmware left running */

#define SM_ID0             0x020u
#define   SM_ID0_SMS         0x08000000u
#define SM_ID1             0x024u
#define SM_SMR(i)          (0x800u + 4u * (i))
#define   SM_SMR_VALID       0x80000000u
#define SM_S2CR(i)         (0xC00u + 4u * (i))
#define   SM_S2_TYPE(v)      (((v) >> 16) & 3u)   /* 0 TRANS, 1 BYPASS, 2 FAULT */
#define   SM_S2_MASK         0x000300FFu          /* TYPE | CBNDX: what must read back */
#define SM_CB_SCTLR        0x000u
#define   SM_SCTLR_M         0x00000001u
#define   SM_SCTLR_CFCFG     0x00000080u
#define   SM_SCTLR_PLAIN     0x000001E0u          /* CFRE CFIE CFCFG HUPCF: the bits that do not change addresses or attributes */
#define SM_NEW_SMR(sid)    (SM_SMR_VALID | (sid))  /* mask 0 */

#define SM_MAX_SMR  128u
#define SM_MAX_CB   128u
#define SM_NOTREAD  0xFFFFFFFFu

/* cbmode of sm_write */
#define SM_CB_NEW      0u               /* a new context bank: removed in 1.0.0.5 (it reads foreign banks), always refused */
#define SM_CB_DISPLAY  1u               /* use the bank of 0x820; no CB, CBAR or CBA2R register is ever written */

/* r->note: facts about the bank of 0x820 when our SIDs use it. Text only, changes no result. 0x04 and 0x08 belonged to 1.0.0.2 .. 1.0.0.4. */
#define SM_N_DISPLAY   0x01u            /* the CB of our SIDs is the one of 0x820 */
#define SM_N_STALL     0x02u            /* CFCFG = 1: a context fault stalls the stream, with HUPCF = 0 the whole bank (display too) */
#define SM_N_ATTR      0x10u            /* SCTLR has bits outside SM_SCTLR_PLAIN: attribute overrides act also with M = 0 */
#define SM_N_USERS     0x20u            /* more TRANS SMRs than 0x820 and ours use the bank */
#define SM_N_UNKNOWN   0x40u            /* VA64, FSR, CBAR type and TTBR of the bank are not read: always set together with SM_N_DISPLAY */

/* Result codes. 1 = good. Evaluation 0x2x/0x3x, write 0x4x/0x5x, wrapper 0x8x.
 * Retired, never to be used again: 0x21 CLIENTPD, 0x28, 0x29, 0x2B, 0x2C, 0x2F, 0x42, 0x44, 0x4E (their registers are no longer read). */
enum {
    SM_NONE = 0, SM_OK = 1,
    SM_E_LAYOUT   = 0x20,               /* unknown layout or 0xFFFFFFFF in ID0/ID1: tables not used */
    SM_E_NOSMR    = 0x22,               /* a SID has no valid SMR */
    SM_E_MULTI    = 0x23,               /* a SID has more than one valid SMR */
    SM_E_WIDE     = 0x24,               /* the SMR is not exactly 0x80001C00 / 0x80001C01 (a mask: covers other SIDs too) */
    SM_E_TYPE     = 0x25,               /* S2CR is not TRANS */
    SM_E_TWOCB    = 0x26,               /* the two SIDs point at different context banks */
    SM_E_CBRANGE  = 0x27,               /* CB >= NUMCB, or a stage 2 only CB, or its page is outside the window */
    SM_E_SCTLR    = 0x2A,               /* SCTLR.M = 1: the display bank translates */
    SM_E_UNSTABLE = 0x2D,               /* the second pass over SMR/S2CR differs from the first, a value is all ones, or a read was blocked */
    SM_E_S2EXTRA  = 0x2E,               /* S2CR has bits outside CBNDX: the marker contract (v2) wants 0x000000XX */
    SM_E_VAUNK    = 0x30,               /* all that is read is good, but VA64 is unknown and va_ok was not given: no marker */
    SM_E_CRUMB    = 0x31,               /* the breadcrumb could not be put on the disk: stopped before the access it announces */
    SM_E_NOTDISP  = 0x32,               /* our SIDs use a bank that is not the display's one: never read here, so no verdict and no marker */
    SM_W_EXISTS   = 0x40,               /* a valid SMR already matches a SID: nothing written */
    SM_W_NOFREE   = 0x41,
    SM_W_MOVED    = 0x43,               /* something changed between the selection and a write; rolled back if anything was written */
    SM_W_SMR      = 0x45,               /* SMR readback -> rolled back */
    SM_W_S2TYPE   = 0x46,               /* after the S2CR write it is neither ours nor the old value nor FAULT: the SMR is not made valid -> rolled back */
    SM_W_S2CR     = 0x47,               /* S2CR readback -> rolled back */
    SM_W_FINAL    = 0x48,               /* SCTLR of the display bank changed after the first write -> rolled back */
    SM_W_BLOCKED  = 0x49,               /* an access outside the whitelists was refused (code bug) -> rolled back */
    SM_W_FOREIGN  = 0x4A,               /* after a write an SMR/S2CR that is not ours differs -> rolled back */
    SM_W_NODISP   = 0x4B,               /* not exactly one valid SMR matches 0x820, or its S2CR is not TRANS */
    SM_W_DISPCB   = 0x4C,               /* the display bank is out of range or M = 1 */
    SM_W_MODE     = 0x4D,               /* cbmode is not SM_CB_DISPLAY */
    SM_W_CRUMB    = 0x4F,               /* the breadcrumb before a write could not be put on the disk: not written, rolled back if anything was */
    SM_W_COVFAULT = 0x50,               /* a valid SMR matches a SID but its S2CR is FAULT: nothing written */
    SM_W_OLDS2    = 0x51                /* the free entry that has to be taken has S2CR type BYPASS or 3: a rollback could not write it back: nothing written */
};

/* Steps reported through io->step together with the register that is accessed next. 3 and 4 have another meaning than before 1.0.0.5. */
enum {SM_ST_GR0 = 1, SM_ST_SMR = 2, SM_ST_S2CR = 3, SM_ST_SCTLR = 4, SM_ST_TABLE2 = 6, SM_ST_SELECT = 7, SM_ST_WRITE = 8, SM_ST_DONE = 9};

struct sm_io {
    void *ctx;
    sm_u32 (*rd)(void *ctx, sm_u32 off);
    void (*wr)(void *ctx, sm_u32 off, sm_u32 v);       /* ends with dsb sy; NULL in a read run */
    /* The breadcrumb: step and offset on the disk (flushed) before the access. 1 = certainly there; 0 = the core stops.
     * PASSIVE_LEVEL, never called between crit(1) and crit(0). SM_ST_SCTLR: the wrapper also maps the page of that offset. */
    int (*step)(void *ctx, sm_u32 step, sm_u32 off);
    void (*crit)(void *ctx, int enter);                /* the wrapper raises to DISPATCH_LEVEL */
};

struct sm_sme {sm_u32 idx, smr_old, s2_old, smr_new, s2_mid, s2_new, smr_back, s2_back, did, sid;};  /* did: 1 SMR written, 2 S2CR written */

struct sm_rec {
    sm_u32 id0, id1, n, numcb, nums2cb, pg, numpage;
    sm_u32 smr[SM_MAX_SMR], s2cr[SM_MAX_SMR];          /* during a write: the state that is expected now */
    sm_u32 nid, nsmr, ns2;                             /* how many of ID0/ID1, smr[], s2cr[] were really read; the rest of the record means nothing */
    sm_u32 nvalid, layout_ok, unstable, nocrumb, rblocked, va_ok;
    sm_u32 sid_idx[2], sid_cnt[2];                     /* [0] 0x1C00, [1] 0x1C01 */
    sm_u32 cb;                                         /* CB of our SIDs (0x1C00 first), SM_NOTREAD = none */
    sm_u32 disp_cnt, disp_idx, disp_cb;                /* valid SMRs that match 0x820; the bank if the first is TRANS */
    sm_u32 sctlr, sctlr_ok;                            /* SCTLR of disp_cb; the only bank register that exists for this code */
    sm_u32 free_first, free_idx, skip_s2;              /* first VALID = 0 entry; the one that we take (the same, never the last index); free entries whose S2CR is not FAULT (information) */
    sm_u32 note;                                       /* SM_N_*, set by sm_eval */
    sm_u32 eval;                                       /* result of sm_eval */
    /* write part */
    sm_u32 cbmode, wres, wcb, wsctlr, wdiff, wblocked, nwrites, rolled, notrestored, cb_kept;
    struct sm_sme e[2];                                /* write order: 0x1C00, 0x1C01; idx SM_NOTREAD = this SID is not written */
};

/* Reads everything (no writes possible: io->wr is not used), then sm_eval. va_ok = 1: somebody accepted that VA64, FSR and CBAR are unknown. */
sm_u32 sm_read(const struct sm_io *io, struct sm_rec *r, sm_u32 va_ok);
/* Pure function over a record: SM_OK or the first SM_E_* reason. */
sm_u32 sm_eval(struct sm_rec *r);
/* After sm_read on the same record. Creates the missing SMRs or changes nothing. Returns r->wres. */
sm_u32 sm_write(const struct sm_io *io, struct sm_rec *r, sm_u32 cbmode);
/* Verdict over the display bank (pure): SM_OK, SM_W_NODISP, SM_W_DISPCB; SM_NONE = SCTLR was not read. */
sm_u32 sm_disp_eval(const struct sm_rec *r);
/* 1 = this result of sm_write is a refusal over the display bank before the first write: it does not use up the one write attempt of the boot. */
int sm_not_tried(const struct sm_rec *r);
/* The whitelists. Every access of the core goes through them; exported only for the host tests. */
int sm_rd_ok(const struct sm_rec *r, sm_u32 off);
int sm_wr_ok(const struct sm_rec *r, sm_u32 off, sm_u32 v);
const char *sm_name(sm_u32 code);

/* Rules of the write run about other services (the wrapper enumerates Services; pure, tested on the host). */
enum {SM_SVC_NONE = 0, SM_SVC_SMMU, SM_SVC_WLAN};
/* name: UTF-16, n characters. "pipasmmu" = ours (NONE); "smmu" anywhere or "pipapwr" = SMMU; starts with "qcwlan" = WLAN. */
int sm_svc_class(const unsigned short *name, sm_u32 n);
/* 1 = this qcwlan service does not stand in the way: Start was read and is 4 (disabled). There is no bypass. */
int sm_wlan_start_ok(int have_start, sm_u32 start);
#endif
