/** @file
  PipaPcieDxe - UEFI-D3 for Xiaomi Pad 6 (pipa, SM8250): bring up PCIe0 (QCA6390 17cb:1101 on bus 1)
  with the Linux v7.1 sequence (pcie-qcom.c qcom_pcie_host_init / ops_1_9_0, phy-qcom-qmp-pcie.c
  sm8250 gen3x1, pcie-designware-host.c), so that Windows gets an initialised PCIe0.

  Runs once at ReadyToBoot. Steps (each one is a separate function, separately switchable):
    S0  map MMIO in the GCD if missing + read-only snapshot (GCC, TLMM)       [never writes hardware]
    S1  one RPMh ACTIVE command set: ldoa5/ldoa9 (PHY) + enable smpa4/5/6, smpc8 (QCA6390)
    S2  TLMM: PERST# (79) out low = asserted, CLKREQ# (80) pci_e0, WAKE# (81) input
    S3  GDSC pcie_0 on, RCG aux 19.2 MHz / refgen 100 MHz, all PCIe0 + PHY branch clocks   -> D3a
    S4  PCIe0 BCR toggle + PARF init (qcom_pcie_init_2_7_0)                       [PARF only after S3]
    S5  PHY BCR toggle + QMP init table + start, wait PHYSTATUS                    -> D3b
    S6  QCA6390 WLAN_EN (20) high + 60 ms (pwrseq-qcom-wcn.c pwup_delay:235-240)
    S7  unconditional 100 ms (PCIE_T_PVPERL, qcom_pcie_perst_deassert():313) after S6, i.e. >= 160 ms
        after WLAN_EN high as in Linux; PERST# deassert + DBI root-port setup (dw_pcie_setup_rc)
    S8  LTSSM enable, wait DLLLA (<= 900 ms), +100 ms                             -> D3c
    S9  iATU CFG0 (shift mode) for bus 1 at 0x60100000 + 1:1 MEM window 0x60300000/0x3D00000,
        read 17cb:1101; ECAM blocker for bus 0 only with PIPA_PCIE_BLOCKER=1           -> D3d
    S10 SMMU audit, read only: sCR0, ID0, SMR/S2CR for SID 0x1C00/0x1C01 (always, after S0)
    S11 SMMU bypass for those SIDs: OFF unless built with PIPA_PCIE_SMMU_BYPASS=1|2|3|4|5|6|7|8.
        =1 (D3dsmmu, r3): only rewrites S2CR of SMRs that already match and whose whole matched set lies in
           0x1C00..0x1C7F; S2CR TYPE=BYPASS, CBNDX=0 (as Linux). Never creates an SMR.
        =2 (D3e, r4): CREATES one SMR id 0x1C00 mask 0x1 (= exactly {0x1C00, 0x1C01}) + S2CR BYPASS in the
           highest SMR index whose VALID bit reads 0, only if no valid SMR matches 0x1C00/0x1C01 (fresh
           rescan), reads both back and rolls back (SMR first) if either differs. Touches nothing else.
        =3 (r5, S11 v3): as =2; if the SMR took but S2CR BYPASS read back as FAULT (QHEE "bypass quirk",
           arm-smmu-qcom.c qcom_smmu_cfg_probe():470-497), emulate bypass like Linux: a FREE context bank
           (SCTLR.M=0 and no valid SMR translating through it; NUMCB-1 down to NUMCB-8) gets SCTLR=0 and
           CBAR TYPE=S1_TRANS_S2_BYPASS, then our S2CR = TYPE TRANS, CBNDX = that CB. All read back; any
           difference -> SMR, S2CR (FAULT re-requested as BYPASS, as qcom_smmu_write_s2cr), CBAR, SCTLR restored.
        =4 (r8, reserve image): context bank FIRST, S2CR BYPASS is never probed. A free CB (same rule as =3 plus
           FSR = 0) gets CBA2R = VA64, CBAR 0x0001F000, TCR/TTBR0/TTBR1/MAIR0/MAIR1 = 0, SCTLR 0x60 (CFRE|CFIE,
           terminate, M=0); then S2CR = TRANS -> CB, and only then SMR valid. See S11CbDirect(). Status v8.
        =5 (r9): diagnostic SMR writes with VALID=0 in index N-1 and N-2 (written back at once), then the CB of =4, then
           two exact SMRs (0x1C01, 0x1C00, mask 0) in the two LOWEST free indices, never N-1; per SID: SMR, then S2CR =
           TRANS -> CB. Readback gates: see Cb5Diff(). S2CR BYPASS is never written. See StepS11SmmuPair(). v9.
        =6 (r10): no context bank of our own. The SMR that routes the display (SID 0x820, S2CR TRANS) names a bank with
           SCTLR.M=0 that the firmware already uses; per SID S2CR = TRANS -> that bank, then SMR (exact, lowest free index,
           never N-1). The bank itself is only read (CBA2R/FSR/... -> status). See Disp6(). Status v10.
        =7 (r11): =6 plus S9b (read only: the BDF->SID table, see StepS9bBdfSid()); Smmu5Wr() also checks the chosen index and the
           exact value; without PIPA_PCIE_HALT a bank with CBA2R.VA64=0 is refused before the first write. Status v11.
        =8 (r12, only with PIPA_PCIE_HALT=1): =7 with S11 reduced to the minimal access set: per SID ID0, ID1, all SMR/S2CR, SCTLR of the
           display bank, then S2CR, SMR and their readback. No other bank or bank register, no GR1, no GICD. Every access is named on the
           screen, with a pause, BEFORE it happens. See Route8(). Status v12.
        =8 with PIPA_PCIE_SMMU8_WIN=1 and no HALT (r12w, boots on): the same S11 plus one more full SMR/S2CR scan after both pairs, see
           FinalScan8(); S12 (PCI0) only if both SIDs were created and that scan is clean. Status v13.
        Which SID the DMA of the endpoint carries without config_sid_1_9_0 (pcie-qcom.c:1078-1147; done here only by a PIPA_PCIE_BDF_WRITE=1 build, r13) is NOT proven:
        it depends on the BDF->SID table that S9b reads. Linux expects 0x1C00 for the root port and 0x1C01 for the endpoint.
    S12 (r6, D3f) only with PIPA_D3F_SSDT/PIPA_D3F_OEMID and S9 OK: RP header type 0x01 + LTSSM L0 gate, then
        SSDT PIPAPCI0 (ACPI v30, PipaPci0Ssdt.h) via EFI_ACPI_TABLE_PROTOCOL, then FADT OemId "QCOM  " ->
        "NXPMX6" in place + FADT checksum; both read back through RSDP -> XSDT. S11 is not a gate (reported).
        S9 also reads EP cfg 0x04/0x2C and the MSI/MSI-X capability (read only; BLOCKER=0 builds).
  DWC iMSI-RX is never programmed (only read back), so MSI writes reach the GIC MSI Frame of D1.

  Switches (r3: build flags ONLY; the driver never touches any file system, neither reads nor writes):
    PIPA_PCIE_MAX_STEP (0..9)  last step of the ladder (D3a 3, D3b 5, D3c 8, D3d 9)
    PIPA_PCIE_VOTE_L16A        also vote ldoa16 in S1
    PIPA_PCIE_BLOCKER          S9 programs the ECAM blocker for bus 0 (default 0 = off)
    PIPA_PCIE_PROBE_MIRROR     S9 reads bus0/bus1 dev1 mirrors (risk of SError: DO-NOT-RUN images)
    PIPA_PCIE_SMMU_BYPASS      S11 runs: 1 = rewrite existing S2CR (D3dsmmu), 2 = create SMR (D3e r4),
                               3 = create SMR, context-bank fallback on the QHEE quirk (D3e r5)
                               4 = create SMR through a context bank at once, no S2CR BYPASS probe (r8)
                               5 = two exact SMRs, lowest free index, SMR before S2CR, SMR diagnostic (r9)
                               6 = two exact SMRs routed to the display context bank, S2CR before SMR (r10)
                               7 = 6 + S9b BDF->SID table read + stricter write filter + VA64=0 refused unless HALT (r11)
                               8 = minimal S11, every access printed before it happens, HALT builds only (r12)
    PIPA_PCIE_SMMU8_WIN        1 = mode 8 without HALT (r12w), only with SMMU_BYPASS=8 HALT=0 PROBE=0; default 0 = refused
    PIPA_PCIE_BDF_WRITE        1 = S9b also writes the BDF->SID table, before S10 (r13), only with SMMU8_WIN=1 BLOCKER=0; default 0 = r12w.
                               S10/S11/S12 then need BDF_OK; see BdfWrite9b(). Status v14.
    PIPA_D3F_SSDT / _OEMID     r6 S12: install SSDT PIPAPCI0 / patch FADT OemId (need MAX_STEP 9, BLOCKER 0, PROBE 0)
    PIPA_D3F_OSC0              r7: embed ACPI v30b (_OSC CTRL &= 0) instead of v30 (fallback image osc0)
    PIPA_PCIE_HALT             after the last step: print the full summary and STOP (no ResetSystem,
                               no boot); the maintainer photographs the screen and holds the power key
  Defaults (PipaRtcPkg.dsc and below): halt off, blocker off, SMMU bypass off, probe off.
  Progress: a line on the UEFI console (gST->ConOut) before and after every step, and the volatile
  variable "PipaPcieStatus" (BS|RT, NOT non-volatile) updated before and after every step.
  Decoders: tools/pciestatus.py (bytes), pciestatus.ps1 (Windows, reads the variable).
  Every poll has a timeout. Unbounded: RpmhDxe churn_all (S1, as in D2) and the deliberate HALT loop.

  Copyright (c) 2026 cag56
  SPDX-License-Identifier: MIT
**/

#include <Uefi.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DxeServicesTableLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiRuntimeServicesTableLib.h>
#include <Library/UefiLib.h>
#include <Protocol/AcpiTable.h>
#include <Guid/Acpi.h>
#include <IndustryStandard/Acpi.h>
#include "../PipaVregDxe/PipaQcomRpmh.h"
#include "PipaPcieRegs.h"
#include "PipaPciePhyTbl.h"
#ifndef PIPA_D3F_OSC0
#define PIPA_D3F_OSC0  0
#endif
#if PIPA_D3F_OSC0 != 0
#include "PipaPci0SsdtOsc0.h"                   // r7: mPipaPci0Ssdt = ACPI v30b (v30 with _OSC CTRL &= 0), 566 B
#define D3F_SSDT_NAME  "v30b (_OSC 0)"
#else
#include "PipaPci0Ssdt.h"                       // r6: mPipaPci0Ssdt = ACPI v30 SSDT PIPAPCI0 (D3f), 567 B
#define D3F_SSDT_NAME  "v30"
#endif

#ifndef PIPA_PCIE_MAX_STEP
#define PIPA_PCIE_MAX_STEP  3
#endif
#ifndef PIPA_PCIE_VOTE_L16A
#define PIPA_PCIE_VOTE_L16A  0
#endif
#ifndef PIPA_PCIE_BLOCKER
#define PIPA_PCIE_BLOCKER  0
#endif
#ifndef PIPA_PCIE_SMMU_BYPASS
#define PIPA_PCIE_SMMU_BYPASS  0
#endif
#if PIPA_PCIE_SMMU_BYPASS > 8
  #error "PIPA_PCIE_SMMU_BYPASS: 0..8"
#endif
// Revision strings and status version: modes 0..3 must build to exactly the r7 binary, mode 4 to r8, mode 5 to r9, mode 6 to r10
// (bit-identical .efi).
#ifndef PIPA_PCIE_SMMU8_WIN
#define PIPA_PCIE_SMMU8_WIN  0
#endif
#ifndef PIPA_PCIE_BDF_WRITE
#define PIPA_PCIE_BDF_WRITE  0
#endif
#if PIPA_PCIE_BDF_WRITE != 0
#define PIPA_PCIE_REV      L"r13"
#define PIPA_PCIE_STATUS_V 14
#elif PIPA_PCIE_SMMU8_WIN != 0
#define PIPA_PCIE_REV      L"r12w"
#define PIPA_PCIE_STATUS_V 13
#elif PIPA_PCIE_SMMU_BYPASS == 8
#define PIPA_PCIE_REV      L"r12"
#define PIPA_PCIE_STATUS_V 12
#elif PIPA_PCIE_SMMU_BYPASS == 7
#define PIPA_PCIE_REV      L"r11"
#define PIPA_PCIE_STATUS_V 11
#elif PIPA_PCIE_SMMU_BYPASS == 6
#define PIPA_PCIE_REV      L"r10"
#define PIPA_PCIE_STATUS_V 10
#elif PIPA_PCIE_SMMU_BYPASS == 5
#define PIPA_PCIE_REV      L"r9"
#define PIPA_PCIE_STATUS_V 9
#elif PIPA_PCIE_SMMU_BYPASS == 4
#define PIPA_PCIE_REV      L"r8"
#define S11_WANT_TXT       L"(want TYPE 0 TRANS)"
#define PIPA_PCIE_STATUS_V 8
#else
#define PIPA_PCIE_REV      L"r7"
#define S11_WANT_TXT       L"(want TYPE 1 BYPASS)"
#define PIPA_PCIE_STATUS_V 7
#endif
#ifndef PIPA_PCIE_PROBE_MIRROR
#define PIPA_PCIE_PROBE_MIRROR  0
#endif
#ifndef PIPA_PCIE_HALT
#define PIPA_PCIE_HALT  0
#endif
#if (PIPA_PCIE_SMMU8_WIN == 0) && (PIPA_PCIE_SMMU_BYPASS == 8) && ((PIPA_PCIE_HALT == 0) || (PIPA_PCIE_PROBE_MIRROR != 0))
  #error "PIPA_PCIE_SMMU_BYPASS=8 is a diagnostic: PIPA_PCIE_HALT=1 and PIPA_PCIE_PROBE_MIRROR=0 only"
#endif
#if (PIPA_PCIE_SMMU8_WIN != 0) && \
    ((PIPA_PCIE_SMMU8_WIN != 1) || (PIPA_PCIE_SMMU_BYPASS != 8) || (PIPA_PCIE_HALT != 0) || (PIPA_PCIE_PROBE_MIRROR != 0))
  #error "PIPA_PCIE_SMMU8_WIN=1 needs PIPA_PCIE_SMMU_BYPASS=8 PIPA_PCIE_HALT=0 PIPA_PCIE_PROBE_MIRROR=0"
#endif
#if (PIPA_PCIE_BDF_WRITE != 0) && ((PIPA_PCIE_BDF_WRITE != 1) || (PIPA_PCIE_SMMU8_WIN != 1) || (PIPA_PCIE_BLOCKER != 0))
  #error "PIPA_PCIE_BDF_WRITE=1 needs PIPA_PCIE_SMMU8_WIN=1 PIPA_PCIE_BLOCKER=0"
#endif
#ifndef PIPA_D3F_SSDT
#define PIPA_D3F_SSDT  0
#endif
#ifndef PIPA_D3F_OEMID
#define PIPA_D3F_OEMID  0
#endif
#if (PIPA_D3F_SSDT != 0) || (PIPA_D3F_OEMID != 0)
  #if (PIPA_PCIE_BLOCKER != 0) || (PIPA_PCIE_PROBE_MIRROR != 0)
    #error "D3f stores its results in the BLOCKER/PROBE status slots: build it with BLOCKER=0 and PROBE_MIRROR=0"
  #endif
  #if PIPA_PCIE_MAX_STEP < 9
    #error "D3f needs S9 (EP 01:00.0 read): PIPA_PCIE_MAX_STEP=9"
  #endif
#endif
#if (PIPA_D3F_OSC0 != 0) && (PIPA_D3F_SSDT == 0)
  #error "PIPA_D3F_OSC0 selects the SSDT variant: it needs PIPA_D3F_SSDT=1"
#endif

#define STATUS_ATTRIBUTES  (EFI_VARIABLE_BOOTSERVICE_ACCESS | EFI_VARIABLE_RUNTIME_ACCESS)
#define NSTEPS             10

// Step results
#define R_NOT_RUN     0x00
#define R_OK          0x01
#define R_DISABLED    0x02     // above the max step
#define R_SKIPPED     0x03     // a previous step failed
#define R_IN_PROGRESS 0x04     // breadcrumb (left in the variable / on screen if the step hangs)
#define R_NO_MMIO     0x10
#define R_TIMEOUT     0x11
#define R_NO_PROTO    0x12
#define R_BAD_REV     0x13
#define R_BAD_ADDR    0x14
#define R_RPMH_ERR    0x15
#define R_NO_LINK     0x16
#define R_BAD_ID      0x17
#define R_ATU_ERR     0x18
#define R_CLK_STUCK   0x19
#define R_SMMU_QUIRK  0x1A
#define R_SMMU_EXISTS 0x1B     // S11 v2: a valid SMR already matches 0x1C00/0x1C01: nothing created
#define R_SMMU_NOFREE 0x1C     // S11 v2: no SMR index with VALID=0
#define R_SMMU_REJECT 0x1D     // S11 v2: SMR did not read back as written (rolled back)
#define R_SMMU_NOCB   0x1E     // S11 v3: quirk, but no free context bank for the fallback (rolled back)
#define R_SMMU_CBFAIL 0x1F     // S11 v3: CB fallback written, readback differed (rolled back)
// r6 (status v6): D3f (S12) results, RunCounter byte 0. R_OK = everything this build asked for was done.
#define R_D3F_HDR     0x20     // RP header type (DBI+0x0E) not 0x01 (bit7 multi-function or not a bridge): nothing done
#define R_D3F_LINK    0x21     // PARF_LTSSM no longer enabled+L0 (0x111) right before D3f: nothing done
#define R_D3F_NOACPI  0x22     // no EFI_ACPI_TABLE_PROTOCOL, or no ACPI 2.0 RSDP/XSDT in the system table
#define R_D3F_INSTALL 0x23     // InstallAcpiTable() failed (SSDT not installed, FADT left alone)
#define R_D3F_RDBACK  0x24     // SSDT installed but not found byte-identical with checksum 0 in the XSDT
#define R_D3F_NOFADT  0x25     // FACP not in the XSDT, or its checksum is bad before the patch: FADT left alone
#define R_D3F_OEMID   0x26     // FADT OemId neither "QCOM  " nor "NXPMX6": FADT left alone
#define R_D3F_FADTSUM 0x27     // FADT written but OemId/checksum readback differs
#define R_D3F_EXISTS  0x28     // an SSDT PIPAPCI0 is already in the XSDT: not installed twice; r7: FADT still made NXPMX6
#define R_D3F_EPMF    0x29     // r7: EP 01:00.0 header type (cfg 0x0E) has bit7 multi-function: nothing done
#if PIPA_PCIE_SMMU_BYPASS >= 5
#define R_SMMU_DIAG   0x2A     // r9 S11: a diagnostic SMR (N-1/N-2, VALID=0) did not go back to its old value: nothing created
#define R_SMMU_S2CR   0x2B     // r9 S11: S2CR did not read back as TRANS -> our CB (rolled back)
#define R_SMMU_FINAL  0x2C     // r9 S11: the final readback of everything differs (rolled back)
#endif
#if PIPA_PCIE_SMMU_BYPASS >= 6
#define R_SMMU_NODISP 0x2D     // r10 S11: not exactly one valid SMR covers SID 0x820, or its S2CR is not TRANS: nothing written
#define R_SMMU_DISPCB 0x2E     // r10 S11: the display bank is not usable (index, SCTLR.M=1, CBAR TYPE not 1/3, FSR fault): nothing written
#endif
#if PIPA_PCIE_SMMU_BYPASS == 7
#define R_SMMU_VA32   0x2F     // r11 S11 (not in PIPA_PCIE_HALT builds): the bank our SIDs would use has CBA2R.VA64=0: nothing written
#endif
#if PIPA_PCIE_SMMU_BYPASS == 8
#define R_SMMU_MOVED  0x30     // r12 S11: the scan for 0x1C01 differs from the one for 0x1C00: nothing written for 0x1C01, 0x1C00 rolled back
#endif
#if PIPA_PCIE_BDF_WRITE != 0       // r13 S9b: refused, nothing written: 0x31..0x38
#define R_BDF_GDSC     0x31    // GDSCR not PWR_ON or collapsing, or the controller BCR is asserted
#define R_BDF_CLK      0x32    // cfg_ahb, aux, slv_axi or mstr_axi: CLK_OFF = 1, or neither a vote nor the enable bit
#define R_BDF_HWCTL    0x33    // HW_CTL = 1 in CFG_AHB or SLV_AXI: the clock may gate in the middle
#define R_BDF_LINK     0x34    // PARF_LTSSM is not enabled + L0
#define R_BDF_CFG      0x35    // CFG bit 0 = 1 or all ones (CFG is never written)
#define R_BDF_EP       0x36    // EP command register: BME = 1 or all ones
#define R_BDF_ONES     0x37    // a table entry reads all ones
#define R_BDF_MOVED    0x38    // CFG or the table changed between two reads
#define R_BDF_RESTORED 0x39    // written, readback differs, all 256 old values are back (verified)
#define R_BDF_NOTREST  0x3A    // written, readback differs, old values NOT all back, or no clocks: boot stopped
#define R_BDF_BLOCKED  0x3B    // the write filter refused something (code bug): boot stopped
#endif

// Flags
// r3 (status version 3): no file switches. Bits 0,1,3,5,18,19 are unused (were pcie-off, pcie-max,
// pcie-noblk, log too short, pcie-nosmmu, pcie-blk); bits 2/4/15 changed meaning (see pciestatus.py).
#define FL_HALT_BUILD   BIT2   // PIPA_PCIE_HALT=1 build: stops after the summary
#define FL_CONOUT       BIT4   // gST->ConOut present: progress printed on the console
#define FL_L16A         BIT6
#define FL_BLOCKER      BIT7
#define FL_BLOCKER_OK   BIT8   // PCIE_ECAM_BLOCKER_EN read back as set
#define FL_SHIFT_OK     BIT9   // ATU CFG shift mode read back as set
#define FL_ATU_FALLBACK BIT10  // non-shift 4 KiB CFG0 window used for the read
#define FL_GDSC_WAS_ON  BIT11
#define FL_PROBE_MIRROR BIT12
#define FL_RPMH_REDUND  BIT13
#define FL_HALT_DONE    BIT14  // reached the halt loop
#define FL_SMMU_BUILD   BIT15  // PIPA_PCIE_SMMU_BYPASS=1 build: S11 allowed
#define FL_SMMU_QUIRK   BIT16  // S2CR BYPASS did not read back (arm-smmu-qcom.c:478-490 "bypass quirk")
#define FL_MEM_ATU_OK   BIT17
#define FL_SMMU_EXIDS   BIT20  // sCR0.EXIDENABLE=1: SMR layout differs (VALID in S2CR), S11 refuses
#define FL_SMMU_WIDE    BIT21  // a matching SMR covers SIDs outside 0x1C00..0x1C7F: S11 leaves it alone
#define FL_SMMU_PRIO    BIT22  // a valid SMR covers the priority SID 0x1C00
#define FL_SMMU_CREATE_BUILD BIT18  // r4 (v4): PIPA_PCIE_SMMU_BYPASS=2 build, S11 creates an SMR
#define FL_SMMU_CREATED BIT23  // r4: S11 created SMR + S2CR BYPASS and both read back as written
#define FL_SMMU_ROLLBACK BIT24 // r4: S11 wrote, readback differed, old SMR/S2CR written back
#define FL_CUREL_MASK   (BIT0 | BIT1)  // r5 (v5): CurrentEL of this driver (1 = EL1, i.e. under a hypervisor)
#define FL_SMMU_CB_BUILD BIT19 // r5: PIPA_PCIE_SMMU_BYPASS=3 build, context-bank fallback allowed
#define FL_SMMU_VIA_CB  BIT25  // r5: CREATED through the context-bank fallback (S2CR TRANS -> CB with M=0)
#define FL_SMMU_SMR_IGNORED BIT26  // r5: SMR read back unchanged (= old) after the write: write ignored
#define FL_SMMU_CB_WRITTEN BIT27   // r5: CB SCTLR/CBAR were written (restored again if rolled back)
#define FL_EP_CFG       BIT3   // r6 (v6): EP cfg 0x04/0x2C + MSI/MSI-X capability read in S9 (Blk[0..3], BLOCKER=0)
#define FL_D3F_SSDT_BUILD  BIT5    // r6: PIPA_D3F_SSDT=1 build
#define FL_D3F_OEMID_BUILD BIT28   // r6: PIPA_D3F_OEMID=1 build
#define FL_D3F_SSDT_OK  BIT29  // r6: SSDT PIPAPCI0 installed and read back byte-identical from the XSDT
#define FL_D3F_OEMID_OK BIT30  // r6: FADT OemId reads "NXPMX6" with checksum 0 (patched now, or already so)
#define FL_D3F_SKIPPED  BIT31  // r6: D3f built in, but a gate (S9, header type, LTSSM) stopped it: nothing written

// S11 v2 (r4) uses slot 3 of the SMMU arrays (S10 leaves all 4 slots empty, otherwise S11 v2 refuses):
//   SmmuMatch[3] = BIT31 | BIT30 | index, SmmuSmr[2] = SMR before (VALID must be 0), SmmuSmr[3] = SMR after,
//   SmmuS2cr[3] = S2CR before, SmmuS2crAfter[3] = S2CR after. SmmuNumSmr = NUMSMRG | valid SMRs << 16.
// r5 (v5), only when slot 3 has BIT30 (slots 0..2 are free then, S10 found no match):
//   SmmuS2cr[0] = BIT31 | CB (CB chosen) | BIT30 (CB written), SmmuS2crAfter[0] = S2CR after the TRANS write,
//   SmmuS2cr[1]/SmmuS2crAfter[1] = CB SCTLR before/after, SmmuS2cr[2]/SmmuS2crAfter[2] = CBAR before/after,
//   SmmuSmr[0]/SmmuSmr[1] = S2CR/SMR read back after a rollback. Probe[0] = SMMU ID1 (S10, PROBE_MIRROR=0).
// r6 (v6): after a rollback with FL_SMMU_CB_WRITTEN: SmmuMatch[1] = CBAR, SmmuMatch[2] = CB SCTLR read back
//   (slots 1..2 are free in the create path: S10 found no match, SmmuMatch[0] stays 0).
// r6 (v6) S9 extras (FL_EP_CFG, BLOCKER=0 only): Blk[0] = EP cfg 0x04 (command | status << 16),
//   Blk[1] = EP cfg 0x2C (subsystem vendor | subsystem id << 16; qcwlan6800 INF wants 0x010817CB),
//   Blk[2] = MSI cap offset | MSI-X cap offset << 16 (0 = absent), Blk[3] = MSI cap dword 0 (Message Control in 31:16).
// r6 (v6) D3f (S12; D3f builds force BLOCKER=0 and PROBE_MIRROR=0):
//   RunCounter = result | RP header type << 8 | FADT checksum before << 16 | after << 24,
//   Probe[1] = SSDT TableKey (low 32 bits), RpIdAfterBlk = FADT OemId bytes 0..3 read back ("NXPM" = 0x4d50584e),
//   EpIdAfterBlk = SSDT readback: length | XSDT index (14 bits) << 16 | BIT30 when the SSDT was uninstalled again
//   (rollback) | BIT31 when byte-identical with checksum 0
//   (R_D3F_LINK: EpIdAfterBlk = the PARF_LTSSM value read). Install error: Probe[1] = BIT31 | low byte of EFI_STATUS.
// r7 (v7, same fields): RunCounter byte 0 stays R_IN_PROGRESS (0x04) while S12 runs; R_D3F_EPMF 0x29; R_D3F_EXISTS
//   keeps the found SSDT in EpIdAfterBlk (no BIT31) and still patches the FADT (FL_D3F_OEMID_OK); a rollback clears
//   BIT31. SSDT length 567 = v30, 566 = v30b (PIPA_D3F_OSC0).
// r8 (v8, mode 4 only): 64 bytes appended (Cb4*). Slot use as v7 with these differences: SmmuS2crAfter[3] = S2CR read right
//   after the SMR became valid (no BYPASS was ever written), SmmuS2crAfter[0] = final S2CR, FL_SMMU_CB_BUILD = mode 3 or 4,
//   FL_SMMU_QUIRK is never set (the quirk is not probed).
#define CB4_SMR_WRITTEN BIT8    // Cb4Info: the SMR was written (S2CR had read back as TRANS -> our CB, or FAULT)
#define CB4_S2CR_WRITTEN BIT10  // Cb4Info: the CB read back correctly and S2CR was written (else Cb4S2crPre is not valid)
#define CB4_S2CR_AGAIN  BIT9    // Cb4Info: S2CR was written a second time after the SMR became valid
// r9 (v9, mode 5 only): the v8 tail is kept (Cb4S2crPre = GICD_TYPER, 0 = not read) and 660 bytes are appended (S5*). Slot use as v8 for the
//   first SID (0x1C01): SmmuMatch[3] index, SmmuSmr[2]/[3] SMR before/after, SmmuS2cr[3] S2CR before, SmmuS2crAfter[3] =
//   S2CR with the SMR valid and S2CR not yet written, SmmuS2crAfter[0] final, SmmuSmr[1]/[0] SMR/S2CR after a rollback.
#define S5_LAYOUT_OK    BIT8    // S5Info: sCR0/ID0/ID1/GCD gates passed
#define S5_DIAG_DONE    BIT9    // S5Info: the SMR diagnostic ran
#define S5_CB_SET       BIT10   // S5Info: the CB passed its readback gates
#define S5_CB_KEPT      BIT11   // S5Info: rollback left the CB configured (a valid SMR still translates through it)
#define S5_DIAG_STUCK   BIT13   // S5Info: a diagnostic SMR is not back at its old value (VALID=0, inert): only reported
#define S5_WR_BLOCKED   BIT12   // S5Info: a write outside the SMMU window or an S2CR BYPASS write was refused (code bug)
#define S5D_WRITTEN     BIT31   // S5Diag[d][0]: test value written (and the old value written back)
#define S5D_WASVALID    BIT30   // S5Diag[d][0]: VALID was 1: entry skipped
#define S5D_TOOK        BIT29   // S5Diag[d][0]: test value read back
#define S5D_STUCK       BIT28   // S5Diag[d][0]: not back at the old value
#define S5F_DIAG        1       // S5Fail bits 7:0 = stage; bit 8 = which SID (0: 0x1C01, 1: 0x1C00)
#define S5X_FATAL       0x003CU // Cb4Diff bits that are gates as a whole: TTBR0/1 (bits 2..5)
#define S5X_CBAR        BIT8    // Cb4Diff: CBAR differs (gate: TYPE 1 or 3)
#define S5X_SCTLR       BIT9    // Cb4Diff: SCTLR differs (gate: M = 0, CFCFG = 0)
#define S5X_S2CR0       BIT10   // Cb4Diff: S2CR of the first/second SID has bits outside TYPE|CBNDX set (warning)
#define S5F_CB          2       // a CB readback gate failed (Cb4Diff bits 0..7 = mCb4Reg, 8 CBAR, 9 SCTLR)
#define S5F_MOVED       3       // SMR/S2CR of the chosen index changed between selection and write
#define S5F_SMR         4       // SMR readback differs
#define S5F_S2TYPE      5       // S2CR no longer FAULT once the SMR was valid (before our S2CR write)
#define S5F_S2CR        6       // S2CR readback differs from TRANS -> CB
#define S5F_FINAL       7       // final readback differs
#define S5F_NOTRESTORED BIT31   // S5Fail: after the rollback at least one register is not back at its old value
#define S5M_INDEX       0       // S5Sme[k][]: BIT31 | BIT30 SMR written | BIT29 S2CR written | index
#define S5M_SMR_OLD     1
#define S5M_SMR_NEW     2
#define S5M_S2_OLD      3
#define S5M_S2_MID      4       // S2CR with the SMR valid, before our S2CR write
#define S5M_S2_NEW      5
#define S5M_SMR_BACK    6
#define S5M_S2_BACK     7
// r10 (v10, mode 6 only): v9 layout + 100 bytes (S6*). Unused in mode 6: Cb4* except Cb4S2crPre (GICD_TYPER) and Cb4Diff bits 10/11,
//   S5Diag, the S11 slots SmmuMatch[3] etc. S5Sme[0] = SID 0x1C00, S5Sme[1] = SID 0x1C01 (r9: the other way round); S5M_S2_MID = S2CR
//   after our S2CR write, before the SMR write.
#define S6_CB_READ      BIT0    // S6Info: S6Disp[S6D_SCTLR..] were read
#define S6_VA64         BIT1    // S6Info: CBA2R.VA64 = 1. If 0, DMA above 4 GiB faults even with M = 0 (IHI0062D Table 3-1)
#define S6_FSR_FAULT    BIT2    // S6Info: FSR of the bank already holds a fault (before S11)
#define S6_CFCFG        BIT3    // S6Info: SCTLR.CFCFG = 1: a context fault stalls the stream
#define S6_CB_CHANGED   BIT4    // S6Info: SCTLR, CBAR or CBA2R of the bank differ after S11 (this driver never writes them)
#define S6_COVERED      BIT5    // S6Info: both SIDs were already routed without translation: nothing written, R_OK
#define S6_VA32         BIT6    // S6Info: the bank our SIDs would use (display, or the one already covering them) has VA64 = 0: not fit for
                                // Wi-Fi with RAM above 4 GiB. pipasmmu 1.0.0.2 gives no marker for it (0x2F). The mapping is made anyway.
#define S6D_INDEX       0       // S6Disp[]: BIT31 | number of valid SMRs covering 0x820 << 8 | index of the first one
#define S6D_SMR         1
#define S6D_S2CR        2
#define S6D_SCTLR       3       // S6After[0..3] = SCTLR, CBAR, CBA2R, FSR once more after S11
#define S6D_CBAR        4
#define S6D_CBA2R       5
#define S6D_FSR         6
#define S6D_TCR         7
#define S6D_TTBR0       8       // lo, hi
#define S6C_INDEX       0       // S6Cover[k]: BIT31 | BIT30 usable as is | number of matching valid SMRs << 8 | first index; 0 = no match
#define S6C_SMR         1
#define S6C_S2CR        2
#define S6C_SCTLR       3       // of the bank that SMR routes to (0xFFFFFFFF = not read)
#define S6C_CBA2R       4
// r11 (v11, mode 7 only): v10 layout + 88 bytes (S7*): BDF->SID table of the PCIe0 wrapper, read only (S9b).
#define S7_DONE         BIT8    // S7Info: CFG and all 256 entries were read. Bits 7:0 = result of S9b (R_*)
#define S7_BDF_OK       BIT9    // S7Info: CFG bit 0 = 0, [0x15] = BDF_TO_SID_EP, everything else 0 (= what Linux programs)
#define S7_BDF_ZERO     BIT10   // S7Info: CFG bit 0 = 0 and all entries 0 (ambiguous: not known which SID the endpoint then gets)
#define S7_BDF_OTHER    BIT11   // S7Info: anything else (also CFG bit 0 = 1)
#define S7_BDF_BYPASS   BIT12   // S7Info: CFG bit 0 (BDF_TO_SID_BYPASS) = 1
// r12 (v12, mode 8 only): v11 layout + 24 bytes (S8*). S6Cover[K][S6C_INDEX] BIT30 = one valid SMR with S2CR not FAULT: taken as routed, no
//   write for that SID (its bank is not read). S6Info: only S6_COVERED = both SIDs were like that. What S11 of mode 8 does not read is 0xFFFFFFFF (S8_NOT_READ), never 0:
//   S5Sme[][S5M_S2_MID], S6Disp[S6D_CBAR..], S6After, S6Cover[][S6C_SCTLR/CBA2R]. Not used (0): Cb4* except Cb4Diff bits 10/11 (so
//   Cb4S2crPre = 0: GICD_TYPER not read), S5Cb, S5Diag. S5Map[0]/[2] = VALID / S2CR not FAULT in the scan for SID 0x1C00, [1]/[3] in
//   the scan for 0x1C01 (before its write); S5Diff = entries that differ between these two scans (expected: the first SID's own index).
#define S8_NOT_READ     0xFFFFFFFFU
#define S8_SCTLR        BIT1    // S8Info: SCTLR of the display bank was read (S6Disp[S6D_SCTLR])
#define S8_BLOCKED      BIT4    // S8Info: the access filter refused an address or a value (code bug): no such access was made
#define S8_PAUSE_US     25000   // between the line that names an access and the access
// r12w (v13, only PIPA_PCIE_SMMU8_WIN=1): v12 layout + 52 bytes (Sw*). FL_SMMU_CREATED is set only if scan 3 is clean.
#define SW_SCAN_DONE    BIT0    // SwInfo: scan 3 (all SMR/S2CR after the last write) was made
#define SW_SCAN_OK      BIT1    // SwInfo: our entries are exactly ours, no other entry that is valid in scan 2 or 3 has changed
#define SW_NO_PCI0      BIT2    // SwInfo: S12 not run (no SSDT, FADT untouched) because S11 is not a clean CREATED of both SIDs
#define SW_STOPPED      BIT3    // SwInfo: the boot was stopped after S11 (see Incomplete8()), no OS
#define SW_KEPT         BIT4    // SwInfo, << K: rollback did not write SMR/S2CR of mSid5[K], its SMR read valid and not ours just before
#define SW_PHOTO_S      15      // the verdicts stay on the screen that long before the boot goes on
                                // SwInfo bits 15:8 unexpected entries in scan 3, 23:16 changed entries that are invalid in both scans
// r13 (v14, only PIPA_PCIE_BDF_WRITE=1): same size as v13; the 48 words of S5Cb (not used in mode 8) are the Bw* fields.
#define BW_SAVED        BIT8    // BwInfo: bits 7:0 = result (R_OK = BDF_OK); the 256 old values are in RAM
#define BW_WRITTEN      BIT9    // the write has begun
#define BW_ALREADY      BIT10   // the table was already the wanted one: nothing written
#define BW_BACK1_OK     BIT11   // readback 1 (right after the write): all 256 entries and CFG as wanted
#define BW_BACK2_OK     BIT12   // readback 2 (after S11, before S12): the same
#define BW_BACK2_BAD    BIT13   // readback 2 failed: boot stopped
#define BW_ROLLED       BIT14   // a rollback was made or tried
#define BW_BLOCKED      BIT15   // the write filter refused something
#define BW_NOT_READ     0xFFFFFFFFU
#define SMMU_NEW_SMR    (SMR_VALID | (0x1U << 16) | SMMU_SID_RP)   // id 0x1C00 mask 0x1 = {0x1C00, 0x1C01}
#define SMMU_NEW_S2CR   (1U << S2CR_TYPE_SHIFT)                     // BYPASS, CBNDX 0, PRIVCFG 0 (as Linux)

// Snapshot layout (Snap[]): read-only, same for Pre (S0), Clk (after S3), Fin (end)
#define SNAP_N  29
STATIC CONST UINT32  mSnapGcc[19] = {
  GCC_PCIE_0_GDSCR,          GCC_PCIE_0_BCR,              GCC_PCIE_0_PHY_BCR,
  GCC_PCIE_0_AUX_RCGR,       GCC_PCIE_0_AUX_RCGR + 4,     GCC_PCIE_PHY_REFGEN_RCGR,
  GCC_PCIE_PHY_REFGEN_RCGR + 4, GCC_BRANCH_VOTE_1,
  GCC_PCIE0_SLV_AXI_CBCR,    GCC_PCIE0_MSTR_AXI_CBCR,     GCC_PCIE0_CFG_AHB_CBCR,
  GCC_PCIE0_AUX_CBCR,        GCC_PCIE0_PIPE_CBCR,         GCC_PCIE0_SLV_Q2A_CBCR,
  GCC_AGGRE_NOC_PCIE_TBU_CBCR, GCC_DDRSS_PCIE_SF_TBU_CBCR, GCC_PCIE_PHY_AUX_CBCR,
  GCC_PCIE_WIFI_CLKREF_EN,   GCC_PCIE0_PHY_REFGEN_CBCR
};
STATIC CONST UINT32  mSnapGpio[5] = { GPIO_WLAN_EN, GPIO_BT_EN, GPIO_PERST, GPIO_CLKREQ, GPIO_WAKE };

// RPMh resources: index 0..5 always, 6 = ldoa16 only with PIPA_PCIE_VOTE_L16A
STATIC CONST CHAR8   *mRes[7] = { "ldoa5", "ldoa9", "smpa4", "smpa5", "smpa6", "smpc8", "ldoa16" };
STATIC CONST UINT32  mLdoMv[7] = { 880, 1200, 0, 0, 0, 0, 3024 };   // pipa dts vreg_l5a_0p88 / l9a_1p2 / l16a min

#pragma pack(1)
typedef struct {
  UINT32    Magic;                 // 'PPCI'
  UINT16    Version;               // 6 (r6: layout = 2..5; S9 extras + D3f in free slots, see above)
  UINT16    Size;
  UINT32    RunCounter;            // v6: D3f info (see above); 0 in r3..r5
  UINT32    BuildMaxStep;
  UINT32    MaxStep;
  UINT32    Flags;
  UINT32    CurStep;               // step in progress, 0xFF = finished
  UINT8     Result[NSTEPS];
  UINT8     GcdBefore[4];          // EFI_GCD_MEMORY_TYPE of GCC, PCIe ctl, PCIe space, TLMM north
  UINT8     GcdAction[4];          // 0 ok as is, 1 added+mapped, 2 attributes set, 0xFF failed
  UINT16    WlanPerstMs;           // ms between WLAN_EN high (S6) and PERST# deassert (S7), >= 160
  UINT32    StepUs[NSTEPS];
  UINT32    Pre[SNAP_N];
  UINT32    Clk[SNAP_N];
  UINT32    Fin[SNAP_N];
  // S1
  UINT32    CmdDb[7];
  UINT64    StIssue;
  UINT64    StChurn;
  UINT32    ReqId;
  UINT32    NumCmds;
  // S3
  UINT32    GdscPollUs;
  UINT32    ClkStuckMask;          // bit i = mSnapGcc[8+i] still CLK_OFF
  // S4
  UINT32    Parf[10];              // SYS_CTRL PM_CTRL PHY_CTRL MHI AXI_HALT LTSSM DBI_V2 ATU_BASE SLV_HI DEVICE_TYPE
  // S5
  UINT32    PhyStatus1;
  UINT32    PhyPollUs;
  UINT32    PhyPwrDn;
  UINT32    PhyStart;
  // S6 / S7
  UINT32    PerstMs;               // ms between PERST# assert and deassert
  UINT32    RpId;                  // DBI 0x00
  UINT32    RpClassRev;            // DBI 0x08
  UINT32    RpBus;                 // DBI 0x18
  UINT32    CapOff;
  UINT32    LnkCap;
  UINT32    DwcVersion;            // DBI 0x8F8
  UINT32    DwcVersionType;        // DBI 0x8FC
  // S8
  UINT32    LinkMs;
  UINT32    LnkCtlSta;             // cap+0x10: LNKCTL | LNKSTA << 16
  UINT32    Debug0;
  UINT32    Debug1;
  UINT32    ParfLtssm;
  // S9
  UINT32    AtuCtrl1;
  UINT32    AtuCtrl2;
  UINT32    AtuLimit;
  UINT32    Ep[4];                 // bus1 dev0: 0x00 ID, 0x08 class/rev, 0x0C hdr, 0x10 BAR0
  UINT32    Blk[4];                // SYS_CTRL, ECAM_BASE, RD_BASE, RD_LIMIT (read back)
  UINT32    RpIdAfterBlk;
  UINT32    EpIdAfterBlk;
  UINT32    Probe[2];              // bus0 dev1, bus1 dev1 ID (only PIPA_PCIE_PROBE_MIRROR)
  // --- version 1, appended (offset 664) ---
  UINT8     Result2[2];            // S10 SMMU read, S11 SMMU bypass
  UINT8     SmmuPrio;              // 0x80 | k of the SmmuMatch[k] covering 0x1C00, 0 if none
  UINT8     SmmuGuard;             // bit k: SmmuMatch[k] passes the S11 guard (set inside 0x1C00..0x1C7F)
  UINT32    Msi[3];                // DBI 0x820 ADDR_LO, 0x824 ADDR_HI, 0x828 INTR0_ENABLE (read only)
  UINT32    AtuMem[3];             // region 1: CTRL1, CTRL2, LIMIT read back
  UINT32    SmmuScr0;
  UINT32    SmmuId0;
  UINT32    SmmuNumSmr;            // v4: NUMSMRG | (number of valid SMRs << 16)
  UINT32    SmmuMatch[4];          // index | 0x80000000 for each SMR matching 0x1C00 or 0x1C01 (max 4)
  UINT32    SmmuSmr[4];
  UINT32    SmmuS2cr[4];
  UINT32    SmmuS2crAfter[4];      // S11 read back
#if PIPA_PCIE_SMMU_BYPASS >= 4
  // --- version 8, appended (offset 768, 64 bytes); only mode 4 and 5 builds ---
  UINT32    Cb4Old[8];             // before the first write: CBA2R, TCR, TTBR0 lo/hi, TTBR1 lo/hi, MAIR0, MAIR1
  UINT32    Cb4Tcr2;               // TCR2, read only (never written)
  UINT32    Cb4Fsr;                // FSR of the chosen CB (must be 0), or of the last CB skipped for a stale FSR
  UINT32    Cb4Cba2r;              // CBA2R read back after the write
  UINT32    Cb4Cba2rBack;          // CBA2R read back after a rollback
  UINT32    Cb4Diff;               // bit k: register k of mCb4Reg[] did not read back as written
  UINT32    Cb4DiffBack;           // bit k: register k not back to its old value after a rollback
  UINT32    Cb4S2crPre;            // S2CR read back BEFORE the SMR was made valid
  UINT32    Cb4Info;               // CBs skipped (stale FSR) | CB4_SMR_WRITTEN | CB4_S2CR_AGAIN | CB4_S2CR_WRITTEN
#endif
#if PIPA_PCIE_SMMU_BYPASS >= 5
  // --- version 9, appended (offset 832, 660 bytes); only mode 5, 6 and 7 builds ---
  UINT32    S5Info;                // VALID=0 indices skipped because their S2CR is not FAULT | S5_*
  UINT32    S5Fail;                // S5F_* stage | SID number << 8 | S5F_NOTRESTORED
  UINT32    S5Cnt;                 // valid SMRs before | entries changed by S11 << 8 | CBs referenced before << 16
  UINT32    S5Diag[2][5];          // index N-1, N-2: index | S5D_*, SMR old, SMR with the test value, SMR back, S2CR (read only)
  UINT32    S5Sme[2][8];           // [0] = SID 0x1C01, [1] = SID 0x1C00: S5M_*
  UINT32    S5Map[4][4];           // bit i = index i: VALID before, VALID after, S2CR not FAULT before, S2CR not FAULT after
  UINT32    S5Valid[24][2];        // SMR, S2CR of the valid entries before S11, in index order (index = n-th bit of S5Map[0])
  UINT32    S5Diff[8][3];          // BIT31 | index, SMR, S2CR of the entries that differ after S11
#if PIPA_PCIE_BDF_WRITE != 0
  UINT32    BwInfo;                // offset 1300: BW_* | result
  UINT32    BwGcc[7];              // last gate: GDSCR BCR VOTE CFG_AHB AUX SLV_AXI MSTR_AXI
  UINT32    BwLtssm;
  UINT32    BwEpCmd;               // EP cfg 0x04, fresh (Blk[0] = the one of S9)
  UINT32    BwGate;                // R_* of the last clock/link check (0 = none made)
  UINT32    BwWrites;              // table writes made (257, with a rollback 513)
  UINT32    BwOld[2];              // [0x00], [0x15] before the write
  UINT32    BwNew[2];              // the same in readback 1
  UINT32    BwAfter[2];            // the same in readback 2
  UINT32    BwDiff[2];             // readback 1, 2: entries that are not wanted | first index << 16 | BIT31; BW_NOT_READ = not made
  UINT32    BwCfg[2];              // CFG in readback 1, 2
  UINT32    BwNotRestored;         // after a rollback: entries (or CFG) that are not the old ones; 257 = no clocks, PARF left alone
  UINT32    BwSpare[25];
#else
  UINT32    S5Cb[16][3];           // BIT31 | users << 8 | CB, CBAR, SCTLR of every CB a valid SMR translates through (before)
#endif
#endif
#if PIPA_PCIE_SMMU_BYPASS >= 6
  // --- version 10, appended (offset 1492, 100 bytes); only mode 6 and 7 builds ---
  UINT32    S6Info;                // S6_*
  UINT32    S6Disp[10];            // S6D_*: the display SMR and its context bank before S11 (read only)
  UINT32    S6After[4];            // SCTLR, CBAR, CBA2R, FSR of the same bank after S11
  UINT32    S6Cover[2][5];         // S6C_*: [0] = SID 0x1C00, [1] = SID 0x1C01
#endif
#if PIPA_PCIE_SMMU_BYPASS >= 7
  // --- version 11, appended (offset 1592, 88 bytes); only mode 7 and 8 builds ---
  UINT32    S7Info;                // S7_* | result of S9b
  UINT32    S7Cfg;                 // PARF_BDF_TO_SID_CFG
  UINT32    S7Entry[2];            // entries 0x00 and 0x15
  UINT32    S7Count;               // number of entries that are not 0
  UINT32    S7Ltssm;               // PARF_LTSSM at that moment
  UINT32    S7NonZero[8][2];       // the first 8 of them: BIT31 | index, value
#endif
#if PIPA_PCIE_SMMU_BYPASS == 8
  // --- version 12, appended (offset 1680, 24 bytes); only mode 8 builds ---
  UINT32    S8Info;                // S8_*
  UINT32    S8Reads;               // SMMU reads made by S11
  UINT32    S8Writes;              // SMMU writes made by S11 (4 = both SIDs, up to 8 with a rollback)
  UINT32    S8LastAddr;            // address of the last access (bits 1:0: 1 read, 2 write)
  UINT32    S8SctlrAt;             // address of the SCTLR of the display bank, 0 = no such access allowed
  UINT32    S8Us;                  // duration of S11
#endif
#if PIPA_PCIE_SMMU8_WIN != 0
  // --- version 13, appended (offset 1704, 52 bytes); only PIPA_PCIE_SMMU8_WIN=1 builds ---
  UINT32    SwInfo;                // SW_*
  UINT32    SwOwn[2][2];           // scan 3: SMR, S2CR at the index written for SID 0x1C00 and for 0x1C01
  UINT32    SwMap[4];              // scan 3: bit i = SMR[i] VALID
  UINT32    SwBad[3];              // the first unexpected entry of scan 3: BIT31 | index, SMR, S2CR
  UINT32    SwUs;                  // duration of scan 3 (part of S8Us)
#endif
} PIPA_PCIE_STATUS;
#pragma pack()

#if PIPA_PCIE_SMMU_BYPASS == 8
#define STATUS_HEAD  832U
#if PIPA_PCIE_BDF_WRITE != 0
STATIC_ASSERT (OFFSET_OF (PIPA_PCIE_STATUS, BwInfo) == 1300, "status record layout v14 (pciestatus.py); v13 with Bw* instead of S5Cb");
#endif
#if PIPA_PCIE_SMMU8_WIN != 0
STATIC_ASSERT (sizeof (PIPA_PCIE_STATUS) == 1756, "status record layout v13 (pciestatus.py); first 1704 bytes = v12");
STATIC_ASSERT (sizeof (PIPA_PCIE_STATUS) - STATUS_HEAD <= 932, "PipaPcieStatus2 + its header and name must fit 1024 bytes");
#else
STATIC_ASSERT (sizeof (PIPA_PCIE_STATUS) == 1704, "status record layout v12 (pciestatus.py); first 1680 bytes = v11");
#endif
#elif PIPA_PCIE_SMMU_BYPASS == 7
#define STATUS_HEAD  832U
STATIC_ASSERT (sizeof (PIPA_PCIE_STATUS) == 1680, "status record layout v11 (pciestatus.py); first 1592 bytes = v10");
#elif PIPA_PCIE_SMMU_BYPASS == 6
#define STATUS_HEAD  832U
STATIC_ASSERT (sizeof (PIPA_PCIE_STATUS) == 1592, "status record layout v10 (pciestatus.py); first 1492 bytes = v9");
#elif PIPA_PCIE_SMMU_BYPASS == 5
#define STATUS_HEAD  832U
STATIC_ASSERT (sizeof (PIPA_PCIE_STATUS) == 1492, "status record layout v9 (pciestatus.py); first 832 bytes = v8");
#elif PIPA_PCIE_SMMU_BYPASS == 4
STATIC_ASSERT (sizeof (PIPA_PCIE_STATUS) == 832, "status record layout v8 (pciestatus.py); first 768 bytes = v7");
#else
STATIC_ASSERT (sizeof (PIPA_PCIE_STATUS) == 768, "status record layout (pciestatus.py / .ps1)");
#endif

STATIC EFI_GUID  mStatusGuid = {
  0x7c3a9e52, 0x1d4b, 0x4f6a, { 0x8e, 0x21, 0x5b, 0x9c, 0x0d, 0x73, 0xa4, 0x16 }
};
STATIC EFI_GUID  mRpmhGuid  = PIPA_RPMH_PROTOCOL_GUID;
STATIC EFI_GUID  mCmdDbGuid = PIPA_CMD_DB_PROTOCOL_GUID;
STATIC CHAR16    mStatusName[] = L"PipaPcieStatus";

STATIC PIPA_PCIE_STATUS   mSt;
STATIC EFI_EVENT          mRtbEvent;
STATIC BOOLEAN            mDone;
STATIC UINT64             mPerstAssertTick;
STATIC UINT64             mWlanEnTick;
STATIC UINT32             mCap;

// ---------------------------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------------------------

STATIC
UINT64
Ticks (
  VOID
  )
{
  UINT64  V;

  __asm__ __volatile__ ("isb; mrs %0, cntvct_el0" : "=r" (V));
  return V;
}

// CurrentEL is readable at EL1 and above (unlike HCR_EL2, which is UNDEFINED at EL1 and would trap).
STATIC
UINT32
CurrentEl (
  VOID
  )
{
  UINT64  V;

  __asm__ __volatile__ ("mrs %0, CurrentEL" : "=r" (V));
  return (UINT32)((V >> 2) & 0x3);
}

STATIC
UINT64
TickHz (
  VOID
  )
{
  UINT64  V;

  __asm__ __volatile__ ("mrs %0, cntfrq_el0" : "=r" (V));
  return (V == 0) ? 19200000ULL : V;
}

STATIC
UINT32
ElapsedUs (
  IN UINT64  Start
  )
{
  return (UINT32)DivU64x64Remainder (MultU64x32 (Ticks () - Start, 1000000), TickHz (), NULL);
}

STATIC
UINT32
Rd32 (
  IN UINTN  Address
  )
{
  UINT32  V;

  V = *(volatile UINT32 *)Address;
  __asm__ __volatile__ ("dmb sy" : : : "memory");
  return V;
}

STATIC
VOID
Wr32 (
  IN UINTN   Address,
  IN UINT32  Value
  )
{
  __asm__ __volatile__ ("dmb sy" : : : "memory");
  *(volatile UINT32 *)Address = Value;
  __asm__ __volatile__ ("dsb sy" : : : "memory");
}

STATIC
VOID
Rmw32 (
  IN UINTN   Address,
  IN UINT32  Clear,
  IN UINT32  Set
  )
{
  Wr32 (Address, (Rd32 (Address) & ~Clear) | Set);
}

// Poll (Rd32(Address) & Mask) == Want, at most TimeoutUs. Returns elapsed us, or MAX_UINT32 on timeout.
STATIC
UINT32
PollUs (
  IN UINTN   Address,
  IN UINT32  Mask,
  IN UINT32  Want,
  IN UINT32  TimeoutUs
  )
{
  UINT64  Start;
  UINT32  E;

  Start = Ticks ();
  for ( ; ;) {
    if ((Rd32 (Address) & Mask) == Want) {
      return ElapsedUs (Start);
    }

    E = ElapsedUs (Start);
    if (E > TimeoutUs) {
      return MAX_UINT32;
    }

    gBS->Stall (1);
  }
}

STATIC
VOID
Publish (
  VOID
  )
{
#if PIPA_PCIE_SMMU_BYPASS >= 5
  EFI_STATUS  Status;

  // r9: the record has grown past 1024 B and the variable size limit of the base firmware is not known here. If the whole
  // record is refused: bytes 0..831 as PipaPcieStatus (Size still says the whole record) and the rest as PipaPcieStatus2.
  Status = gRT->SetVariable (mStatusName, &mStatusGuid, STATUS_ATTRIBUTES, sizeof (mSt), &mSt);
  if (EFI_ERROR (Status)) {
    gRT->SetVariable (mStatusName, &mStatusGuid, STATUS_ATTRIBUTES, STATUS_HEAD, &mSt);
    gRT->SetVariable (L"PipaPcieStatus2", &mStatusGuid, STATUS_ATTRIBUTES, sizeof (mSt) - STATUS_HEAD, (UINT8 *)&mSt + STATUS_HEAD);
  }

#else
  gRT->SetVariable (mStatusName, &mStatusGuid, STATUS_ATTRIBUTES, sizeof (mSt), &mSt);
#endif
}

STATIC
BOOLEAN
RangeUsable (
  IN EFI_PHYSICAL_ADDRESS  Base,
  IN UINT64                Len
  )
{
  EFI_GCD_MEMORY_SPACE_DESCRIPTOR  D;
  EFI_PHYSICAL_ADDRESS             A;
  UINTN                            Guard;

  A = Base;
  for (Guard = 0; (A < Base + Len) && (Guard < 64); Guard++) {
    if (EFI_ERROR (gDS->GetMemorySpaceDescriptor (A, &D)) || (D.Length == 0) ||
        ((D.GcdMemoryType != EfiGcdMemoryTypeMemoryMappedIo) && (D.GcdMemoryType != EfiGcdMemoryTypeReserved)))
    {
      return FALSE;
    }

    A = D.BaseAddress + D.Length;
  }

  return (BOOLEAN)(A >= Base + Len);
}

#if PIPA_PCIE_SMMU_BYPASS >= 5
// r9: as RangeUsable(), but only GCD type MemoryMappedIo counts (no Reserved), and Len must not be 0 or wrap.
STATIC
BOOLEAN
RangeMmio (
  IN EFI_PHYSICAL_ADDRESS  Base,
  IN UINT64                Len
  )
{
  EFI_GCD_MEMORY_SPACE_DESCRIPTOR  D;
  EFI_PHYSICAL_ADDRESS             A;
  UINTN                            Guard;

  if ((Len == 0) || (Base + Len < Base)) {
    return FALSE;
  }

  A = Base;
  for (Guard = 0; (A < Base + Len) && (Guard < 64); Guard++) {
    if (EFI_ERROR (gDS->GetMemorySpaceDescriptor (A, &D)) || (D.Length == 0) ||
        (D.GcdMemoryType != EfiGcdMemoryTypeMemoryMappedIo))
    {
      return FALSE;
    }

    A = D.BaseAddress + D.Length;
  }

  return (BOOLEAN)(A >= Base + Len);
}

#define SMMU_RANGE_OK  RangeMmio
#else
#define SMMU_RANGE_OK  RangeUsable
#endif

STATIC
VOID
Snapshot (
  OUT UINT32  *Out
  )
{
  UINTN  I;

  SetMem32 (Out, SNAP_N * sizeof (UINT32), 0xFFFFFFFF);
  if (RangeUsable (GCC_BASE, GCC_SIZE)) {
    for (I = 0; I < ARRAY_SIZE (mSnapGcc); I++) {
      Out[I] = Rd32 (GCC_BASE + mSnapGcc[I]);
    }
  }

  if (RangeUsable (TLMM_NORTH, TLMM_NORTH_SIZE)) {
    for (I = 0; I < ARRAY_SIZE (mSnapGpio); I++) {
      Out[19 + I] = Rd32 (TLMM_CFG (mSnapGpio[I]));
      Out[24 + I] = Rd32 (TLMM_IO (mSnapGpio[I]));
    }
  }
}

// ---------------------------------------------------------------------------------------------
// S0: GCD mapping + snapshot (no hardware writes)
// ---------------------------------------------------------------------------------------------

// Walks every GCD descriptor of [Base, Base+Len): NonExistent pieces are added as MMIO and mapped UC,
// MMIO pieces without UC get UC, Reserved pieces are left alone (already mapped by the platform),
// anything else (system memory) is an error. Returns the strongest action taken, 0xFF on error.
STATIC
UINT8
EnsureMmio (
  IN  EFI_PHYSICAL_ADDRESS  Base,
  IN  UINT64                Len,
  OUT UINT8                 *TypeBefore
  )
{
  EFI_GCD_MEMORY_SPACE_DESCRIPTOR  D;
  EFI_PHYSICAL_ADDRESS             A;
  UINT64                           PieceLen;
  UINT8                            Action;
  UINTN                            Guard;

  *TypeBefore = 0xFF;
  Action      = 0;
  A           = Base;
  for (Guard = 0; (A < Base + Len) && (Guard < 64); Guard++) {
    if (EFI_ERROR (gDS->GetMemorySpaceDescriptor (A, &D)) || (D.Length == 0)) {
      return 0xFF;
    }

    if (A == Base) {
      *TypeBefore = (UINT8)D.GcdMemoryType;
    }

    PieceLen = MIN (D.BaseAddress + D.Length, Base + Len) - A;
    if (D.GcdMemoryType == EfiGcdMemoryTypeNonExistent) {
      if (EFI_ERROR (gDS->AddMemorySpace (EfiGcdMemoryTypeMemoryMappedIo, A, PieceLen, EFI_MEMORY_UC)) ||
          EFI_ERROR (gDS->SetMemorySpaceAttributes (A, PieceLen, EFI_MEMORY_UC)))
      {
        return 0xFF;
      }

      Action = 1;
    } else if (D.GcdMemoryType == EfiGcdMemoryTypeMemoryMappedIo) {
      if ((D.Attributes & EFI_MEMORY_UC) == 0) {
        if (EFI_ERROR (gDS->SetMemorySpaceAttributes (A, PieceLen, EFI_MEMORY_UC))) {
          return 0xFF;
        }

        Action = MAX (Action, 2);
      }
    } else if (D.GcdMemoryType != EfiGcdMemoryTypeReserved) {
      return 0xFF;
    }

    A += PieceLen;
  }

  return (A >= Base + Len) ? Action : 0xFF;
}

STATIC
UINT8
StepS0Map (
  VOID
  )
{
  STATIC CONST UINT64  Base[4] = { GCC_BASE, PCIE0_PARF, PCIE0_DBI, TLMM_NORTH };
  STATIC CONST UINT64  Len[4]  = { GCC_SIZE, PCIE0_CTL_SIZE, PCIE0_SPACE_SIZE, TLMM_NORTH_SIZE };
  UINTN                I;
  UINT8                Rc;

  Rc = R_OK;
  for (I = 0; I < 4; I++) {
    mSt.GcdAction[I] = EnsureMmio (Base[I], Len[I], &mSt.GcdBefore[I]);
    if (mSt.GcdAction[I] == 0xFF) {
      Rc = R_NO_MMIO;
    }
  }

  Snapshot (mSt.Pre);
  return Rc;
}

// ---------------------------------------------------------------------------------------------
// S1: rails, one RPMh ACTIVE set (Linux qcom-rpmh-regulator.c: voltage +0, enable +4, mode +8)
// ---------------------------------------------------------------------------------------------

STATIC
UINT8
StepS1Rails (
  VOID
  )
{
  PIPA_RPMH_PROTOCOL     *Rpmh;
  PIPA_CMD_DB_PROTOCOL   *CmdDb;
  PIPA_RPMH_HANDLE       Handle;
  PIPA_RPMH_COMMAND_SET  Set;
  UINT32                 ReqId;
  UINTN                  I;
  UINTN                  NRes;
  UINT32                 A;
  EFI_STATUS             Status;

  if (EFI_ERROR (gBS->LocateProtocol (&mRpmhGuid, NULL, (VOID **)&Rpmh)) ||
      EFI_ERROR (gBS->LocateProtocol (&mCmdDbGuid, NULL, (VOID **)&CmdDb)))
  {
    return R_NO_PROTO;
  }

  if ((Rpmh->Revision != PIPA_RPMH_REVISION) || (CmdDb->Revision != PIPA_CMD_DB_REVISION)) {
    return R_BAD_REV;
  }

  NRes = (PIPA_PCIE_VOTE_L16A != 0) ? 7 : 6;
  if (NRes == 7) {
    mSt.Flags |= FL_L16A;
  }

  // All addresses first; any non-VRM address -> no vote at all.
  for (I = 0; I < NRes; I++) {
    A = 0;
    if (EFI_ERROR (CmdDb->QueryAddr (CmdDb, mRes[I], &A))) {
      A = 0;
    }

    mSt.CmdDb[I] = A;
    if ((A == 0) || (PIPA_CMD_DB_SLAVE_ID (A) != PIPA_CMD_DB_HW_VRM)) {
      return R_BAD_ADDR;
    }
  }

  ZeroMem (&Set, sizeof (Set));
  Set.Set = PIPA_RPMH_SET_ACTIVE;
  for (I = 0; I < NRes; I++) {
    if (mLdoMv[I] != 0) {
      // LDO: voltage, HPM, enable (same order as Linux: voltage before enable)
      Set.Commands[Set.NumCommands].Address    = mSt.CmdDb[I] + PIPA_VRM_VOLTAGE;
      Set.Commands[Set.NumCommands].Data       = mLdoMv[I];
      Set.Commands[Set.NumCommands].Completion = 1;
      Set.NumCommands++;
      Set.Commands[Set.NumCommands].Address    = mSt.CmdDb[I] + PIPA_VRM_MODE;
      Set.Commands[Set.NumCommands].Data       = PIPA_PMIC5_LDO_MODE_HPM;
      Set.Commands[Set.NumCommands].Completion = 1;
      Set.NumCommands++;
    }

    // SMPS: enable only. Voltage/mode of this DRV stay as they are (VRM aggregates max over DRVs).
    Set.Commands[Set.NumCommands].Address    = mSt.CmdDb[I] + PIPA_VRM_ENABLE;
    Set.Commands[Set.NumCommands].Data       = 1;
    Set.Commands[Set.NumCommands].Completion = 1;
    Set.NumCommands++;
  }

  mSt.NumCmds = Set.NumCommands;
  Handle      = NULL;
  Status      = Rpmh->CreateHandle (PIPA_RSC_DRV_HLOS, "pipa_pcie", &Handle);
  if (EFI_ERROR (Status) || (Handle == NULL)) {
    mSt.StIssue = Status;
    return R_RPMH_ERR;
  }

  ReqId       = 0;
  Status      = Rpmh->IssueCommandSet (Handle, &Set, &ReqId);
  mSt.StIssue = Status;
  mSt.ReqId   = ReqId;
  if (EFI_ERROR (Status)) {
    return R_RPMH_ERR;
  }

  if (ReqId == 0) {
    mSt.Flags |= FL_RPMH_REDUND;
    return R_OK;
  }

  Publish ();                                   // breadcrumb before the only unbounded wait
  mSt.StChurn = Rpmh->ChurnAll (Handle, ReqId);
  gBS->Stall (1000);
  return EFI_ERROR (mSt.StChurn) ? R_RPMH_ERR : R_OK;
}

// ---------------------------------------------------------------------------------------------
// S2: TLMM. PERST# asserted (low) first, like qcom_pcie_host_init():1297
// ---------------------------------------------------------------------------------------------

STATIC
UINT8
StepS2Gpio (
  VOID
  )
{
  if (!RangeUsable (TLMM_NORTH, TLMM_NORTH_SIZE)) {
    return R_NO_MMIO;
  }

  Wr32 (TLMM_IO (GPIO_PERST), 0);               // value low before OE
  Wr32 (TLMM_CFG (GPIO_PERST), TLMM_CFG_PERST);
  Wr32 (TLMM_IO (GPIO_PERST), 0);
  mPerstAssertTick = Ticks ();
  gBS->Stall (PERST_DELAY_US);                  // __qcom_pcie_perst_assert():302
  Wr32 (TLMM_CFG (GPIO_CLKREQ), TLMM_CFG_CLKREQ);
  Wr32 (TLMM_CFG (GPIO_WAKE), TLMM_CFG_WAKE);
  return R_OK;
}

// ---------------------------------------------------------------------------------------------
// S3: GDSC + RCG + branches (gdsc.c gdsc_init/gdsc_enable, clk-rcg2, clk-branch)
// ---------------------------------------------------------------------------------------------

STATIC
BOOLEAN
RcgConfig (
  IN UINT32  Rcgr,
  IN UINT32  Cfg
  )
{
  Rmw32 (GCC_BASE + Rcgr + 4, RCG_CFG_MASK, Cfg);
  Rmw32 (GCC_BASE + Rcgr, 0, RCG_CMD_UPDATE);
  return (BOOLEAN)(PollUs (GCC_BASE + Rcgr, RCG_CMD_UPDATE, 0, 500) != MAX_UINT32);
}

STATIC
BOOLEAN
BranchOn (
  IN UINT32  Cbcr
  )
{
  UINT64  Start;
  UINT32  V;

  Start = Ticks ();
  for ( ; ;) {
    V = Rd32 (GCC_BASE + Cbcr);
    if (((V & CBCR_CLK_OFF) == 0) || (CBCR_FSM (V) == 2) || ((V & CBCR_HW_CTL) != 0)) {
      return TRUE;
    }

    if (ElapsedUs (Start) > BRANCH_POLL_US * 5) {
      return FALSE;
    }

    gBS->Stall (1);
  }
}

STATIC
UINT8
StepS3Clocks (
  VOID
  )
{
  UINT32  G;
  UINT32  T;
  UINTN   I;

  if (!RangeUsable (GCC_BASE, GCC_SIZE)) {
    return R_NO_MMIO;
  }

  // GDSC: gdsc_init() wait values, HW_CONTROL and SW_OVERRIDE off; gdsc_enable() clears SW_COLLAPSE.
  G = Rd32 (GCC_BASE + GCC_PCIE_0_GDSCR);
  if ((G & GDSC_PWR_ON) != 0) {
    mSt.Flags |= FL_GDSC_WAS_ON;
  }

  Rmw32 (GCC_BASE + GCC_PCIE_0_GDSCR, GDSC_HW_CONTROL | GDSC_SW_OVERRIDE | GDSC_WAIT_MASK, GDSC_WAIT_VAL);
  Rmw32 (GCC_BASE + GCC_PCIE_0_GDSCR, GDSC_SW_COLLAPSE, 0);
  T              = PollUs (GCC_BASE + GCC_PCIE_0_GDSCR, GDSC_PWR_ON, GDSC_PWR_ON, GDSC_POLL_US * 2);
  mSt.GdscPollUs = T;
  if (T == MAX_UINT32) {
    return R_TIMEOUT;                           // no PARF/PHY/DBI access after this
  }

  gBS->Stall (1);                               // gdsc_enable():293

  // RCGs: aux 19.2 MHz (TCXO), PHY refgen 100 MHz (GPLL0 / 6) as DT assigned-clock-rates (sm8250.dtsi:2247)
  if (!RcgConfig (GCC_PCIE_0_AUX_RCGR, RCG_AUX_CFG) || !RcgConfig (GCC_PCIE_PHY_REFGEN_RCGR, RCG_REFGEN_CFG)) {
    return R_TIMEOUT;
  }

  // Controller clocks (clk_bulk in qcom_pcie_init_2_7_0():977; DT clocks sm8250.dtsi:2176-2183)
  Rmw32 (GCC_BASE + GCC_BRANCH_VOTE_1, 0, VOTE_PCIE0_ALL);
  Rmw32 (GCC_BASE + GCC_AGGRE_NOC_PCIE_TBU_CBCR, 0, CBCR_CLK_ENABLE);
  Rmw32 (GCC_BASE + GCC_DDRSS_PCIE_SF_TBU_CBCR, 0, CBCR_CLK_ENABLE);
  // PHY clocks (qmp_pcie_init():4786; DT sm8250.dtsi:2228-2232)
  Rmw32 (GCC_BASE + GCC_PCIE_PHY_AUX_CBCR, 0, CBCR_CLK_ENABLE);
  Rmw32 (GCC_BASE + GCC_PCIE_WIFI_CLKREF_EN, 0, CBCR_CLK_ENABLE);
  Rmw32 (GCC_BASE + GCC_PCIE0_PHY_REFGEN_CBCR, 0, CBCR_CLK_ENABLE);

  // Halt checks: every CBCR in the snapshot list except pipe (BRANCH_HALT_SKIP, needs the PHY)
  mSt.ClkStuckMask = 0;
  for (I = 8; I < 19; I++) {
    if (mSnapGcc[I] == GCC_PCIE0_PIPE_CBCR) {
      continue;
    }

    if (!BranchOn (mSnapGcc[I])) {
      mSt.ClkStuckMask |= (UINT32)1 << (I - 8);
    }
  }

  Snapshot (mSt.Clk);
  return (mSt.ClkStuckMask == 0) ? R_OK : R_CLK_STUCK;
}

// ---------------------------------------------------------------------------------------------
// S4: controller BCR + PARF (qcom_pcie_init_2_7_0():981-1026, configure_dbi_atu_base():388-413)
// ---------------------------------------------------------------------------------------------

STATIC
UINT8
StepS4Parf (
  VOID
  )
{
  UINTN  P;

  if (!RangeUsable (PCIE0_PARF, PCIE0_CTL_SIZE)) {
    return R_NO_MMIO;
  }

  P = PCIE0_PARF;
  Rmw32 (GCC_BASE + GCC_PCIE_0_BCR, 0, BIT0);
  gBS->Stall (1000);
  Rmw32 (GCC_BASE + GCC_PCIE_0_BCR, BIT0, 0);
  gBS->Stall (1000);

  Wr32 (P + PARF_DEVICE_TYPE, DEVICE_TYPE_RC);
  Rmw32 (P + PARF_PHY_CTRL, PHY_TEST_PWR_DOWN, 0);
  Wr32 (P + PARF_DBI_BASE_ADDR_V2, (UINT32)PCIE0_DBI);
  Wr32 (P + PARF_DBI_BASE_ADDR_V2_HI, 0);
  Wr32 (P + PARF_ATU_BASE_ADDR, (UINT32)PCIE0_ATU);
  Wr32 (P + PARF_ATU_BASE_ADDR_HI, 0);
  Wr32 (P + PARF_SLV_ADDR_SPACE_SIZE_V2, 0);
  Wr32 (P + PARF_SLV_ADDR_SPACE_SIZE_V2_HI, SLV_ADDR_SPACE_SZ);
  Rmw32 (P + PARF_SYS_CTRL, MAC_PHY_POWERDOWN_IN_P2_D_MUX_EN, 0);
  Rmw32 (P + PARF_MHI_CLOCK_RESET_CTRL, 0, MHI_BYPASS);
  Rmw32 (P + PARF_PM_CTRL, REQ_NOT_ENTR_L1, 0);
  Rmw32 (P + PARF_AXI_MSTR_WR_ADDR_HALT_V2, 0, AXI_HALT_EN);

  mSt.Parf[0] = Rd32 (P + PARF_SYS_CTRL);
  mSt.Parf[1] = Rd32 (P + PARF_PM_CTRL);
  mSt.Parf[2] = Rd32 (P + PARF_PHY_CTRL);
  mSt.Parf[3] = Rd32 (P + PARF_MHI_CLOCK_RESET_CTRL);
  mSt.Parf[4] = Rd32 (P + PARF_AXI_MSTR_WR_ADDR_HALT_V2);
  mSt.Parf[5] = Rd32 (P + PARF_LTSSM);
  mSt.Parf[6] = Rd32 (P + PARF_DBI_BASE_ADDR_V2);
  mSt.Parf[7] = Rd32 (P + PARF_ATU_BASE_ADDR);
  mSt.Parf[8] = Rd32 (P + PARF_SLV_ADDR_SPACE_SIZE_V2_HI);
  mSt.Parf[9] = Rd32 (P + PARF_DEVICE_TYPE);
  return R_OK;
}

// ---------------------------------------------------------------------------------------------
// S5: QMP PHY (qmp_pcie_init():4763-4786, qmp_pcie_power_on():4835-4873)
// ---------------------------------------------------------------------------------------------

STATIC
UINT8
StepS5Phy (
  VOID
  )
{
  UINTN   I;
  UINT32  T;

  if (!RangeUsable (PCIE0_PARF, PCIE0_CTL_SIZE)) {
    return R_NO_MMIO;
  }

  Rmw32 (GCC_BASE + GCC_PCIE_0_PHY_BCR, 0, BIT0);
  gBS->Stall (200);
  Rmw32 (GCC_BASE + GCC_PCIE_0_PHY_BCR, BIT0, 0);

  Rmw32 (PCIE0_PHY + PHY_PCS_POWER_DOWN_CTRL, 0, PHY_PWRDN_CTRL);
  for (I = 0; I < PIPA_PHY_INIT_COUNT; I++) {
    Wr32 (PCIE0_PHY + mPhyInit[I].Offset, mPhyInit[I].Value);
  }

  Rmw32 (PCIE0_PHY + PHY_PCS_SW_RESET, PHY_SW_RESET, 0);
  Rmw32 (PCIE0_PHY + PHY_PCS_START_CTRL, 0, PHY_START);
  gBS->Stall (1000);
  T              = PollUs (PCIE0_PHY + PHY_PCS_STATUS1, PHY_PHYSTATUS, 0, PHY_INIT_TIMEOUT_US);
  mSt.PhyPollUs  = T;
  mSt.PhyStatus1 = Rd32 (PCIE0_PHY + PHY_PCS_STATUS1);
  mSt.PhyPwrDn   = Rd32 (PCIE0_PHY + PHY_PCS_POWER_DOWN_CTRL);
  mSt.PhyStart   = Rd32 (PCIE0_PHY + PHY_PCS_START_CTRL);
  return (T == MAX_UINT32) ? R_TIMEOUT : R_OK;
}

// ---------------------------------------------------------------------------------------------
// S6: QCA6390 WLAN_EN (pwrseq-qcom-wcn.c wlan_enable():206 + pwup_delay 60 ms :324)
// ---------------------------------------------------------------------------------------------

STATIC
UINT8
StepS6Wlan (
  VOID
  )
{
  if (!RangeUsable (TLMM_NORTH, TLMM_NORTH_SIZE)) {
    return R_NO_MMIO;
  }

  if ((Rd32 (TLMM_IO (GPIO_WLAN_EN)) & TLMM_IO_OUT_HIGH) == 0) {
    Wr32 (TLMM_IO (GPIO_WLAN_EN), 0);           // pinctrl default: output-low
  }

  Wr32 (TLMM_CFG (GPIO_WLAN_EN), TLMM_CFG_WLAN_EN);
  Wr32 (TLMM_IO (GPIO_WLAN_EN), TLMM_IO_OUT_HIGH);
  mWlanEnTick = Ticks ();
  gBS->Stall (QCA6390_PWUP_DELAY_MS * 1000);    // pwrseq_qcom_wcn_pwup_delay():235-240
  return R_OK;
}

// ---------------------------------------------------------------------------------------------
// S7: PERST# deassert (qcom_pcie_perst_deassert():310-315) + dw_pcie_setup_rc():1104-1166
// ---------------------------------------------------------------------------------------------

STATIC
UINT32
FindExpCap (
  VOID
  )
{
  UINT32  Off;
  UINT32  V;
  UINTN   Guard;

  Off = Rd32 (PCIE0_DBI + 0x34) & 0xFC;
  for (Guard = 0; (Off >= 0x40) && (Guard < 16); Guard++) {
    V = Rd32 (PCIE0_DBI + Off);
    if ((V & 0xFF) == 0x10) {
      return Off;
    }

    Off = (V >> 8) & 0xFC;
  }

  return 0;
}

STATIC
UINT8
StepS7Rc (
  VOID
  )
{
  UINTN   D;
  UINT32  V;

  if (!RangeUsable (PCIE0_DBI, PCIE0_SPACE_SIZE)) {
    return R_NO_MMIO;
  }

  // qcom_pcie_perst_deassert():313 msleep(PCIE_T_PVPERL_MS) unconditionally; S6 already waited 60 ms
  // after WLAN_EN, so PERST# goes high >= 160 ms after WLAN_EN, exactly the Linux order.
  gBS->Stall (PCIE_T_PVPERL_MS * 1000);

  mSt.PerstMs     = (UINT32)(ElapsedUs (mPerstAssertTick) / 1000);
  mSt.WlanPerstMs = (UINT16)(ElapsedUs (mWlanEnTick) / 1000);
  Wr32 (TLMM_IO (GPIO_PERST), TLMM_IO_OUT_HIGH);
  gBS->Stall (PERST_DELAY_US);

  D                  = PCIE0_DBI;
  mSt.RpId           = Rd32 (D + 0x00);
  mSt.DwcVersion     = Rd32 (D + DBI_VERSION_NUMBER);
  mSt.DwcVersionType = Rd32 (D + DBI_VERSION_TYPE);
  mCap               = FindExpCap ();
  mSt.CapOff         = mCap;

  Rmw32 (D + DBI_MISC_CONTROL_1, 0, DBI_RO_WR_EN);
  // dw_pcie_setup(): DLL link enable, no fast link, 1 lane (num-lanes = 1, sm8250.dtsi:2143)
  Rmw32 (D + DBI_PORT_LINK_CONTROL, PORT_LINK_FAST_LINK | PORT_LINK_MODE_MASK, PORT_LINK_DLL_LINK_EN | PORT_LINK_MODE_1_LANE);
  Rmw32 (D + DBI_LINK_WIDTH_SPEED, PORT_LOGIC_WIDTH_MASK, PORT_LOGIC_WIDTH_1);
  if (mCap != 0) {
    Rmw32 (D + mCap + PCI_EXP_LNKCAP, 0x3F0, 1U << 4);
  }

  Wr32 (D + 0x10, 0x00000004);                  // BAR0/1
  Wr32 (D + 0x14, 0x00000000);
  Rmw32 (D + 0x3C, 0x0000FF00, 0x00000100);     // interrupt pin A
  Rmw32 (D + 0x18, 0x00FFFFFF, 0x00FF0100);     // primary 0, secondary 1, subordinate 0xff
  Rmw32 (D + 0x04, 0x0000FFFF, 0x0107);         // IO | MEM | MASTER | SERR (status half written back as read, as Linux)
  Wr32 (D + 0x10, 0);
  V = Rd32 (D + 0x08);
  Wr32 (D + 0x08, (V & 0x0000FFFF) | (0x0604U << 16));   // class = PCI bridge
  Rmw32 (D + DBI_LINK_WIDTH_SPEED, 0, PORT_LOGIC_SPEED_CHANGE);
  Rmw32 (D + DBI_MISC_CONTROL_1, DBI_RO_WR_EN, 0);

  mSt.Msi[0]     = Rd32 (D + DBI_MSI_ADDR_LO);  // iMSI-RX: read only, never enabled here
  mSt.Msi[1]     = Rd32 (D + DBI_MSI_ADDR_HI);
  mSt.Msi[2]     = Rd32 (D + DBI_MSI_INTR0_ENABLE);
  mSt.RpClassRev = Rd32 (D + 0x08);
  mSt.RpBus      = Rd32 (D + 0x18);
  mSt.LnkCap     = (mCap != 0) ? Rd32 (D + mCap + PCI_EXP_LNKCAP) : 0xFFFFFFFF;
  return ((mSt.RpId & 0xFFFF) == 0x17CB) ? R_OK : R_BAD_ID;
}

// ---------------------------------------------------------------------------------------------
// S8: LTSSM (qcom_pcie_2_3_2_ltssm_enable():651-659) + dw_pcie_wait_for_link():762-808
// ---------------------------------------------------------------------------------------------

STATIC
UINT8
StepS8Link (
  VOID
  )
{
  UINT64   Start;
  BOOLEAN  Up;
  UINT32   V;

  Rmw32 (PCIE0_PARF + PARF_LTSSM, 0, LTSSM_EN);
  Start = Ticks ();
  Up    = FALSE;
  while (ElapsedUs (Start) < PCIE_LINK_WAIT_MS * 1000) {
    if (mCap != 0) {
      V = Rd32 (PCIE0_DBI + mCap + PCI_EXP_LNKCTL);
      if (((V >> 16) & PCI_EXP_LNKSTA_DLLLA) != 0) {
        Up = TRUE;
        break;
      }
    } else {
      V = Rd32 (PCIE0_DBI + DBI_PORT_DEBUG1);       // dw_pcie_link_up() fallback :828-830
      if (((V & BIT4) != 0) && ((V & BIT29) == 0)) {
        Up = TRUE;
        break;
      }
    }

    gBS->Stall (1000);
  }

  mSt.LinkMs = ElapsedUs (Start) / 1000;
  if (Up) {
    gBS->Stall (PCIE_RESET_CONFIG_WAIT_MS * 1000);
  }

  mSt.LnkCtlSta = (mCap != 0) ? Rd32 (PCIE0_DBI + mCap + PCI_EXP_LNKCTL) : 0xFFFFFFFF;
  mSt.Debug0    = Rd32 (PCIE0_DBI + DBI_PORT_DEBUG0);
  mSt.Debug1    = Rd32 (PCIE0_DBI + DBI_PORT_DEBUG1);
  mSt.ParfLtssm = Rd32 (PCIE0_PARF + PARF_LTSSM);
  return Up ? R_OK : R_NO_LINK;
}

// ---------------------------------------------------------------------------------------------
// S9: iATU for bus 1 (dw_pcie_config_ecam_iatu():420-444) + config read + ECAM blocker (4660e50cf818)
// ---------------------------------------------------------------------------------------------

STATIC
BOOLEAN
AtuProgramRegion (
  IN  UINTN   Index,
  IN  UINT32  Type,
  IN  UINT32  Base,
  IN  UINT32  Size,
  IN  UINT32  Target,
  IN  UINT32  Ctrl2Extra,
  OUT UINT32  *Readback        // CTRL1, CTRL2, LIMIT
  )
{
  UINTN   A;
  UINTN   R;

  A = ATU_OB (Index);
  Wr32 (A + ATU_LOWER_BASE, Base);
  Wr32 (A + ATU_UPPER_BASE, 0);
  Wr32 (A + ATU_LIMIT, Base + Size - 1);
  Wr32 (A + ATU_UPPER_LIMIT, 0);
  Wr32 (A + ATU_LOWER_TARGET, Target);
  Wr32 (A + ATU_UPPER_TARGET, 0);
  Wr32 (A + ATU_CTRL1, Type);
  Wr32 (A + ATU_CTRL2, ATU_ENABLE | Ctrl2Extra);
  for (R = 0; R < 5; R++) {                     // LINK_WAIT_MAX_IATU_RETRIES x 9 ms (pcie-designware.h:69-70)
    if ((Rd32 (A + ATU_CTRL2) & ATU_ENABLE) != 0) {
      break;
    }

    gBS->Stall (9000);
  }

  Readback[0] = Rd32 (A + ATU_CTRL1);
  Readback[1] = Rd32 (A + ATU_CTRL2);
  Readback[2] = Rd32 (A + ATU_LIMIT);
  return (BOOLEAN)((Readback[1] & ATU_ENABLE) != 0);
}

// Region 0 = config window for bus 1 at 0x60100000 (read back into AtuCtrl1/AtuCtrl2/AtuLimit)
STATIC
BOOLEAN
AtuProgram (
  IN UINT32  Size,
  IN UINT32  Target,
  IN UINT32  Ctrl2Extra
  )
{
  UINT32   Rb[3];
  BOOLEAN  Ok;

  Ok           = AtuProgramRegion (0, ATU_TYPE_CFG0, (UINT32)PCIE0_CFG, Size, Target, Ctrl2Extra, Rb);
  mSt.AtuCtrl1 = Rb[0];
  mSt.AtuCtrl2 = Rb[1];
  mSt.AtuLimit = Rb[2];
  return Ok;
}

// r6: read-only EP config extras for the Wi-Fi driver match (qcwlan6800 INF: PCI\VEN_17CB&DEV_1101&SUBSYS_010817CB,
// REV_00/01) and its interrupt capability. CFG0 reads through iATU0 (bus 1) only; nothing is ever written to the EP.
STATIC
VOID
EpCfgExtras (
  VOID
  )
{
  UINT32  Off;
  UINT32  V;
  UINTN   Guard;

  mSt.Blk[0] = Rd32 (PCIE0_CFG + 0x04);         // command | status << 16
  mSt.Blk[1] = Rd32 (PCIE0_CFG + 0x2C);         // subsystem vendor | subsystem id << 16
  mSt.Blk[2] = 0;
  mSt.Blk[3] = 0;
  if ((mSt.Blk[0] & (BIT4 << 16)) != 0) {       // status bit 4 = capabilities list
    Off = Rd32 (PCIE0_CFG + 0x34) & 0xFC;
    for (Guard = 0; (Off >= 0x40) && (Guard < 48); Guard++) {
      V = Rd32 (PCIE0_CFG + Off);
      if (((V & 0xFF) == 0x05) && ((mSt.Blk[2] & 0xFFFF) == 0)) {
        mSt.Blk[2] |= Off;                      // MSI: Message Control = V >> 16
        mSt.Blk[3]  = V;
      } else if (((V & 0xFF) == 0x11) && ((mSt.Blk[2] >> 16) == 0)) {
        mSt.Blk[2] |= Off << 16;                // MSI-X
      }

      Off = (V >> 8) & 0xFC;
    }
  }

  mSt.Flags |= FL_EP_CFG;
}

STATIC
UINT8
StepS9Cfg (
  IN BOOLEAN  Blocker
  )
{
  UINTN  P;

  P = PCIE0_PARF;
  // ECAM layout (MCFG base 0x60000000, bus 0 = DBI, bus 1 = +1 MiB): CFG0 + shift mode, 1 MiB
  if (!AtuProgram (SIZE_1MB, 0, ATU_CFG_SHIFT_MODE)) {
    return R_ATU_ERR;
  }

  if ((mSt.AtuCtrl2 & ATU_CFG_SHIFT_MODE) != 0) {
    mSt.Flags |= FL_SHIFT_OK;
  } else {
    // No shift mode: 4 KiB window on 01:00.0 only (classic dw_pcie_other_conf_map_bus():744-757)
    mSt.Flags |= FL_ATU_FALLBACK;
    if (!AtuProgram (SIZE_4KB, ATU_BUS (1), 0)) {
      return R_ATU_ERR;
    }
  }

  // Region 1 = the single 1:1 MEM window (dw_pcie_iatu_setup(); DT ranges). No IO window: Windows does not need it.
  if (AtuProgramRegion (1, ATU_TYPE_MEM, (UINT32)PCIE0_MEM_BASE, (UINT32)PCIE0_MEM_SIZE, (UINT32)PCIE0_MEM_BASE, 0, mSt.AtuMem)) {
    mSt.Flags |= FL_MEM_ATU_OK;
  }

  mSt.Ep[0] = Rd32 (PCIE0_CFG + 0x00);
  mSt.Ep[1] = Rd32 (PCIE0_CFG + 0x08);
  mSt.Ep[2] = Rd32 (PCIE0_CFG + 0x0C);
  mSt.Ep[3] = Rd32 (PCIE0_CFG + 0x10);
  if (!Blocker && (mSt.Ep[0] == QCA6390_ID)) {
    EpCfgExtras ();                             // r6: 0x04, 0x2C, MSI/MSI-X (Blk[] is free without the blocker)
  }

  if (Blocker) {
    // Bus 0 devfn != 00.0 (DBI+4K .. DBI+1M-1) -> all-ones. ATU regs (DBI+0x1000) become unreachable
    // from the CPU, so everything above was read first.
    mSt.Flags |= FL_BLOCKER;
    Wr32 (P + PARF_ECAM_BASE, (UINT32)PCIE0_DBI);
    Wr32 (P + PARF_ECAM_BASE_HI, 0);
    Wr32 (P + PARF_BLOCK_SLV_AXI_WR_BASE, (UINT32)PCIE0_DBI + SIZE_4KB);
    Wr32 (P + PARF_BLOCK_SLV_AXI_WR_BASE_HI, 0);
    Wr32 (P + PARF_BLOCK_SLV_AXI_RD_BASE, (UINT32)PCIE0_DBI + SIZE_4KB);
    Wr32 (P + PARF_BLOCK_SLV_AXI_RD_BASE_HI, 0);
    Wr32 (P + PARF_BLOCK_SLV_AXI_WR_LIMIT, (UINT32)PCIE0_DBI + SIZE_1MB - 1);
    Wr32 (P + PARF_BLOCK_SLV_AXI_WR_LIMIT_HI, 0);
    Wr32 (P + PARF_BLOCK_SLV_AXI_RD_LIMIT, (UINT32)PCIE0_DBI + SIZE_1MB - 1);
    Wr32 (P + PARF_BLOCK_SLV_AXI_RD_LIMIT_HI, 0);
    Rmw32 (P + PARF_SYS_CTRL, 0, PCIE_ECAM_BLOCKER_EN);
    mSt.Blk[0] = Rd32 (P + PARF_SYS_CTRL);
    mSt.Blk[1] = Rd32 (P + PARF_ECAM_BASE);
    mSt.Blk[2] = Rd32 (P + PARF_BLOCK_SLV_AXI_RD_BASE);
    mSt.Blk[3] = Rd32 (P + PARF_BLOCK_SLV_AXI_RD_LIMIT);
    if ((mSt.Blk[0] & PCIE_ECAM_BLOCKER_EN) != 0) {
      mSt.Flags |= FL_BLOCKER_OK;
    }

    mSt.RpIdAfterBlk = Rd32 (PCIE0_DBI);
    mSt.EpIdAfterBlk = Rd32 (PCIE0_CFG);
  }

  if (PIPA_PCIE_PROBE_MIRROR != 0) {
    // May fault (SError) if nothing answers with all-ones: only for an explicit D3d-probe build.
    mSt.Flags |= FL_PROBE_MIRROR;
    Publish ();
    if (((mSt.Flags & FL_BLOCKER_OK) != 0)) {
      mSt.Probe[0] = Rd32 (PCIE0_DBI + 0x8000);   // bus 0 dev 1
    }

    if ((mSt.Flags & FL_SHIFT_OK) != 0) {
      mSt.Probe[1] = Rd32 (PCIE0_CFG + 0x8000);   // bus 1 dev 1 (QCA6390 mirror?)
    }
  }

  return (mSt.Ep[0] == QCA6390_ID) ? R_OK : R_BAD_ID;
}

STATIC
BOOLEAN
ConOk (
  VOID
  );

// ---------------------------------------------------------------------------------------------
// S10: SMMU audit, READ ONLY (Linux reads the same registers: arm-smmu-qcom.c qcom_smmu_cfg_probe():506)
// ---------------------------------------------------------------------------------------------

STATIC
BOOLEAN
SmrMatches (
  IN UINT32  Smr,
  IN UINT32  Sid
  )
{
  UINT32  Mask;

  Mask = (Smr >> 16) & 0x7FFF;
  return (BOOLEAN)(((Smr & SMR_VALID) != 0) && (((Smr ^ Sid) & 0xFFFF & ~Mask) == 0));
}

// Guard for S11 (non-EXIDS layout, arm-smmu.h:100-103: ID 15:0, MASK 30:16, VALID 31): the whole set
// {x : (x & ~Mask) == (Id & ~Mask)} must lie inside 0x1C00..0x1C7F.
STATIC
BOOLEAN
SmrGuardOk (
  IN UINT32  Smr
  )
{
  UINT32  Id;
  UINT32  Mask;

  Id   = Smr & 0xFFFF;
  Mask = (Smr >> 16) & 0x7FFF;
  return (BOOLEAN)(((Smr & SMR_VALID) != 0) && ((Mask & ~0x7FU) == 0) && (((Id & ~Mask) & ~0x7FU) == SMMU_SID_RP));
}

#if PIPA_PCIE_SMMU_BYPASS >= 7
// ---------------------------------------------------------------------------------------------
// S9b (r11): READ ONLY. The table that turns the BDF of a PCIe requester into the SMMU SID (qcom_pcie_config_sid_1_9_0(), pcie-qcom.c:
// 1078-1147, reads and writes the same registers). Entry = BDF << 16 | (SID - 0x1C00) << 8 | next, index = crc8 (BDF); for our iommu-map
// Linux writes [0x00] = 0 (RP -> 0x1C00) and [0x15] = 0x01000100 (EP 01:00.0 -> 0x1C01). This driver writes nothing in PARF+0x2000..0x2C00.
// Runs only after S9 OK (= GDSC, clocks, PHY and link by our own steps) and after a fresh look at GDSC and the controller clocks.
// r13: StepS9bBdfSid() itself still writes nothing; a PIPA_PCIE_BDF_WRITE=1 build calls BdfWrite9b() after it.
// ---------------------------------------------------------------------------------------------

#if PIPA_PCIE_BDF_WRITE != 0
STATIC
UINT8
BdfClocks (
  VOID
  );

#endif
STATIC
UINT8
StepS9bBdfSid (
  VOID
  )
{
  UINT32  I;
  UINT32  V;
  UINT32  Other;

  if (mSt.Result[9] != R_OK) {
    return R_SKIPPED;
  }

#if PIPA_PCIE_BDF_WRITE != 0
  if (BdfClocks () != R_OK) {
    return R_CLK_STUCK;                         // stricter than BranchOn() below, which also takes HW_CTL or the FSM state for "on"
  }

#endif
  if (((Rd32 (GCC_BASE + GCC_PCIE_0_GDSCR) & GDSC_PWR_ON) == 0) || !BranchOn (GCC_PCIE0_CFG_AHB_CBCR) || !BranchOn (GCC_PCIE0_AUX_CBCR) ||
      !BranchOn (GCC_PCIE0_SLV_AXI_CBCR) || !BranchOn (GCC_PCIE0_MSTR_AXI_CBCR))
  {
    return R_CLK_STUCK;
  }

  if (!RangeUsable (PCIE0_PARF, PCIE0_CTL_SIZE)) {
    return R_NO_MMIO;
  }

  mSt.S7Ltssm = Rd32 (PCIE0_PARF + PARF_LTSSM);
  mSt.S7Cfg   = Rd32 (PCIE0_PARF + PARF_BDF_TO_SID_CFG);
  Other       = 0;
  for (I = 0; I < BDF_TO_SID_ENTRIES; I++) {
    V = Rd32 (PCIE0_PARF + PARF_BDF_TO_SID (I));
    if (I == 0) {
      mSt.S7Entry[0] = V;
    } else if (I == BDF_TO_SID_EP_IDX) {
      mSt.S7Entry[1] = V;
    }

    if (V == 0) {
      continue;
    }

    if (mSt.S7Count < ARRAY_SIZE (mSt.S7NonZero)) {
      mSt.S7NonZero[mSt.S7Count][0] = BIT31 | I;
      mSt.S7NonZero[mSt.S7Count][1] = V;
    }

    mSt.S7Count++;
    if ((I != BDF_TO_SID_EP_IDX) || (V != BDF_TO_SID_EP)) {
      Other++;
    }
  }

  mSt.S7Info |= S7_DONE;
  if ((mSt.S7Cfg & BDF_TO_SID_BYPASS) != 0) {
    mSt.S7Info |= S7_BDF_BYPASS | S7_BDF_OTHER;
  } else if (Other != 0) {
    mSt.S7Info |= S7_BDF_OTHER;
  } else {
    mSt.S7Info |= (mSt.S7Count == 0) ? S7_BDF_ZERO : S7_BDF_OK;
  }

  return R_OK;
}

#if PIPA_PCIE_BDF_WRITE != 0
// ---------------------------------------------------------------------------------------------
// S9b write (r13), same logic as pipasmmu/bdf_core.c (proven against its host model): gates, 256 old values to RAM, 256 x 0, then
// [0x15] = 0x01000100, dsb after every write, readback of all 256 and of CFG; any difference: the old values go back, with their own
// readback. CFG is never written. Only registers that this driver has read before in every boot; the only new accesses are the writes to
// PARF + 0x2000..0x23FC. PARF without its clocks hangs the SoC, so every phase starts with BdfClocks() (GCC only), and HW_CTL or the FSM
// state never count as "on" (BranchOn() above is not good enough).
// RP MSI: no write of this driver touches an MSI capability of the root port or DBI 0x820..0x828, so MSI is off if it is off after the
// BCR reset of S4 (assumption: the reset value, as in the PCIe specification). The EP has BME = 0 (gate), so no device can send anything.
// ---------------------------------------------------------------------------------------------

STATIC UINT32  mBdfOld[BDF_TO_SID_ENTRIES];

STATIC
UINT32
BdfWanted (
  IN UINTN  I
  )
{
  return (I == BDF_TO_SID_EP_IDX) ? BDF_TO_SID_EP : 0;
}

STATIC
UINT8
BdfClocks (
  VOID
  )
{
  STATIC CONST UINT32  Off[7]  = {
    GCC_PCIE_0_GDSCR, GCC_PCIE_0_BCR, GCC_BRANCH_VOTE_1, GCC_PCIE0_CFG_AHB_CBCR, GCC_PCIE0_AUX_CBCR, GCC_PCIE0_SLV_AXI_CBCR, GCC_PCIE0_MSTR_AXI_CBCR
  };
  STATIC CONST UINT32  Vote[7] = { 0, 0, 0, VOTE_PCIE0_CFG_AHB, VOTE_PCIE0_AUX, VOTE_PCIE0_SLV_AXI, VOTE_PCIE0_MSTR_AXI };
  UINTN                K;

  for (K = 0; K < 7; K++) {
    mSt.BwGcc[K] = Rd32 (GCC_BASE + Off[K]);
  }

  if (((mSt.BwGcc[0] & GDSC_PWR_ON) == 0) || ((mSt.BwGcc[0] & GDSC_SW_COLLAPSE) != 0) || ((mSt.BwGcc[1] & BIT0) != 0)) {
    return R_BDF_GDSC;                          // all ones has bit 0 too
  }

  if (mSt.BwGcc[2] == MAX_UINT32) {
    return R_BDF_CLK;
  }

  for (K = 3; K < 7; K++) {
    if (((mSt.BwGcc[K] & CBCR_CLK_OFF) != 0) || (((mSt.BwGcc[K] & CBCR_CLK_ENABLE) == 0) && ((mSt.BwGcc[2] & Vote[K]) == 0))) {
      return R_BDF_CLK;
    }
  }

  return R_OK;
}

// Clocks, then the one PARF register that shows the link.
STATIC
UINT8
BdfAlive (
  VOID
  )
{
  mSt.BwGate = BdfClocks ();
  if (mSt.BwGate == R_OK) {
    mSt.BwLtssm = Rd32 (PCIE0_PARF + PARF_LTSSM);
    if ((mSt.BwLtssm & 0x13F) != 0x111) {      // all ones fails too
      mSt.BwGate = R_BDF_LINK;
    }
  }

  return (UINT8)mSt.BwGate;
}

// Everything that must hold right before the first write.
STATIC
UINT8
BdfGates (
  VOID
  )
{
  UINT32  V;

  if (BdfAlive () != R_OK) {
    return (UINT8)mSt.BwGate;
  }

  if (((mSt.BwGcc[3] | mSt.BwGcc[5]) & CBCR_HW_CTL) != 0) {
    return R_BDF_HWCTL;
  }

  V = Rd32 (PCIE0_PARF + PARF_BDF_TO_SID_CFG);
  if ((V == MAX_UINT32) || ((V & BDF_TO_SID_BYPASS) != 0)) {
    return R_BDF_CFG;
  }

  if (V != mSt.S7Cfg) {
    return R_BDF_MOVED;
  }

  mSt.BwEpCmd = Rd32 (PCIE0_CFG + 0x04);        // the register that S9 has read, once more
  return ((mSt.BwEpCmd == MAX_UINT32) || ((mSt.BwEpCmd & BIT2) != 0)) ? R_BDF_EP : R_OK;
}

// The only write. Address: the 256 entries. Value: 0, the wanted value, or the saved old value of that entry.
STATIC
VOID
BdfWr (
  IN UINTN   Address,
  IN UINT32  Value
  )
{
  UINTN  I;

  I = (Address - (PCIE0_PARF + PARF_BDF_TO_SID (0))) / sizeof (UINT32);
  if (((mSt.BwInfo & BW_SAVED) == 0) || ((Address & 3) != 0) || (Address < PCIE0_PARF + PARF_BDF_TO_SID (0)) || (I >= BDF_TO_SID_ENTRIES) ||
      ((Value != 0) && (Value != BdfWanted (I)) && (Value != mBdfOld[I])))
  {
    mSt.BwInfo |= BW_BLOCKED;
    return;
  }

  mSt.BwWrites++;
  Wr32 (Address, Value);                        // ends with dsb sy
}

// Readback N (0: right after the write, 1: after S11): TRUE = clocks and link fine, all 256 entries wanted, CFG unchanged.
STATIC
BOOLEAN
BdfReadback (
  IN UINTN  N
  )
{
  UINTN   I;
  UINT32  V;
  UINT32  Diff;

  if (BdfAlive () != R_OK) {
    return FALSE;                               // BwDiff[N] stays BW_NOT_READ
  }

  Diff = 0;
  for (I = 0; I < BDF_TO_SID_ENTRIES; I++) {
    V = Rd32 (PCIE0_PARF + PARF_BDF_TO_SID (I));
    if ((I == 0) || (I == BDF_TO_SID_EP_IDX)) {
      ((N == 0) ? mSt.BwNew : mSt.BwAfter)[(I == 0) ? 0 : 1] = V;
    }

    if (V != BdfWanted (I)) {
      Diff = ((Diff == 0) ? (BIT31 | ((UINT32)I << 16)) : Diff) + 1;
    }
  }

  mSt.BwDiff[N] = Diff;
  mSt.BwCfg[N]  = Rd32 (PCIE0_PARF + PARF_BDF_TO_SID_CFG);
  return (BOOLEAN)((Diff == 0) && (mSt.BwCfg[N] == mSt.S7Cfg));
}

STATIC
VOID
BdfRollback (
  VOID
  )
{
  UINTN  I;

  mSt.BwInfo       |= BW_ROLLED;
  mSt.BwNotRestored = BDF_TO_SID_ENTRIES + 1;
  mSt.BwGate        = BdfClocks ();
  if (mSt.BwGate != R_OK) {
    return;                                     // PARF must not be touched now
  }

  for (I = 0; I < BDF_TO_SID_ENTRIES; I++) {
    BdfWr (PCIE0_PARF + PARF_BDF_TO_SID (I), mBdfOld[I]);
  }

  mSt.BwGate = BdfClocks ();
  if (mSt.BwGate != R_OK) {
    return;
  }

  mSt.BwNotRestored = 0;
  for (I = 0; I < BDF_TO_SID_ENTRIES; I++) {
    if (Rd32 (PCIE0_PARF + PARF_BDF_TO_SID (I)) != mBdfOld[I]) {
      mSt.BwNotRestored++;
    }
  }

  if (Rd32 (PCIE0_PARF + PARF_BDF_TO_SID_CFG) != mSt.S7Cfg) {
    mSt.BwNotRestored++;                        // never written here, so this would be a surprise: not called restored
  }
}

// R_OK = the table is the wanted one and readback 1 says so.
STATIC
UINT8
BdfWrite9b (
  VOID
  )
{
  UINTN   I;
  UINT32  Other;
  UINT8   R;

  SetMem32 (mSt.BwOld, 8 * sizeof (UINT32), BW_NOT_READ);      // BwOld, BwNew, BwAfter, BwDiff
  SetMem32 (mSt.BwCfg, sizeof (mSt.BwCfg), BW_NOT_READ);
  if (mSt.Result[9] != R_OK) {
    return R_SKIPPED;
  }

  if (!ConOk ()) {
    return R_NO_PROTO;                          // a write that cannot be announced is not made
  }

  if (!RangeUsable (PCIE0_PARF, PCIE0_CTL_SIZE)) {
    return R_NO_MMIO;
  }

  R = BdfGates ();
  if (R != R_OK) {
    return R;
  }

  if ((mSt.S7Info & S7_DONE) == 0) {
    return R_BDF_MOVED;                         // the first look did not read the table, and now all gates are fine
  }

  Other = 0;
  for (I = 0; I < BDF_TO_SID_ENTRIES; I++) {
    mBdfOld[I] = Rd32 (PCIE0_PARF + PARF_BDF_TO_SID (I));
    if (mBdfOld[I] == MAX_UINT32) {
      return R_BDF_ONES;
    }

    if (mBdfOld[I] != BdfWanted (I)) {
      Other++;
    }
  }

  mSt.BwInfo |= BW_SAVED;
  mSt.BwOld[0] = mBdfOld[0];
  mSt.BwOld[1] = mBdfOld[BDF_TO_SID_EP_IDX];
  if (Other == 0) {
    mSt.BwInfo |= BW_ALREADY;
    if (!BdfReadback (0)) {
      return R_BDF_MOVED;
    }

    mSt.BwInfo |= BW_BACK1_OK;
    return R_OK;
  }

  Print (
    L"    S9b WRITE: PARF 0x%08x..0x%08x <- 256 x 0, then [0x15] 0x%08x <- 0x%08x. If the screen stops here, one of these writes hung\n",
    (UINT32)(PCIE0_PARF + PARF_BDF_TO_SID (0)), (UINT32)(PCIE0_PARF + PARF_BDF_TO_SID (BDF_TO_SID_ENTRIES - 1)),
    (UINT32)(PCIE0_PARF + PARF_BDF_TO_SID (BDF_TO_SID_EP_IDX)), BDF_TO_SID_EP
    );
  gBS->Stall (S8_PAUSE_US);
  R = BdfGates ();                              // fresh: the line above took time
  if (R != R_OK) {
    return R;
  }

  for (I = 0; I < BDF_TO_SID_ENTRIES; I++) {
    if (Rd32 (PCIE0_PARF + PARF_BDF_TO_SID (I)) != mBdfOld[I]) {
      return R_BDF_MOVED;
    }
  }

  mSt.BwInfo |= BW_WRITTEN;
  for (I = 0; I < BDF_TO_SID_ENTRIES; I++) {
    BdfWr (PCIE0_PARF + PARF_BDF_TO_SID (I), 0);               // Linux order: everything 0, then the entry
  }

  BdfWr (PCIE0_PARF + PARF_BDF_TO_SID (BDF_TO_SID_EP_IDX), BDF_TO_SID_EP);
  if (BdfReadback (0) && ((mSt.BwInfo & BW_BLOCKED) == 0)) {
    mSt.BwInfo |= BW_BACK1_OK;
    return R_OK;
  }

  BdfRollback ();
  if ((mSt.BwInfo & BW_BLOCKED) != 0) {
    return R_BDF_BLOCKED;
  }

  return (mSt.BwNotRestored != 0) ? R_BDF_NOTREST : R_BDF_RESTORED;
}

STATIC
BOOLEAN
BdfOk (
  VOID
  )
{
  return (BOOLEAN)(((mSt.BwInfo & 0xFF) == R_OK) && ((mSt.BwInfo & BW_BACK1_OK) != 0));
}

#endif

#endif

STATIC
UINT8
StepS10SmmuRead (
  VOID
  )
{
  UINT32  N;
  UINT32  I;
  UINT32  Smr;
  UINT32  K;
  UINT32  V;

  if (!RangeUsable (SMMU_BASE, SMMU_GR0_SIZE)) {
    return R_NO_MMIO;
  }

  mSt.SmmuScr0   = Rd32 (SMMU_BASE + SMMU_SCR0);
  if ((mSt.SmmuScr0 & SCR0_EXIDENABLE) != 0) {
    mSt.Flags |= FL_SMMU_EXIDS;                 // SMR bit31 is MASK[15], not VALID: matches below unreliable
  }

  mSt.SmmuId0    = Rd32 (SMMU_BASE + SMMU_ID0);
  if (PIPA_PCIE_PROBE_MIRROR == 0) {
    mSt.Probe[0] = Rd32 (SMMU_BASE + SMMU_ID1);  // r5: ID1 (NUMCB, NUMS2CB, page size) - read only, as Linux
  }

  N              = mSt.SmmuId0 & 0xFF;           // ID0.NUMSMRG (arm-smmu.h:57)
  K              = 0;
  V              = 0;
  for (I = 0; (I < N) && (I < 128); I++) {      // r4: always the whole table (valid count), max 4 matches kept
    Smr = Rd32 (SMMU_BASE + SMMU_SMR (I));
    if ((Smr & SMR_VALID) != 0) {
      V++;
    }

    if ((K < 4) && (SmrMatches (Smr, SMMU_SID_RP) || SmrMatches (Smr, SMMU_SID_EP))) {
      mSt.SmmuMatch[K] = I | BIT31;
      mSt.SmmuSmr[K]   = Smr;
      mSt.SmmuS2cr[K]  = Rd32 (SMMU_BASE + SMMU_S2CR (I));
      if ((mSt.SmmuPrio == 0) && SmrMatches (Smr, SMMU_SID_RP)) {
        mSt.SmmuPrio = (UINT8)(0x80 | K);      // 0x1C00 = priority SID (no config_sid_1_9_0)
        mSt.Flags   |= FL_SMMU_PRIO;
      }

      if (SmrGuardOk (Smr)) {
        mSt.SmmuGuard |= (UINT8)(1U << K);
      } else {
        mSt.Flags |= FL_SMMU_WIDE;
      }

      K++;
    }
  }

  mSt.SmmuNumSmr = N | (V << 16);
  return R_OK;
}

// ---------------------------------------------------------------------------------------------
// S11: SMMU bypass for 0x1C00/0x1C01 - OFF by default (only a PIPA_PCIE_SMMU_BYPASS=1 build, i.e.
// D3dsmmu; no file switch since r3). Only rewrites S2CR of SMRs that already match (no new SMR) AND pass
// SmrGuardOk() (matched set inside 0x1C00..0x1C7F); TYPE=BYPASS, CBNDX=0 like arm_smmu_write_s2cr().
// Refused under sCR0.EXIDENABLE (different SMR layout).
// Qualcomm firmware may turn BYPASS into FAULT (arm-smmu-qcom.c:478-497): then FL_SMMU_QUIRK is set
// and the S2CR is restored; context-bank bypass emulation is NOT done here.
// ---------------------------------------------------------------------------------------------

#if PIPA_PCIE_SMMU_BYPASS < 5                   // modes 5..7 never write S2CR BYPASS, not even to get FAULT back
STATIC
UINT8
StepS11SmmuBypass (
  VOID
  )
{
  UINTN   K;
  UINT32  I;
  UINT32  Old;

  if (((mSt.Flags & FL_SMMU_EXIDS) != 0) || (mSt.SmmuGuard == 0)) {
    return R_BAD_ADDR;                          // no SMR safely limited to 0x1C00..0x1C7F: change nothing
  }

  for (K = 0; (K < 4) && (mSt.SmmuMatch[K] != 0); K++) {
    if ((mSt.SmmuGuard & (1U << K)) == 0) {
      continue;                                 // shared/wide SMR (other masters): never touch
    }

    I   = mSt.SmmuMatch[K] & 0xFF;
    Old = mSt.SmmuS2cr[K];
    Wr32 (SMMU_BASE + SMMU_S2CR (I), (Old & ~(S2CR_TYPE_MASK | S2CR_CBNDX_MASK)) | (1U << S2CR_TYPE_SHIFT));
    mSt.SmmuS2crAfter[K] = Rd32 (SMMU_BASE + SMMU_S2CR (I));
    if (((mSt.SmmuS2crAfter[K] & S2CR_TYPE_MASK) >> S2CR_TYPE_SHIFT) != 1) {
      mSt.Flags |= FL_SMMU_QUIRK;
      Wr32 (SMMU_BASE + SMMU_S2CR (I), Old);
    }
  }

  return ((mSt.Flags & FL_SMMU_QUIRK) != 0) ? R_SMMU_QUIRK : R_OK;
}

// S2CR restore that also works under the QHEE quirk: there a FAULT write is ignored, so FAULT is requested by
// writing BYPASS, which the firmware turns into FAULT (arm-smmu-qcom.c v7.1 qcom_smmu_write_s2cr():557-563).
// Only used when the BYPASS write just read back as FAULT (FaultConv), i.e. the conversion was seen here.
STATIC
VOID
S2crRestore (
  IN UINT32   I,
  IN UINT32   Old,
  IN BOOLEAN  FaultConv
  )
{
  UINT32  V;

  V = Old;
  if (FaultConv && (((Old & S2CR_TYPE_MASK) >> S2CR_TYPE_SHIFT) == S2CR_TYPE_FAULT)) {
    V = (Old & ~S2CR_TYPE_MASK) | (S2CR_TYPE_BYPASS << S2CR_TYPE_SHIFT);
  }

  Wr32 (SMMU_BASE + SMMU_S2CR (I), V);
}

#endif

#if PIPA_PCIE_SMMU_BYPASS < 6                   // modes 6 and 7 configure no context bank
// S11 v3 (r5, PIPA_PCIE_SMMU_BYPASS=3): bypass emulated through a context bank, as Linux does under the quirk
// (arm-smmu-qcom.c v7.1 qcom_smmu_cfg_probe():486-497 and qcom_smmu_write_s2cr():545-556; commits f9081b8ff593,
// aded8c7c2b72): CB SCTLR = 0 FIRST (M=0: no translation; also no fault reporting), then GR1 CBAR = TYPE
// S1_TRANS_S2_BYPASS and nothing else (VMID 0, no CBA2R write, exactly Linux), then S2CR = TYPE TRANS, CBNDX = CB,
// PRIVCFG 0. Linux takes CB NUMCB-1 without looking; here the CB must be free: SCTLR.M = 0 and no valid SMR
// (other than ours) whose S2CR is TRANS to it. Candidates NUMCB-1 down to NUMCB-8, never a stage-2-only CB,
// only register pages inside the GCD MMIO map. The SMR at index I is already valid with S2CR = FAULT.
// Returns R_OK when SCTLR.M reads 0, CBAR TYPE reads S1_TRANS_S2_BYPASS (or S1_TRANS_S2_TRANS: a hypervisor
// nesting its own stage 2), S2CR reads TRANS/CB and the SMR still reads as written; otherwise the caller rolls
// back (CbWritten tells whether CBAR/SCTLR must be restored from SmmuS2cr[2]/[1]).
STATIC
UINT8
S11CbFallback (
  IN  UINT32   I,
  OUT UINTN    *Gr1,
  OUT UINTN    *CbBase,
  OUT UINT32   *Cb,
  OUT BOOLEAN  *CbWritten
  )
{
  UINT32   Id1;
  UINT32   Pg;
  UINT32   NumPage;
  UINT32   NumCb;
  UINT32   Lo;
  UINT32   C;
  UINT32   J;
  UINT32   N;
  UINT32   S2;
  UINT32   Sctlr;
#if PIPA_PCIE_SMMU_BYPASS < 4
  UINT32   Want;
  UINT32   T;
#endif
  BOOLEAN  Used;

  *CbWritten = FALSE;
  Id1        = Rd32 (SMMU_BASE + SMMU_ID1);
  Pg         = ((Id1 & ID1_PAGESIZE) != 0) ? 16 : 12;
  NumPage    = 1U << (ID1_NUMPAGENDXB (Id1) + 1);
  NumCb      = ID1_NUMCB (Id1);
  *Gr1       = SMMU_BASE + ((UINTN)1 << Pg);
  // r6: explicit bound against the firmware SMMU RegisterMap (SMMU_MAP_SIZE) in addition to the GCD check
  if ((NumCb == 0) || (ID1_NUMS2CB (Id1) >= NumCb) || (NumCb > NumPage) ||
      (*Gr1 + ((UINTN)1 << Pg) > SMMU_BASE + SMMU_MAP_SIZE) || !SMMU_RANGE_OK (*Gr1, (UINTN)1 << Pg))
  {
    return R_SMMU_NOCB;
  }

  Lo = (NumCb > 8) ? (NumCb - 8) : 0;
  if (Lo < ID1_NUMS2CB (Id1)) {
    Lo = ID1_NUMS2CB (Id1);
  }

  N    = mSt.SmmuNumSmr & 0xFF;
  Used = TRUE;
  for (C = NumCb; C > Lo; C--) {
    *CbBase = SMMU_BASE + ((UINTN)(NumPage + C - 1) << Pg);
    if ((*CbBase + ((UINTN)1 << Pg) > SMMU_BASE + SMMU_MAP_SIZE) || !SMMU_RANGE_OK (*CbBase, (UINTN)1 << Pg)) {
      continue;                                 // r6: outside the RegisterMap or the GCD MMIO map
    }

    if ((Rd32 (*CbBase + SMMU_CB_SCTLR) & CB_SCTLR_M) != 0) {
      continue;                                 // translation enabled: someone owns it
    }

#if PIPA_PCIE_SMMU_BYPASS >= 4
    mSt.Cb4Fsr = Rd32 (*CbBase + SMMU_CB_FSR);
    if ((mSt.Cb4Fsr & CB_FSR_FAULT) != 0) {
      // r8: FSR is UNKNOWN after reset (IHI0062D Table 16-2) and with HUPCF=0 a recorded fault terminates every
      // transaction of the bank (p. 3-111). FSR is write-1-to-clear, i.e. could not be rolled back: take another CB.
      mSt.Cb4Info++;
      continue;
    }

#endif
    Used = FALSE;
    for (J = 0; (J < N) && !Used; J++) {
      if ((J == I) || ((Rd32 (SMMU_BASE + SMMU_SMR (J)) & SMR_VALID) == 0)) {
        continue;
      }

      S2   = Rd32 (SMMU_BASE + SMMU_S2CR (J));
      Used = (BOOLEAN)((((S2 & S2CR_TYPE_MASK) >> S2CR_TYPE_SHIFT) == S2CR_TYPE_TRANS) &&
                       ((S2 & S2CR_CBNDX_MASK) == C - 1));
    }

    if (!Used) {
      break;
    }
  }

  if (Used || (C == Lo)) {
    return R_SMMU_NOCB;
  }

  *Cb             = C - 1;
  *CbBase         = SMMU_BASE + ((UINTN)(NumPage + *Cb) << Pg);
  Sctlr           = Rd32 (*CbBase + SMMU_CB_SCTLR);
  mSt.SmmuS2cr[0] = BIT31 | *Cb;
  mSt.SmmuS2cr[1] = Sctlr;
  mSt.SmmuS2cr[2] = Rd32 (*Gr1 + SMMU_GR1_CBAR (*Cb));
  if ((Sctlr & CB_SCTLR_M) != 0) {
    return R_SMMU_NOCB;                         // changed under us: write nothing
  }

#if PIPA_PCIE_SMMU_BYPASS >= 4
  *CbWritten = FALSE;                           // r8/r9: selection only, writes: S11CbDirect()/StepS11SmmuPair()
  return R_OK;
#else
  Want = (S2CR_TYPE_TRANS << S2CR_TYPE_SHIFT) | *Cb;
  Publish ();                                   // breadcrumb (CB, old SCTLR/CBAR) before the first CB write
  if (ConOk ()) {
    Print (
      L"    S11: S2CR BYPASS read back as FAULT (QHEE quirk) -> fallback: CB[%d] SCTLR 0x%08x -> 0, CBAR 0x%08x -> 0x%08x, S2CR[%d] -> 0x%08x\n",
      *Cb, Sctlr, mSt.SmmuS2cr[2], CBAR_TYPE_S1_TRANS_S2_BYPASS << CBAR_TYPE_SHIFT, I, Want
      );
  }

  *CbWritten       = TRUE;
  mSt.SmmuS2cr[0] |= BIT30;
  mSt.Flags       |= FL_SMMU_CB_WRITTEN;
  Wr32 (*CbBase + SMMU_CB_SCTLR, 0);
  Wr32 (*Gr1 + SMMU_GR1_CBAR (*Cb), CBAR_TYPE_S1_TRANS_S2_BYPASS << CBAR_TYPE_SHIFT);
  Wr32 (SMMU_BASE + SMMU_S2CR (I), Want);
  mSt.SmmuS2crAfter[1] = Rd32 (*CbBase + SMMU_CB_SCTLR);
  mSt.SmmuS2crAfter[2] = Rd32 (*Gr1 + SMMU_GR1_CBAR (*Cb));
  mSt.SmmuS2crAfter[0] = Rd32 (SMMU_BASE + SMMU_S2CR (I));
  T                    = (mSt.SmmuS2crAfter[2] & CBAR_TYPE_MASK) >> CBAR_TYPE_SHIFT;
  if (((mSt.SmmuS2crAfter[1] & CB_SCTLR_M) == 0) &&
      ((T == CBAR_TYPE_S1_TRANS_S2_BYPASS) || (T == CBAR_TYPE_S1_TRANS_S2_TRANS)) &&
      ((mSt.SmmuS2crAfter[0] & (S2CR_TYPE_MASK | S2CR_CBNDX_MASK)) == Want) &&
      (Rd32 (SMMU_BASE + SMMU_SMR (I)) == SMMU_NEW_SMR))
  {
    return R_OK;
  }

  return R_SMMU_CBFAIL;
#endif
}

#endif                                          // not modes 6 and 7

#if (PIPA_PCIE_SMMU_BYPASS == 4) || (PIPA_PCIE_SMMU_BYPASS == 5)
// r8: registers of the context bank written besides CBAR and SCTLR, in write order (TCR before the TTBRs, as
// arm_smmu_write_context_bank(): "it determines the access behaviour of some fields"). Entry 0 lives in GR1.
STATIC CONST struct {
  UINT16    Off;
  UINT16    New;
} mCb4Reg[8] = {
  { 0,                  CBA2R_VA64 },           // CBA2R (GR1 + 0x800 + 4n)
  { SMMU_CB_TCR,        0          },
  { SMMU_CB_TTBR0,      0          },
  { SMMU_CB_TTBR0 + 4,  0          },
  { SMMU_CB_TTBR1,      0          },
  { SMMU_CB_TTBR1 + 4,  0          },
  { SMMU_CB_MAIR0,      0          },
  { SMMU_CB_MAIR0 + 4,  0          }
};

STATIC
UINTN
Cb4Addr (
  IN UINTN   K,
  IN UINTN   Gr1,
  IN UINTN   CbBase,
  IN UINT32  Cb
  )
{
  return (K == 0) ? (Gr1 + SMMU_GR1_CBA2R (Cb)) : (CbBase + mCb4Reg[K].Off);
}

#if PIPA_PCIE_SMMU_BYPASS == 4
// S11 v4 (r8, PIPA_PCIE_SMMU_BYPASS=4): stage 1 context with M=0 from the start; S2CR BYPASS is not tried.
// Values and why (Arm IHI0062D.c; nothing here is needed for a walk, M stays 0):
//   CBA2R.VA64=1  with M=0 and VA64=0 every input address above 32 bits is a translation fault, with VA64=1 there is no
//                 input check (Table 3-1). =3 leaves CBA2R at its UNKNOWN reset value.
//   CBAR 0x1F000  TYPE S1_TRANS_S2_BYPASS, MemAttr 0xF (WB, weakest: the incoming type survives; 0 = Strongly-ordered),
//                 BPSHCFG 0, VMID 0.
//   TTBR0/1 = 0   Table 3-3 also lists the TTBR address itself among the checked addresses; reset value UNKNOWN.
//   TCR, MAIR = 0 not consulted with M=0; written only so that the bank does not depend on UNKNOWN reset values.
//   SCTLR 0x60    full write: also clears MTCFG/MemAttr/SHCFG/xACFG, which do apply with M=0. CFCFG=0: terminate.
// Order: the CB completely, then S2CR (SMR still invalid), then SMR.VALID - as arm_smmu_write_sme(). The SMR is written
// only if S2CR read back as TRANS -> our CB (or FAULT: then the stream still goes nowhere), so the stream can never
// become valid on a CB that was not set up here. If a hypervisor only takes the S2CR of a valid SMR, it is written once more.
// Rollback: SMR, S2CR, CBAR, mCb4Reg[] (CBA2R, TCR, TTBRs, MAIRs), SCTLR last (M was 0 before).
STATIC
UINT8
S11CbDirect (
  IN UINT32  I,
  IN UINT32  OldSmr,
  IN UINT32  OldS2cr
  )
{
  UINTN    Gr1;
  UINTN    CbBase;
  UINTN    K;
  UINT32   Cb;
  UINT32   Want;
  UINT32   T;
  UINT32   V;
  BOOLEAN  Unused;
  BOOLEAN  S2Written;
  UINT8    R;

  Gr1    = 0;
  CbBase = 0;
  Cb     = 0;
  R      = S11CbFallback (I, &Gr1, &CbBase, &Cb, &Unused);   // selection only in this build: writes nothing
  if (R != R_OK) {
    return R;
  }

  for (K = 0; K < 8; K++) {
    mSt.Cb4Old[K] = Rd32 (Cb4Addr (K, Gr1, CbBase, Cb));
  }

  mSt.Cb4Tcr2 = Rd32 (CbBase + SMMU_CB_TCR2);
  Want        = (S2CR_TYPE_TRANS << S2CR_TYPE_SHIFT) | Cb;
  S2Written   = FALSE;
  Publish ();                                   // breadcrumb with every old value before the first write
  if (ConOk ()) {
    Print (
      L"    S11: direct CB[%d]: CBA2R 0x%08x -> 0x%x, CBAR 0x%08x -> 0x%08x, SCTLR 0x%08x -> 0x%02x, then S2CR[%d] = 0x%08x, then SMR[%d] = 0x%08x\n",
      Cb, mSt.Cb4Old[0], CBA2R_VA64, mSt.SmmuS2cr[2], CB4_CBAR, mSt.SmmuS2cr[1], CB4_SCTLR, I, Want, I, SMMU_NEW_SMR
      );
  }

  mSt.SmmuS2cr[0] |= BIT30;
  mSt.Flags       |= FL_SMMU_CB_WRITTEN;
  Wr32 (Cb4Addr (0, Gr1, CbBase, Cb), mCb4Reg[0].New);
  Wr32 (Gr1 + SMMU_GR1_CBAR (Cb), CB4_CBAR);
  for (K = 1; K < 8; K++) {
    Wr32 (Cb4Addr (K, Gr1, CbBase, Cb), mCb4Reg[K].New);
  }

  Wr32 (CbBase + SMMU_CB_SCTLR, CB4_SCTLR);
  for (K = 0; K < 8; K++) {
    V = Rd32 (Cb4Addr (K, Gr1, CbBase, Cb));
    if (K == 0) {
      mSt.Cb4Cba2r = V;
    }

    if (V != mCb4Reg[K].New) {
      mSt.Cb4Diff |= 1U << K;                   // reported; only CBA2R.VA64 is a gate (the rest is unused with M=0)
    }
  }

  mSt.SmmuS2crAfter[1] = Rd32 (CbBase + SMMU_CB_SCTLR);
  mSt.SmmuS2crAfter[2] = Rd32 (Gr1 + SMMU_GR1_CBAR (Cb));
  T                    = (mSt.SmmuS2crAfter[2] & CBAR_TYPE_MASK) >> CBAR_TYPE_SHIFT;
  R                    = R_SMMU_CBFAIL;
  if (((mSt.SmmuS2crAfter[1] & (CB_SCTLR_M | CB_SCTLR_CFCFG)) == 0) && ((mSt.Cb4Cba2r & CBA2R_VA64) != 0) &&
      ((T == CBAR_TYPE_S1_TRANS_S2_BYPASS) || (T == CBAR_TYPE_S1_TRANS_S2_TRANS)))
  {
    S2Written    = TRUE;
    mSt.Cb4Info |= CB4_S2CR_WRITTEN;
    Wr32 (SMMU_BASE + SMMU_S2CR (I), Want);
    mSt.Cb4S2crPre = Rd32 (SMMU_BASE + SMMU_S2CR (I));
    if (((mSt.Cb4S2crPre & (S2CR_TYPE_MASK | S2CR_CBNDX_MASK)) == Want) ||
        (((mSt.Cb4S2crPre & S2CR_TYPE_MASK) >> S2CR_TYPE_SHIFT) == S2CR_TYPE_FAULT))
    {
      mSt.Cb4Info |= CB4_SMR_WRITTEN;
      Wr32 (SMMU_BASE + SMMU_SMR (I), SMMU_NEW_SMR);
      mSt.SmmuSmr[3]       = Rd32 (SMMU_BASE + SMMU_SMR (I));
      mSt.SmmuS2crAfter[3] = Rd32 (SMMU_BASE + SMMU_S2CR (I));
      mSt.SmmuS2crAfter[0] = mSt.SmmuS2crAfter[3];
      if (mSt.SmmuSmr[3] != SMMU_NEW_SMR) {
        R = R_SMMU_REJECT;
        if (mSt.SmmuSmr[3] == OldSmr) {
          mSt.Flags |= FL_SMMU_SMR_IGNORED;
        }
      } else {
        if ((mSt.SmmuS2crAfter[3] & (S2CR_TYPE_MASK | S2CR_CBNDX_MASK)) != Want) {
          mSt.Cb4Info |= CB4_S2CR_AGAIN;
          Wr32 (SMMU_BASE + SMMU_S2CR (I), Want);
          mSt.SmmuS2crAfter[0] = Rd32 (SMMU_BASE + SMMU_S2CR (I));
        }

        if (((mSt.SmmuS2crAfter[0] & (S2CR_TYPE_MASK | S2CR_CBNDX_MASK)) == Want) &&
            (Rd32 (SMMU_BASE + SMMU_SMR (I)) == SMMU_NEW_SMR) &&
            ((Rd32 (CbBase + SMMU_CB_SCTLR) & (CB_SCTLR_M | CB_SCTLR_CFCFG)) == 0))
        {
          mSt.Flags |= FL_SMMU_CREATED | FL_SMMU_VIA_CB;
          return R_OK;
        }
      }
    }
  }

  // Roll back everything that was written, streams first.
  if ((mSt.Cb4Info & CB4_SMR_WRITTEN) != 0) {
    Wr32 (SMMU_BASE + SMMU_SMR (I), OldSmr);
  }

  if (S2Written) {
    Wr32 (SMMU_BASE + SMMU_S2CR (I), OldS2cr);
    if ((((OldS2cr & S2CR_TYPE_MASK) >> S2CR_TYPE_SHIFT) == S2CR_TYPE_FAULT) &&
        (((Rd32 (SMMU_BASE + SMMU_S2CR (I)) & S2CR_TYPE_MASK) >> S2CR_TYPE_SHIFT) != S2CR_TYPE_FAULT))
    {
      S2crRestore (I, OldS2cr, TRUE);           // FAULT write ignored = the QHEE quirk: ask for BYPASS, it stores FAULT
    }
  }

  Wr32 (Gr1 + SMMU_GR1_CBAR (Cb), mSt.SmmuS2cr[2]);
  for (K = 0; K < 8; K++) {
    Wr32 (Cb4Addr (K, Gr1, CbBase, Cb), mSt.Cb4Old[K]);
  }

  Wr32 (CbBase + SMMU_CB_SCTLR, mSt.SmmuS2cr[1]);
  mSt.SmmuSmr[1]   = Rd32 (SMMU_BASE + SMMU_SMR (I));
  mSt.SmmuSmr[0]   = Rd32 (SMMU_BASE + SMMU_S2CR (I));
  mSt.SmmuMatch[1] = Rd32 (Gr1 + SMMU_GR1_CBAR (Cb));
  mSt.SmmuMatch[2] = Rd32 (CbBase + SMMU_CB_SCTLR);
  for (K = 0; K < 8; K++) {
    V = Rd32 (Cb4Addr (K, Gr1, CbBase, Cb));
    if (K == 0) {
      mSt.Cb4Cba2rBack = V;
    }

    if (V != mSt.Cb4Old[K]) {
      mSt.Cb4DiffBack |= 1U << K;
    }
  }

  mSt.Flags |= FL_SMMU_ROLLBACK;
  return R;
}

#endif                                          // mode 4
#endif                                          // modes 4 and 5

#if PIPA_PCIE_SMMU_BYPASS == 8
// ---------------------------------------------------------------------------------------------
// S11 of r12 (PIPA_PCIE_SMMU_BYPASS=8, HALT only). r11 stopped on the device after "S11 ...: start" and before its first write; it read
// GICD_TYPER, CBAR and SCTLR of all banks in use and more registers of the display bank there. Nothing of that is left here.
// The accesses are the minimal SMMU routing sequence (own implementation), once for SID 0x1C00 and once more
// from the start for SID 0x1C01 (0116 calls it in this order):
//   1. R ID0, R ID1                     must be what S10 has read
//   2. for i = 0..N-1:                  R SMR[i], R S2CR[i] (all of them). Lowest VALID=0 index; display SMR (covers 0x820, S2CR TRANS -> CB)
//   3. R SCTLR of that CB               M must be 0; no other register of it, no other bank, no GR1, no GICD, no sCR0
//   4. W S2CR[free] = CB (TRANS), dsb sy, W SMR[free] = VALID | SID (mask 0), dsb sy
//   5. R SMR[free], R S2CR[free]        SMR exact, S2CR & 0x300FF == CB
//   6. only if something is wrong once a write was made: second SID first: W SMR old, W S2CR old, R SMR, R S2CR
// Extra gates cost no access: see Route8(). The S2CR of the free index is printed, not judged (its SMR is not valid).
// A SID that already has one valid SMR with S2CR not FAULT gets no write (the scan is still completed).
// Any "no" before 4: nothing is written. Every access is named on the screen (R/W, address, value of a write) and followed by a pause
// before it happens, its result after it. No console = no access at all. All accesses go through Rd8() and Wr8().
// ---------------------------------------------------------------------------------------------

STATIC CONST UINT32  mSid5[2] = { SMMU_SID_RP, SMMU_SID_EP };
STATIC UINT32        mSnap8[2][128][2];         // [scan for mSid5[K]][index]: SMR, S2CR

// Lets the text reach the panel before the access it announces.
STATIC
VOID
Pause8 (
  VOID
  )
{
  __asm__ __volatile__ ("dsb sy" : : : "memory");
  gBS->Stall (S8_PAUSE_US);
}

// The only read of S11. Possible: ID0, ID1, SMR[0..N-1], S2CR[0..N-1], the one SCTLR. 0xFFFFFFFF = refused (fails every gate).
STATIC
UINT32
Rd8 (
  IN UINTN  Address
  )
{
  UINT32  N;

  N = mSt.SmmuId0 & 0xFF;
  if (((Address & 3) != 0) || (N > 128) ||
      ((Address != SMMU_BASE + SMMU_ID0) && (Address != SMMU_BASE + SMMU_ID1) &&
       !((Address >= SMMU_BASE + SMMU_SMR (0)) && (Address < SMMU_BASE + SMMU_SMR (N))) &&
       !((Address >= SMMU_BASE + SMMU_S2CR (0)) && (Address < SMMU_BASE + SMMU_S2CR (N))) &&
       ((mSt.S8SctlrAt == 0) || (Address != mSt.S8SctlrAt))))
  {
    mSt.S8Info |= S8_BLOCKED;
    return S8_NOT_READ;
  }

  mSt.S8Reads++;
  mSt.S8LastAddr = (UINT32)Address | 1;
  Pause8 ();
  return Rd32 (Address);
}

// One read on a line of its own.
STATIC
UINT32
RdLine8 (
  IN CONST CHAR8  *Name,
  IN UINT32       Index,
  IN UINTN        Address
  )
{
  UINT32  V;

  Print (L"    S11 R %a[%d] 0x%08x = ", Name, Index, (UINT32)Address);
  V = Rd8 (Address);
  Print (L"0x%08x\n", V);
  return V;
}

// The only write of S11: SMR/S2CR of the chosen indices, with exactly the new or the old value.
STATIC
VOID
Wr8 (
  IN CONST CHAR8  *Name,
  IN UINT32       Index,
  IN UINTN        Address,
  IN UINT32       Value
  )
{
  UINTN   K;
  UINT32  *M;

  for (K = 0; K < 2; K++) {
    M = mSt.S5Sme[K];
    if ((M[S5M_INDEX] & BIT29) == 0) {
      continue;                                 // the gates for this SID have not passed
    }

    if (((Address == SMMU_BASE + SMMU_SMR (M[S5M_INDEX] & 0xFF)) && ((Value == SMR5_NEW (mSid5[K])) || (Value == M[S5M_SMR_OLD]))) ||
        ((Address == SMMU_BASE + SMMU_S2CR (M[S5M_INDEX] & 0xFF)) &&
         ((Value == (mSt.S6Disp[S6D_S2CR] & S2CR_CBNDX_MASK)) || (Value == M[S5M_S2_OLD]))))
    {
      break;
    }
  }

  if (K == 2) {
    mSt.S8Info |= S8_BLOCKED;
    return;
  }

  Print (L"    S11 W %a[%d] 0x%08x <- 0x%08x ... ", Name, Index, (UINT32)Address, Value);
  mSt.S8Writes++;
  mSt.S8LastAddr = (UINT32)Address | 2;
  Pause8 ();
  Wr32 (Address, Value);                        // ends with dsb sy
  Print (L"done\n");
}

// Match rule: ((Sid ^ id) & ~mask & 0x7FFF) == 0 of a valid SMR.
STATIC
BOOLEAN
Match8 (
  IN UINT32  Smr,
  IN UINT32  Sid
  )
{
  return (BOOLEAN)(((Smr & SMR_VALID) != 0) && (((Sid ^ Smr) & ~(Smr >> 16) & 0x7FFF) == 0));
}

// Reads SMR[i] and S2CR[i] of the whole table into mSnap8[K], 5 pairs per line, and fills the record.
STATIC
VOID
Scan8 (
  IN UINT32  N,
  IN UINT32  K
  )
{
  UINT32  I;
  UINT32  Smr;
  UINT32  S2;
  UINT32  NDiff;

  NDiff = 0;
  Print (L"    S11 SID 0x%04x: R address=value of SMR[i], S2CR[i], i = 0..%d\n", mSid5[K], N - 1);
  for (I = 0; I < N; I++) {
    Print (L"%a[%02d]R%08x=", ((I % 5) == 0) ? "    " : "  ", I, (UINT32)(SMMU_BASE + SMMU_SMR (I)));
    Smr = Rd8 (SMMU_BASE + SMMU_SMR (I));
    Print (L"%08x R%08x=", Smr, (UINT32)(SMMU_BASE + SMMU_S2CR (I)));
    S2 = Rd8 (SMMU_BASE + SMMU_S2CR (I));
    Print (L"%08x%a", S2, (((I % 5) == 4) || (I == N - 1)) ? "\n" : "");
    mSnap8[K][I][0] = Smr;
    mSnap8[K][I][1] = S2;
    if ((Smr & SMR_VALID) != 0) {
      mSt.S5Map[K][I / 32] |= 1U << (I % 32);
    }

    if (((S2 & S2CR_TYPE_MASK) >> S2CR_TYPE_SHIFT) != S2CR_TYPE_FAULT) {
      mSt.S5Map[K + 2][I / 32] |= 1U << (I % 32);
    }

    if (K == 0) {
      if ((Smr & SMR_VALID) != 0) {
        if (mSt.S5Cnt < ARRAY_SIZE (mSt.S5Valid)) {
          mSt.S5Valid[mSt.S5Cnt][0] = Smr;
          mSt.S5Valid[mSt.S5Cnt][1] = S2;
        }

        mSt.S5Cnt++;
      }
    } else if ((Smr != mSnap8[0][I][0]) || (S2 != mSnap8[0][I][1])) {
      if (NDiff < ARRAY_SIZE (mSt.S5Diff)) {
        mSt.S5Diff[NDiff][0] = BIT31 | I;
        mSt.S5Diff[NDiff][1] = Smr;
        mSt.S5Diff[NDiff][2] = S2;
      }

      NDiff++;
    }
  }

  mSt.S5Cnt |= NDiff << 8;
}

// Index of the first SMR of scan K that covers Sid | number of them << 8 | BIT31; 0 = none.
STATIC
UINT32
Find8 (
  IN UINT32  N,
  IN UINT32  K,
  IN UINT32  Sid
  )
{
  UINT32  I;
  UINT32  R;

  R = 0;
  for (I = 0; I < N; I++) {
    if (Match8 (mSnap8[K][I][0], Sid)) {
      if (R == 0) {
        R = BIT31 | I;
      }

      R += 0x100;
    }
  }

  return R;
}

#if PIPA_PCIE_SMMU8_WIN != 0
// Scan 3 (r12w): SMR and S2CR of all indices once more after the last write, same registers, same rules (printed, 25 ms, access).
// TRUE: the entries written are exactly ours and every other entry that is valid in scan 2 or in scan 3 is unchanged since scan 2
// (Route8() has compared scan 2 with scan 1 in the same way). Nothing is written here.
STATIC
BOOLEAN
FinalScan8 (
  IN UINT32  N
  )
{
  UINT32   I;
  UINT32   K;
  UINT32   Smr;
  UINT32   S2;
  UINT32   NBad;
  UINT32   NSoft;
  UINT64   T0;
  BOOLEAN  Own;
  BOOLEAN  Bad;

  NBad  = 0;
  NSoft = 0;
  T0    = Ticks ();
  Print (L"    S11 scan 3, after the last write: R address=value of SMR[i], S2CR[i], i = 0..%d\n", N - 1);
  for (I = 0; I < N; I++) {
    Print (L"%a[%02d]R%08x=", ((I % 5) == 0) ? "    " : "  ", I, (UINT32)(SMMU_BASE + SMMU_SMR (I)));
    Smr = Rd8 (SMMU_BASE + SMMU_SMR (I));
    Print (L"%08x R%08x=", Smr, (UINT32)(SMMU_BASE + SMMU_S2CR (I)));
    S2 = Rd8 (SMMU_BASE + SMMU_S2CR (I));
    Print (L"%08x%a", S2, (((I % 5) == 4) || (I == N - 1)) ? "\n" : "");
    if ((Smr & SMR_VALID) != 0) {
      mSt.SwMap[I / 32] |= 1U << (I % 32);
    }

    Own = FALSE;
    Bad = FALSE;
    for (K = 0; K < 2; K++) {
      if (((mSt.S5Sme[K][S5M_INDEX] & BIT29) != 0) && ((mSt.S5Sme[K][S5M_INDEX] & 0xFF) == I)) {
        Own             = TRUE;
        mSt.SwOwn[K][0] = Smr;
        mSt.SwOwn[K][1] = S2;
        Bad             = (BOOLEAN)((Smr != SMR5_NEW (mSid5[K])) || ((S2 & S2CR5_MASK) != (mSt.S6Disp[S6D_S2CR] & S2CR_CBNDX_MASK)));
      }
    }

    if (!Own && ((Smr != mSnap8[1][I][0]) || (S2 != mSnap8[1][I][1]))) {
      if (((Smr | mSnap8[1][I][0]) & SMR_VALID) != 0) {
        Bad = TRUE;
      } else {
        NSoft++;
      }
    }

    if (Bad) {
      if (NBad == 0) {
        mSt.SwBad[0] = BIT31 | I;
        mSt.SwBad[1] = Smr;
        mSt.SwBad[2] = S2;
      }

      NBad++;
    }
  }

  mSt.SwInfo |= SW_SCAN_DONE | (NBad << 8) | (NSoft << 16);
  mSt.SwUs    = ElapsedUs (T0);
  if ((NBad != 0) || ((mSt.S8Info & S8_BLOCKED) != 0)) {
    return FALSE;
  }

  mSt.SwInfo |= SW_SCAN_OK;
  return TRUE;
}

// The only case in which Windows gets a PCI0: both SIDs written by this boot, both accepted, scan 3 clean, nothing rolled back.
STATIC
BOOLEAN
RouteOk8 (
  VOID
  )
{
  return (BOOLEAN)((mSt.Result2[1] == R_OK) && ((mSt.Flags & FL_SMMU_CREATED) != 0) && ((mSt.Flags & FL_SMMU_ROLLBACK) == 0) &&
                   ((mSt.SwInfo & SW_SCAN_OK) != 0) && ((mSt.S5Sme[0][S5M_INDEX] & mSt.S5Sme[1][S5M_INDEX] & BIT29) != 0));
}

// TRUE: S11 left something behind that nobody has explained, so no OS may start on top of it. From values already read, no access.
// The one difference that is allowed: SMR back to its old invalid value and S2CR FAULT 0x200FF -> 0x20000 (QHEE clears the CB field).
STATIC
BOOLEAN
Incomplete8 (
  VOID
  )
{
  UINTN   K;
  UINT32  *M;

  if (((mSt.S8Info & S8_BLOCKED) != 0) || ((mSt.SwInfo & (SW_KEPT | (SW_KEPT << 1))) != 0)) {
    return TRUE;
  }

  for (K = 0; (K < 2) && ((mSt.Flags & FL_SMMU_ROLLBACK) != 0); K++) {
    M = mSt.S5Sme[K];
    if ((M[S5M_INDEX] & BIT29) == 0) {
      continue;
    }

    if ((M[S5M_SMR_BACK] != M[S5M_SMR_OLD]) ||
        ((M[S5M_S2_BACK] != M[S5M_S2_OLD]) &&
         (((M[S5M_SMR_BACK] & SMR_VALID) != 0) || (M[S5M_S2_OLD] != 0x000200FF) || (M[S5M_S2_BACK] != 0x00020000))))
    {
      return TRUE;
    }
  }

  return FALSE;
}

#endif
STATIC
VOID
Rollback8 (
  VOID
  )
{
  UINTN   K;
  UINT32  I;
  UINT32  *M;

  for (K = 2; K > 0; K--) {
    M = mSt.S5Sme[K - 1];
    I = M[S5M_INDEX] & 0xFF;
    if ((M[S5M_INDEX] & BIT29) == 0) {
      continue;                                 // nothing written for this SID
    }

#if PIPA_PCIE_SMMU8_WIN != 0
    M[S5M_SMR_BACK] = RdLine8 ("SMR", I, SMMU_BASE + SMMU_SMR (I));
    if (((M[S5M_SMR_BACK] & SMR_VALID) != 0) && (M[S5M_SMR_BACK] != SMR5_NEW (mSid5[K - 1]))) {
      // Valid and not ours right now: whoever put it there needs it, so neither register is written.
      Print (L"    S11 SMR[%d] is 0x%08x, valid and not ours: NOT written back\n", I, M[S5M_SMR_BACK]);
      M[S5M_S2_BACK]  = RdLine8 ("S2CR", I, SMMU_BASE + SMMU_S2CR (I));
      mSt.SwInfo     |= SW_KEPT << (K - 1);
      mSt.S5Fail     |= S5F_NOTRESTORED;
      mSt.Flags      |= FL_SMMU_ROLLBACK;
      continue;
    }

#endif
    Wr8 ("SMR", I, SMMU_BASE + SMMU_SMR (I), M[S5M_SMR_OLD]);      // VALID=0: the stream matches nothing again
    Wr8 ("S2CR", I, SMMU_BASE + SMMU_S2CR (I), M[S5M_S2_OLD]);
    M[S5M_SMR_BACK] = RdLine8 ("SMR", I, SMMU_BASE + SMMU_SMR (I));
    M[S5M_S2_BACK]  = RdLine8 ("S2CR", I, SMMU_BASE + SMMU_S2CR (I));
    if ((M[S5M_SMR_BACK] != M[S5M_SMR_OLD]) || (M[S5M_S2_BACK] != M[S5M_S2_OLD])) {
      mSt.S5Fail |= S5F_NOTRESTORED;
    }

    mSt.Flags |= FL_SMMU_ROLLBACK;
  }
}

// One SID. Extra safety gates are marked [+]; none of them reads anything.
STATIC
UINT8
Route8 (
  IN UINT32  K
  )
{
  UINT32  I;
  UINT32  N;
  UINT32  Id1;
  UINT32  Cb;
  UINT32  Pg;
  UINT32  D;
  UINT32  V;
  UINT32  Own;
  UINTN   Page;
  UINT32  *M;

  M   = mSt.S5Sme[K];
  V   = RdLine8 ("ID0", 0, SMMU_BASE + SMMU_ID0);
  Id1 = RdLine8 ("ID1", 1, SMMU_BASE + SMMU_ID1);
  N   = V & 0xFF;
  if ((V != mSt.SmmuId0) || (Id1 != mSt.Probe[0])) {
    return R_BAD_ADDR;                          // [+] not what S10 has read
  }

  Scan8 (N, K);
  Own = ((K == 1) && ((mSt.S5Sme[0][S5M_INDEX] & BIT29) != 0)) ? (mSt.S5Sme[0][S5M_INDEX] & 0xFF) : MAX_UINT32;

  // [+] second scan: the entry written for 0x1C00 is still exactly ours, and no other entry that is valid in either scan has changed
  if ((Own != MAX_UINT32) && ((mSnap8[1][Own][0] != SMR5_NEW (SMMU_SID_RP)) ||
                              ((mSnap8[1][Own][1] & S2CR5_MASK) != (mSt.S6Disp[S6D_S2CR] & S2CR_CBNDX_MASK))))
  {
    return R_SMMU_MOVED;
  }

  for (I = 0; (K == 1) && (I < N); I++) {
    if ((I != Own) && (((mSnap8[0][I][0] | mSnap8[1][I][0]) & SMR_VALID) != 0) &&
        ((mSnap8[1][I][0] != mSnap8[0][I][0]) || (mSnap8[1][I][1] != mSnap8[0][I][1])))
    {
      return R_SMMU_MOVED;
    }
  }

  if ((K == 0) && (mSt.SmmuMatch[0] != 0) && (Find8 (N, 0, SMMU_SID_RP) == 0) && (Find8 (N, 0, SMMU_SID_EP) == 0)) {
    return R_SMMU_MOVED;                        // [+] S10 saw a match that is gone now
  }

  // This SID already has an SMR -> no write; routed unless its S2CR is FAULT. The bank behind it is not read.
  // [+] more than one match (conflict, or the table reads all ones) is not taken as routed.
  D = Find8 (N, K, mSid5[K]);
  if (D != 0) {
    mSt.S6Cover[K][S6C_INDEX] = D;
    mSt.S6Cover[K][S6C_SMR]   = mSnap8[K][D & 0xFF][0];
    mSt.S6Cover[K][S6C_S2CR]  = mSnap8[K][D & 0xFF][1];
    if ((((D >> 8) & 0xFF) != 1) || (((mSnap8[K][D & 0xFF][1] & S2CR_TYPE_MASK) >> S2CR_TYPE_SHIFT) == S2CR_TYPE_FAULT)) {
      return R_SMMU_EXISTS;
    }

    mSt.S6Cover[K][S6C_INDEX] |= BIT30;
    Print (L"    S11 SID 0x%04x already has SMR[%d], S2CR 0x%08x is not FAULT: nothing written for it\n", mSid5[K], D & 0xFF, mSt.S6Cover[K][S6C_S2CR]);
    return R_OK;
  }

  D = Find8 (N, K, SMMU_SID_DISPLAY);
  if ((mSt.S6Disp[S6D_INDEX] == 0) && (D != 0)) {
    mSt.S6Disp[S6D_INDEX] = D;
    mSt.S6Disp[S6D_SMR]   = mSnap8[K][D & 0xFF][0];
    mSt.S6Disp[S6D_S2CR]  = mSnap8[K][D & 0xFF][1];
  }

  // [+] exactly one; for K = 1 it is the same one as before (table comparison above)
  if ((((D >> 8) & 0xFF) != 1) || (((mSt.S6Disp[S6D_S2CR] & S2CR_TYPE_MASK) >> S2CR_TYPE_SHIFT) != S2CR_TYPE_TRANS)) {
    return R_SMMU_NODISP;
  }

  for (I = 0; (I < N) && ((mSnap8[K][I][0] & SMR_VALID) != 0); I++) {
  }

  if (I >= N - 1) {                             // [+] never N-1 (QHEE ignored that one in r7)
    return R_SMMU_NOFREE;
  }

  M[S5M_INDEX]   = BIT31 | I;
  M[S5M_SMR_OLD] = mSnap8[K][I][0];
  M[S5M_S2_OLD]  = mSnap8[K][I][1];             // only reported

  // [+] the bank: a stage 1 bank of this SMMU (below NUMCB, not stage 2 only) with its page inside the GCD MMIO window
  Cb   = mSt.S6Disp[S6D_S2CR] & S2CR_CBNDX_MASK;
  Pg   = ((Id1 & ID1_PAGESIZE) != 0) ? 16 : 12;
  Page = SMMU_BASE + ((UINTN)((1U << (ID1_NUMPAGENDXB (Id1) + 1)) + Cb) << Pg);
  if ((Cb >= ID1_NUMCB (Id1)) || (Cb < ID1_NUMS2CB (Id1)) || (Page + ((UINTN)1 << Pg) > SMMU_BASE + SMMU_MAP_SIZE)) {
    return R_SMMU_DISPCB;
  }

  mSt.S8SctlrAt         = (UINT32)(Page + SMMU_CB_SCTLR);
  mSt.S6Disp[S6D_SCTLR] = RdLine8 ("SCTLR cb", Cb, Page + SMMU_CB_SCTLR);
  mSt.S8Info           |= S8_SCTLR;
  if ((mSt.S6Disp[S6D_SCTLR] & CB_SCTLR_M) != 0) {
    return R_SMMU_DISPCB;
  }

  Print (L"    S11 gates OK: SID 0x%04x -> free index %d (SMR 0x%08x, S2CR 0x%08x before), display cb %d\n", mSid5[K], I, M[S5M_SMR_OLD], M[S5M_S2_OLD], Cb);
  M[S5M_INDEX] |= BIT29 | BIT30;
  Wr8 ("S2CR", I, SMMU_BASE + SMMU_S2CR (I), Cb);             // TYPE TRANS, everything else 0
  Wr8 ("SMR", I, SMMU_BASE + SMMU_SMR (I), SMR5_NEW (mSid5[K]));
  M[S5M_SMR_NEW] = RdLine8 ("SMR", I, SMMU_BASE + SMMU_SMR (I));
  M[S5M_S2_NEW]  = RdLine8 ("S2CR", I, SMMU_BASE + SMMU_S2CR (I));
  if (M[S5M_SMR_NEW] != SMR5_NEW (mSid5[K])) {
    if (M[S5M_SMR_NEW] == M[S5M_SMR_OLD]) {
      mSt.Flags |= FL_SMMU_SMR_IGNORED;
    }

    mSt.S5Fail = S5F_SMR | (K << 8);
    return R_SMMU_REJECT;
  }

  if ((M[S5M_S2_NEW] & S2CR5_MASK) != Cb) {
    mSt.S5Fail = S5F_S2CR | (K << 8);
    return R_SMMU_S2CR;
  }

  if (M[S5M_S2_NEW] != Cb) {
    mSt.Cb4Diff |= S5X_S2CR0 << K;              // PRIVCFG or other bits: reported
  }

  return R_OK;
}

STATIC
UINT8
StepS11SmmuPair (
  VOID
  )
{
  UINT32  Id1;
  UINT32  N;
  UINT32  K;
  UINT64  T0;
  UINT8   R;

  // what this step never reads says so in the record
  for (K = 0; K < 2; K++) {
    mSt.S5Sme[K][S5M_S2_MID]   = S8_NOT_READ;
    mSt.S6Cover[K][S6C_SCTLR]  = S8_NOT_READ;
    mSt.S6Cover[K][S6C_CBA2R]  = S8_NOT_READ;
  }

  SetMem32 (&mSt.S6Disp[S6D_SCTLR], sizeof (mSt.S6Disp) - S6D_SCTLR * sizeof (UINT32), S8_NOT_READ);
  SetMem32 (mSt.S6After, sizeof (mSt.S6After), S8_NOT_READ);
  if (!ConOk ()) {
    return R_NO_PROTO;                          // [+] an access that cannot be announced is not made
  }

  if (!RangeMmio (SMMU_BASE, SMMU_MAP_SIZE)) {
    return R_NO_MMIO;                           // [+] the whole SMMU window must be GCD type MMIO
  }

  Id1 = mSt.Probe[0];                           // [+] layout, from the values S10 has read
  N   = mSt.SmmuId0 & 0xFF;
  if (((mSt.Flags & FL_SMMU_EXIDS) != 0) || ((mSt.SmmuScr0 & SCR0_EXIDENABLE) != 0) || ((mSt.SmmuId0 & ID0_SMS) == 0) || (N < 4) ||
      (N > 128) || (ID1_NUMCB (Id1) == 0) || (ID1_NUMS2CB (Id1) >= ID1_NUMCB (Id1)) ||
      (ID1_NUMCB (Id1) > (1U << (ID1_NUMPAGENDXB (Id1) + 1))))
  {
    return R_BAD_ADDR;                          // unknown layout: no access
  }

  mSt.S5Info |= S5_LAYOUT_OK;
  Print (L"    S11 names every SMMU access BEFORE it is made. If the screen stops here, the last address is the one that hung.\n");
  T0 = Ticks ();
  R  = R_OK;
  for (K = 0; (K < 2) && (R == R_OK); K++) {
    R = Route8 (K);
    if ((R != R_OK) && (mSt.S5Fail == 0)) {
      mSt.S5Fail = S5F_MOVED | (K << 8);        // stopped by a gate of this SID, before its first write
    }
  }

#if PIPA_PCIE_SMMU8_WIN != 0
  if ((R == R_OK) && !FinalScan8 (N)) {
    mSt.S5Fail = S5F_FINAL;
    R          = R_SMMU_FINAL;
  }

#endif
  if (R == R_OK) {
    if (((mSt.S5Sme[0][S5M_INDEX] | mSt.S5Sme[1][S5M_INDEX]) & BIT29) != 0) {
      mSt.Flags |= FL_SMMU_CREATED | FL_SMMU_VIA_CB;
    } else {
      mSt.S6Info |= S6_COVERED;                 // both SIDs already had a route: nothing written
    }
  } else {
    Rollback8 ();                               // nothing to do if nothing was written
  }

  mSt.S8Us = ElapsedUs (T0);
  return R;
}

#elif PIPA_PCIE_SMMU_BYPASS >= 5
// ---------------------------------------------------------------------------------------------
// S11 v5 (r9, PIPA_PCIE_SMMU_BYPASS=5). Why (research/v2-smmu-analysis.md): r7 wrote SMR[NUMSMRG-1] with mask 1 and QHEE
// ignored it. Linux, U-Boot (qcom-hyp-smmu.c), woa-pipa-v2 (pipapwr.c SmmuMapPcie) and Qualcomm's HALIOMMU all use the lowest
// free index; HALIOMMU never uses the last one. Two exact SMRs: 0x1C01 (EP) first, then 0x1C00 (RP), as SmmuMapPcie.
//   0. gates: sCR0/ID0/ID1 re-read, GCD MMIO only; then a read-only snapshot of every SMR/S2CR (again at the end).
//   1. any valid SMR matching 0x1C00/0x1C01 -> EXISTS, nothing written (not even the diagnostic).
//   2. diagnostic: SMR[N-1], SMR[N-2] = 0x00001C00 (VALID=0, matches nothing), read, old value written back, read.
//   3. CB: rule and values of r8 (mode 4); readback gates in Cb5Diff(), other differences are reported as a mask.
//   4. per SID: SMR (its S2CR is FAULT: the stream goes nowhere), read; S2CR = TRANS -> CB, read
//      (SMR exactly, S2CR TYPE|CBNDX). Then everything again.
// "Free" SMR = VALID 0 and S2CR of type FAULT, index < N-1: with SMR before S2CR the old S2CR is live for a moment, so it must
// not point at somebody's context bank. S2CR BYPASS is never written, not even to get FAULT back.
// Rollback: strict reverse order (SID 0x1C00: S2CR, SMR; SID 0x1C01: S2CR, SMR; CB backwards).
// ---------------------------------------------------------------------------------------------

#if PIPA_PCIE_SMMU_BYPASS >= 6
STATIC CONST UINT32  mSid5[2] = { SMMU_SID_RP, SMMU_SID_EP };
#else
STATIC CONST UINT32  mSid5[2] = { SMMU_SID_EP, SMMU_SID_RP };
#endif
STATIC UINT32        mSnap5[128][2];            // SMR, S2CR of every index before S11

// The only way S11 v5 writes: inside the SMMU window, aligned, never S2CR TYPE BYPASS.
STATIC
VOID
Smmu5Wr (
  IN UINTN   Address,
  IN UINT32  Value
  )
{
#if PIPA_PCIE_SMMU_BYPASS == 7
  UINTN   K;
  UINT32  *M;

#endif
  if ((Address < SMMU_BASE) || (Address > SMMU_BASE + SMMU_MAP_SIZE - 4) || ((Address & 3) != 0) ||
      ((Address >= SMMU_BASE + SMMU_S2CR (0)) && (Address < SMMU_BASE + SMMU_S2CR (128)) &&
       (((Value & S2CR_TYPE_MASK) >> S2CR_TYPE_SHIFT) == S2CR_TYPE_BYPASS)))
  {
    mSt.S5Info |= S5_WR_BLOCKED;
    return;
  }

#if PIPA_PCIE_SMMU_BYPASS >= 6
  // r10: only SMR and S2CR entries, no context bank and no GR1 register at all. A valid SMR only with one of our two exact values;
  // S2CR only FAULT (rollback) or exactly TRANS -> the display bank.
  if ((Address >= SMMU_BASE + SMMU_SMR (0)) && (Address < SMMU_BASE + SMMU_SMR (128))) {
    if (((Value & SMR_VALID) != 0) && (Value != SMR5_NEW (SMMU_SID_RP)) && (Value != SMR5_NEW (SMMU_SID_EP))) {
      mSt.S5Info |= S5_WR_BLOCKED;
      return;
    }
  } else if ((Address < SMMU_BASE + SMMU_S2CR (0)) || (Address >= SMMU_BASE + SMMU_S2CR (128)) ||
             ((((Value & S2CR_TYPE_MASK) >> S2CR_TYPE_SHIFT) != S2CR_TYPE_FAULT) && (Value != (mSt.S6Disp[S6D_S2CR] & S2CR_CBNDX_MASK))))
  {
    mSt.S5Info |= S5_WR_BLOCKED;
    return;
  }

#endif
#if PIPA_PCIE_SMMU_BYPASS == 7
  // r11: only the two chosen indices; their SMR is the exact value for that SID or its old value, their S2CR TRANS -> display bank or its old value.
  for (K = 0; K < 2; K++) {
    M = mSt.S5Sme[K];
    if ((M[S5M_INDEX] & BIT31) == 0) {
      continue;
    }

    if (((Address == SMMU_BASE + SMMU_SMR (M[S5M_INDEX] & 0xFF)) && ((Value == SMR5_NEW (mSid5[K])) || (Value == M[S5M_SMR_OLD]))) ||
        ((Address == SMMU_BASE + SMMU_S2CR (M[S5M_INDEX] & 0xFF)) &&
         ((Value == (mSt.S6Disp[S6D_S2CR] & S2CR_CBNDX_MASK)) || (Value == M[S5M_S2_OLD]))))
    {
      break;
    }
  }

  if (K == 2) {
    mSt.S5Info |= S5_WR_BLOCKED;
    return;
  }

#endif
  Wr32 (Address, Value);
}

STATIC
BOOLEAN
S2crIsFault (
  IN UINT32  S2cr
  )
{
  return (BOOLEAN)(((S2cr & S2CR_TYPE_MASK) >> S2CR_TYPE_SHIFT) == S2CR_TYPE_FAULT);
}

// Read-only snapshot. Before: bitmaps, valid entries, referenced CBs with CBAR/SCTLR. After: bitmaps + entries that changed.
STATIC
VOID
Snap5 (
  IN UINT32   N,
  IN BOOLEAN  After
  )
{
  UINT32  I;
  UINT32  K;
  UINT32  Smr;
  UINT32  S2;
  UINT32  Cb;
  UINT32  Id1;
  UINT32  Pg;
  UINT32  NumPage;
  UINTN   Page;
  UINT32  NValid;
  UINT32  NDiff;
  UINT32  NCb;

  Id1     = Rd32 (SMMU_BASE + SMMU_ID1);
  Pg      = ((Id1 & ID1_PAGESIZE) != 0) ? 16 : 12;
  NumPage = 1U << (ID1_NUMPAGENDXB (Id1) + 1);
  NValid  = 0;
  NDiff   = 0;
  NCb     = 0;
  for (I = 0; I < N; I++) {
    Smr = Rd32 (SMMU_BASE + SMMU_SMR (I));
    S2  = Rd32 (SMMU_BASE + SMMU_S2CR (I));
    if ((Smr & SMR_VALID) != 0) {
      mSt.S5Map[After ? 1 : 0][I / 32] |= 1U << (I % 32);
    }

    if (!S2crIsFault (S2)) {
      mSt.S5Map[After ? 3 : 2][I / 32] |= 1U << (I % 32);
    }

    if (After) {
      if ((Smr != mSnap5[I][0]) || (S2 != mSnap5[I][1])) {
        if (NDiff < ARRAY_SIZE (mSt.S5Diff)) {
          mSt.S5Diff[NDiff][0] = BIT31 | I;
          mSt.S5Diff[NDiff][1] = Smr;
          mSt.S5Diff[NDiff][2] = S2;
        }

        NDiff++;
      }

      continue;
    }

    mSnap5[I][0] = Smr;
    mSnap5[I][1] = S2;
    if ((Smr & SMR_VALID) == 0) {
      continue;
    }

    if (NValid < ARRAY_SIZE (mSt.S5Valid)) {
      mSt.S5Valid[NValid][0] = Smr;
      mSt.S5Valid[NValid][1] = S2;
    }

    NValid++;
    if (((S2 & S2CR_TYPE_MASK) >> S2CR_TYPE_SHIFT) != S2CR_TYPE_TRANS) {
      continue;
    }

    Cb = S2 & S2CR_CBNDX_MASK;
    for (K = 0; (K < NCb) && (K < ARRAY_SIZE (mSt.S5Cb)); K++) {
      if ((mSt.S5Cb[K][0] & 0xFF) == Cb) {
        break;
      }
    }

    if (K < NCb) {
      if (K < ARRAY_SIZE (mSt.S5Cb)) {
        mSt.S5Cb[K][0] += 0x100;
      }

      continue;
    }

    NCb++;
    if (K >= ARRAY_SIZE (mSt.S5Cb)) {
      continue;
    }

    mSt.S5Cb[K][0] = BIT31 | 0x100 | Cb;
    mSt.S5Cb[K][1] = 0xFFFFFFFF;
    mSt.S5Cb[K][2] = 0xFFFFFFFF;
    if (Cb < ID1_NUMCB (Id1)) {
      mSt.S5Cb[K][1] = Rd32 (SMMU_BASE + ((UINTN)1 << Pg) + SMMU_GR1_CBAR (Cb));   // GR1 page checked by the layout gate
      Page           = SMMU_BASE + ((UINTN)(NumPage + Cb) << Pg);
      if ((Page + ((UINTN)1 << Pg) <= SMMU_BASE + SMMU_MAP_SIZE) && RangeMmio (Page, (UINTN)1 << Pg)) {
        mSt.S5Cb[K][2] = Rd32 (Page + SMMU_CB_SCTLR);
      }
    }
  }

  if (After) {
    mSt.S5Cnt |= (NDiff & 0xFF) << 8;
  } else {
    mSt.S5Cnt = (NValid & 0xFF) | ((NCb & 0xFF) << 16);
  }
}

#if PIPA_PCIE_SMMU_BYPASS == 5
// Diagnostic: is SMR[N-1] / SMR[N-2] writable at all? VALID stays 0, S2CR is not touched. FALSE = VALID read back as 1.
STATIC
BOOLEAN
Diag5 (
  IN UINT32  N
  )
{
  UINT32  D;
  UINT32  I;

  for (D = 0; D < 2; D++) {
    I                = N - 1 - D;
    mSt.S5Diag[D][0] = I;
    mSt.S5Diag[D][1] = Rd32 (SMMU_BASE + SMMU_SMR (I));
    mSt.S5Diag[D][4] = Rd32 (SMMU_BASE + SMMU_S2CR (I));
    if ((mSt.S5Diag[D][1] & SMR_VALID) != 0) {
      mSt.S5Diag[D][0] |= S5D_WASVALID;         // somebody's live entry: not touched
      continue;
    }

    mSt.S5Diag[D][0] |= S5D_WRITTEN;
    Publish ();
    Smmu5Wr (SMMU_BASE + SMMU_SMR (I), SMR5_DIAG);
    mSt.S5Diag[D][2] = Rd32 (SMMU_BASE + SMMU_SMR (I));
    Smmu5Wr (SMMU_BASE + SMMU_SMR (I), mSt.S5Diag[D][1]);   // old value, VALID=0 (0 in U1)
    mSt.S5Diag[D][3] = Rd32 (SMMU_BASE + SMMU_SMR (I));
    if (mSt.S5Diag[D][2] == SMR5_DIAG) {
      mSt.S5Diag[D][0] |= S5D_TOOK;
    }

    if (mSt.S5Diag[D][3] != mSt.S5Diag[D][1]) {
      mSt.S5Diag[D][0] |= S5D_STUCK;            // VALID=0: matches nothing, reported, no reason to give up the mapping
      mSt.S5Info       |= S5_DIAG_STUCK;
    }

    if (((mSt.S5Diag[D][2] | mSt.S5Diag[D][3]) & SMR_VALID) != 0) {
      mSt.S5Fail = S5F_DIAG | (D << 8) | (((mSt.S5Diag[D][0] & S5D_STUCK) != 0) ? S5F_NOTRESTORED : 0);
      return FALSE;                             // VALID=1 was never written: do not create a second match
    }
  }

  mSt.S5Info |= S5_DIAG_DONE;
  return TRUE;
}

// Reads the CB back. Every difference goes to Cb4Diff (0..7 mCb4Reg, 8 CBAR, 9 SCTLR). TRUE = usable, the gates are:
//   CBA2R.VA64 = 1; CBAR TYPE 1, or 3 (a hypervisor nesting its stage 2, as r8); SCTLR M = 0 and CFCFG = 0; TTBR0/1 exact
//   (IHI0062D Table 3-3 checks the TTBR address even with M = 0). TCR and MAIR are not consulted with M = 0: warning only.
STATIC
BOOLEAN
Cb5Diff (
  IN UINTN   Gr1,
  IN UINTN   CbBase,
  IN UINT32  Cb
  )
{
  UINTN   K;
  UINT32  V;
  UINT32  Diff;
  UINT32  T;

  Diff = 0;
  for (K = 0; K < 8; K++) {
    V = Rd32 (Cb4Addr (K, Gr1, CbBase, Cb));
    if (K == 0) {
      mSt.Cb4Cba2r = V;
    }

    if (V != mCb4Reg[K].New) {
      Diff |= 1U << K;
    }
  }

  mSt.SmmuS2crAfter[2] = Rd32 (Gr1 + SMMU_GR1_CBAR (Cb));
  mSt.SmmuS2crAfter[1] = Rd32 (CbBase + SMMU_CB_SCTLR);
  if (mSt.SmmuS2crAfter[2] != CB4_CBAR) {
    Diff |= S5X_CBAR;
  }

  if (mSt.SmmuS2crAfter[1] != CB4_SCTLR) {
    Diff |= S5X_SCTLR;
  }

  mSt.Cb4Diff |= Diff;                          // differences of the first and of the final readback
  T            = (mSt.SmmuS2crAfter[2] & CBAR_TYPE_MASK) >> CBAR_TYPE_SHIFT;
  return (BOOLEAN)(((Diff & S5X_FATAL) == 0) && ((mSt.Cb4Cba2r & CBA2R_VA64) != 0) &&
                   ((T == CBAR_TYPE_S1_TRANS_S2_BYPASS) || (T == CBAR_TYPE_S1_TRANS_S2_TRANS)) &&
                   ((mSt.SmmuS2crAfter[1] & (CB_SCTLR_M | CB_SCTLR_CFCFG)) == 0));
}

STATIC
VOID
Rollback5 (
  IN UINTN   Gr1,
  IN UINTN   CbBase,
  IN UINT32  Cb
  )
{
  UINTN    K;
  UINT32   I;
  UINT32   V;
  UINT32   *M;
  BOOLEAN  Live;

  Live = FALSE;
  for (K = 2; K > 0; K--) {
    M = mSt.S5Sme[K - 1];
    I = M[S5M_INDEX] & 0xFF;
    if ((M[S5M_INDEX] & BIT30) == 0) {
      continue;                                 // never written by us: not ours to restore or to judge
    }

    if ((M[S5M_INDEX] & BIT29) != 0) {
      Smmu5Wr (SMMU_BASE + SMMU_S2CR (I), M[S5M_S2_OLD]);   // type FAULT (selection rule): the stream stops here
    }

    Smmu5Wr (SMMU_BASE + SMMU_SMR (I), M[S5M_SMR_OLD]);
    if (((M[S5M_INDEX] & BIT29) != 0) && (Rd32 (SMMU_BASE + SMMU_S2CR (I)) != M[S5M_S2_OLD])) {
      Smmu5Wr (SMMU_BASE + SMMU_S2CR (I), M[S5M_S2_OLD]);   // once more, SMR invalid now; no BYPASS trick
    }

    M[S5M_SMR_BACK] = Rd32 (SMMU_BASE + SMMU_SMR (I));
    M[S5M_S2_BACK]  = Rd32 (SMMU_BASE + SMMU_S2CR (I));
    if ((M[S5M_SMR_BACK] != M[S5M_SMR_OLD]) || (M[S5M_S2_BACK] != M[S5M_S2_OLD])) {
      mSt.S5Fail |= S5F_NOTRESTORED;
    }

    if (((M[S5M_SMR_BACK] & SMR_VALID) != 0) && !S2crIsFault (M[S5M_S2_BACK])) {
      Live = TRUE;
    }
  }

  if (Live) {
    mSt.S5Info |= S5_CB_KEPT;                   // a valid SMR still uses the CB: keep it in its safe M=0 state
  } else {
    Smmu5Wr (CbBase + SMMU_CB_SCTLR, mSt.SmmuS2cr[1]);      // M was 0 before (checked by the selection)
    for (K = 8; K > 1; K--) {
      Smmu5Wr (Cb4Addr (K - 1, Gr1, CbBase, Cb), mSt.Cb4Old[K - 1]);
    }

    Smmu5Wr (Gr1 + SMMU_GR1_CBAR (Cb), mSt.SmmuS2cr[2]);
    Smmu5Wr (Cb4Addr (0, Gr1, CbBase, Cb), mSt.Cb4Old[0]);
  }

  mSt.SmmuMatch[1] = Rd32 (Gr1 + SMMU_GR1_CBAR (Cb));
  mSt.SmmuMatch[2] = Rd32 (CbBase + SMMU_CB_SCTLR);
  for (K = 0; K < 8; K++) {
    V = Rd32 (Cb4Addr (K, Gr1, CbBase, Cb));
    if (K == 0) {
      mSt.Cb4Cba2rBack = V;
    }

    if (V != mSt.Cb4Old[K]) {
      mSt.Cb4DiffBack |= 1U << K;
    }
  }

  if ((mSt.Cb4DiffBack != 0) || (mSt.SmmuMatch[1] != mSt.SmmuS2cr[2]) || (mSt.SmmuMatch[2] != mSt.SmmuS2cr[1])) {
    mSt.S5Fail |= S5F_NOTRESTORED;
  }

  mSt.Flags |= FL_SMMU_ROLLBACK;
}

// Steps 1..4. N is NUMSMRG, the layout gates have passed.
STATIC
UINT8
Pair5 (
  IN UINT32  N
  )
{
  UINT32   I;
  UINT32   K;
  UINT32   Smr;
  UINT32   Cb;
  UINT32   Want;
  UINT32   *M;
  UINTN    Gr1;
  UINTN    CbBase;
  BOOLEAN  Unused;
  BOOLEAN  CbOk;
  UINT8    R;

  if (mSt.SmmuMatch[0] != 0) {
    return R_SMMU_EXISTS;
  }

  for (I = 0; I < N; I++) {                     // snapshot taken just now: fresh rescan
    if (SmrMatches (mSnap5[I][0], SMMU_SID_RP) || SmrMatches (mSnap5[I][0], SMMU_SID_EP)) {
      return R_SMMU_EXISTS;
    }
  }

  if (!Diag5 (N)) {
    return R_SMMU_DIAG;
  }

  K = 0;
  for (I = 0; (I < N - 1) && (K < 2); I++) {    // lowest free indices, never N-1
    Smr = Rd32 (SMMU_BASE + SMMU_SMR (I));
    if ((Smr & SMR_VALID) != 0) {
      continue;
    }

    M              = mSt.S5Sme[K];
    M[S5M_S2_OLD]  = Rd32 (SMMU_BASE + SMMU_S2CR (I));
    if (!S2crIsFault (M[S5M_S2_OLD])) {
      M[S5M_S2_OLD] = 0;
      mSt.S5Info++;
      continue;
    }

    M[S5M_INDEX]   = BIT31 | I;
    M[S5M_SMR_OLD] = Smr;
    K++;
  }

  if (K < 2) {
    return R_SMMU_NOFREE;
  }

  Gr1    = 0;
  CbBase = 0;
  Cb     = 0;
  R      = S11CbFallback (MAX_UINT32, &Gr1, &CbBase, &Cb, &Unused);   // r8 selection rule; writes nothing
  if (R != R_OK) {
    return R;
  }

  for (K = 0; K < 8; K++) {
    mSt.Cb4Old[K] = Rd32 (Cb4Addr (K, Gr1, CbBase, Cb));
  }

  mSt.Cb4Tcr2 = Rd32 (CbBase + SMMU_CB_TCR2);
  Want        = (S2CR_TYPE_TRANS << S2CR_TYPE_SHIFT) | Cb;
  Publish ();                                   // breadcrumb with every old value before the first real write
  if (ConOk ()) {
    Print (
      L"    S11: writing CB[%d], then SMR[%d] = 0x%08x, SMR[%d] = 0x%08x, S2CR = 0x%08x each\n",
      Cb, mSt.S5Sme[0][S5M_INDEX] & 0xFF, SMR5_NEW (mSid5[0]), mSt.S5Sme[1][S5M_INDEX] & 0xFF, SMR5_NEW (mSid5[1]), Want
      );
  }

  mSt.SmmuS2cr[0] |= BIT30;
  mSt.Flags       |= FL_SMMU_CB_WRITTEN;
  Smmu5Wr (Cb4Addr (0, Gr1, CbBase, Cb), mCb4Reg[0].New);
  Smmu5Wr (Gr1 + SMMU_GR1_CBAR (Cb), CB4_CBAR);
  for (K = 1; K < 8; K++) {
    Smmu5Wr (Cb4Addr (K, Gr1, CbBase, Cb), mCb4Reg[K].New);
  }

  Smmu5Wr (CbBase + SMMU_CB_SCTLR, CB4_SCTLR);
  if (!Cb5Diff (Gr1, CbBase, Cb)) {
    mSt.S5Fail = S5F_CB;
    Rollback5 (Gr1, CbBase, Cb);
    return R_SMMU_CBFAIL;
  }

  mSt.S5Info |= S5_CB_SET;
  for (K = 0; K < 2; K++) {
    M = mSt.S5Sme[K];
    I = M[S5M_INDEX] & 0xFF;
    if ((Rd32 (SMMU_BASE + SMMU_SMR (I)) != M[S5M_SMR_OLD]) || (Rd32 (SMMU_BASE + SMMU_S2CR (I)) != M[S5M_S2_OLD])) {
      mSt.S5Fail = S5F_MOVED | (K << 8);
      R          = R_SMMU_REJECT;
      break;
    }

    M[S5M_INDEX] |= BIT30;
    Smmu5Wr (SMMU_BASE + SMMU_SMR (I), SMR5_NEW (mSid5[K]));
    M[S5M_SMR_NEW] = Rd32 (SMMU_BASE + SMMU_SMR (I));
    M[S5M_S2_MID]  = Rd32 (SMMU_BASE + SMMU_S2CR (I));
    if (M[S5M_SMR_NEW] != SMR5_NEW (mSid5[K])) {
      if (M[S5M_SMR_NEW] == M[S5M_SMR_OLD]) {
        mSt.Flags |= FL_SMMU_SMR_IGNORED;
      }

      mSt.S5Fail = S5F_SMR | (K << 8);
      R          = R_SMMU_REJECT;
      break;
    }

    if (!S2crIsFault (M[S5M_S2_MID])) {
      mSt.S5Fail = S5F_S2TYPE | (K << 8);
      R          = R_SMMU_S2CR;
      break;
    }

    M[S5M_INDEX] |= BIT29;
    Smmu5Wr (SMMU_BASE + SMMU_S2CR (I), Want);
    M[S5M_S2_NEW] = Rd32 (SMMU_BASE + SMMU_S2CR (I));
    if ((M[S5M_S2_NEW] & S2CR5_MASK) != Want) {
      mSt.S5Fail = S5F_S2CR | (K << 8);
      R          = R_SMMU_S2CR;
      break;
    }
  }

  if (R == R_OK) {                              // everything once more
    CbOk = Cb5Diff (Gr1, CbBase, Cb);
    for (K = 0; K < 2; K++) {
      M = mSt.S5Sme[K];
      I = M[S5M_INDEX] & 0xFF;
      M[S5M_SMR_NEW] = Rd32 (SMMU_BASE + SMMU_SMR (I));
      M[S5M_S2_NEW]  = Rd32 (SMMU_BASE + SMMU_S2CR (I));
      if (M[S5M_S2_NEW] != Want) {
        mSt.Cb4Diff |= S5X_S2CR0 << K;
      }

      if (!CbOk || (M[S5M_SMR_NEW] != SMR5_NEW (mSid5[K])) || ((M[S5M_S2_NEW] & S2CR5_MASK) != Want)) {
        mSt.S5Fail = S5F_FINAL | (K << 8);
        R          = R_SMMU_FINAL;
        break;
      }
    }
  }

  if (R != R_OK) {
    Rollback5 (Gr1, CbBase, Cb);
    return R;
  }

  mSt.Flags |= FL_SMMU_CREATED | FL_SMMU_VIA_CB;
  return R_OK;
}

#endif                                          // mode 5

#if PIPA_PCIE_SMMU_BYPASS >= 6
// ---------------------------------------------------------------------------------------------
// S11 v6 (r10, PIPA_PCIE_SMMU_BYPASS=6): route the PCIe0 SIDs to the context bank that the firmware already uses for the display.
// Own implementation of a method reported to work on the same SoC and QCA6390 below QHEE. Nothing of the bank is written, so the
// only registers that can be refused are one S2CR and one SMR per SID. It is the same trick as Linux' bypass_cbndx, with a ready bank.
//   1. display: exactly one valid SMR covers SID 0x820 and its S2CR is TRANS -> CB; read SCTLR, CBAR, CBA2R, FSR, TCR, TTBR0.
//   2. per SID: already matched by one valid SMR whose stream is not translated (BYPASS, or TRANS -> bank with M=0)? Then it is
//      left alone; any other match -> EXISTS, nothing written. Both covered -> OK, nothing written.
//   3. gates: bank inside NUMCB and the GCD MMIO window, SCTLR.M = 0, CBAR TYPE 1 or 3, no fault in FSR (with HUPCF = 0 it stops
//      the bank) - as pipasmmu cbmode 1. VA64 = 0 (S6_VA32) and CFCFG = 1 are only reported: never fixed in a foreign bank.
//   4. per SID: lowest SMR with VALID=0 and S2CR=FAULT, never N-1: S2CR = TRANS -> CB, dsb, SMR = exact SID, dsb, read both.
// Rollback: SMR, then S2CR, second SID first. No S2CR BYPASS, no diagnostic writes.
// ---------------------------------------------------------------------------------------------

// Register page of context bank Cb; 0 = not a stage 1 bank of this SMMU, or its page is outside the GCD MMIO window.
STATIC
UINTN
Cb6Page (
  IN UINT32  Cb
  )
{
  UINT32  Id1;
  UINT32  Pg;
  UINTN   Page;

  Id1  = Rd32 (SMMU_BASE + SMMU_ID1);
  Pg   = ((Id1 & ID1_PAGESIZE) != 0) ? 16 : 12;
  Page = SMMU_BASE + ((UINTN)((1U << (ID1_NUMPAGENDXB (Id1) + 1)) + Cb) << Pg);
  if ((Cb >= ID1_NUMCB (Id1)) || (Cb < ID1_NUMS2CB (Id1)) || (Page + ((UINTN)1 << Pg) > SMMU_BASE + SMMU_MAP_SIZE) ||
      !RangeMmio (Page, (UINTN)1 << Pg))
  {
    return 0;
  }

  return Page;
}

// Out[0..3] = SCTLR, CBAR, CBA2R, FSR (the GR1 page was checked by the layout gate).
STATIC
BOOLEAN
Cb6Read (
  IN  UINT32  Cb,
  OUT UINT32  *Out
  )
{
  UINTN  Page;
  UINTN  Gr1;

  Page = Cb6Page (Cb);
  if (Page == 0) {
    return FALSE;
  }

  Gr1    = SMMU_BASE + ((UINTN)1 << (((Rd32 (SMMU_BASE + SMMU_ID1) & ID1_PAGESIZE) != 0) ? 16 : 12));
  Out[0] = Rd32 (Page + SMMU_CB_SCTLR);
  Out[1] = Rd32 (Gr1 + SMMU_GR1_CBAR (Cb));
  Out[2] = Rd32 (Gr1 + SMMU_GR1_CBA2R (Cb));
  Out[3] = Rd32 (Page + SMMU_CB_FSR);
  return TRUE;
}

// Stage 1 bank without translation: SCTLR.M = 0, CBAR TYPE 1 (S1, S2 bypass) or 3 (nested), no recorded fault.
STATIC
BOOLEAN
Cb6Flat (
  IN CONST UINT32  *Reg
  )
{
  UINT32  T;

  T = (Reg[1] & CBAR_TYPE_MASK) >> CBAR_TYPE_SHIFT;
  return (BOOLEAN)(((Reg[0] & CB_SCTLR_M) == 0) && (Reg[1] != 0xFFFFFFFF) && ((Reg[3] & CB_FSR_FAULT) == 0) &&
                   ((T == CBAR_TYPE_S1_TRANS_S2_BYPASS) || (T == CBAR_TYPE_S1_TRANS_S2_TRANS)));
}

STATIC
VOID
After6 (
  VOID
  )
{
  if ((mSt.S6Info & S6_CB_READ) != 0) {
    Cb6Read (mSt.S6Disp[S6D_S2CR] & S2CR_CBNDX_MASK, mSt.S6After);
    if (CompareMem (mSt.S6After, &mSt.S6Disp[S6D_SCTLR], 3 * sizeof (UINT32)) != 0) {
      mSt.S6Info |= S6_CB_CHANGED;
    }
  }
}

// Step 1, read only: fills S6Disp.
STATIC
VOID
Display6 (
  IN UINT32  N
  )
{
  UINT32  I;
  UINT32  Hits;
  UINT32  Cb;
  UINTN   Page;

  Hits = 0;
  for (I = 0; I < N; I++) {
    if (SmrMatches (mSnap5[I][0], SMMU_SID_DISPLAY)) {
      if (Hits == 0) {
        mSt.S6Disp[S6D_INDEX] = BIT31 | I;
        mSt.S6Disp[S6D_SMR]   = mSnap5[I][0];
        mSt.S6Disp[S6D_S2CR]  = mSnap5[I][1];
      }

      Hits++;
    }
  }

  mSt.S6Disp[S6D_INDEX] |= Hits << 8;
  Cb                     = mSt.S6Disp[S6D_S2CR] & S2CR_CBNDX_MASK;
  if ((Hits == 0) || (((mSt.S6Disp[S6D_S2CR] & S2CR_TYPE_MASK) >> S2CR_TYPE_SHIFT) != S2CR_TYPE_TRANS) ||
      !Cb6Read (Cb, &mSt.S6Disp[S6D_SCTLR]))
  {
    return;
  }

  Page                      = Cb6Page (Cb);
  mSt.S6Disp[S6D_TCR]       = Rd32 (Page + SMMU_CB_TCR);
  mSt.S6Disp[S6D_TTBR0]     = Rd32 (Page + SMMU_CB_TTBR0);
  mSt.S6Disp[S6D_TTBR0 + 1] = Rd32 (Page + SMMU_CB_TTBR0 + 4);
  mSt.S6Info               |= S6_CB_READ;
  if ((mSt.S6Disp[S6D_CBA2R] & CBA2R_VA64) != 0) {
    mSt.S6Info |= S6_VA64;
  } else {
    mSt.S6Info |= S6_VA32;
  }

  if ((mSt.S6Disp[S6D_FSR] & CB_FSR_FAULT) != 0) {
    mSt.S6Info |= S6_FSR_FAULT;
  }

  if ((mSt.S6Disp[S6D_SCTLR] & CB_SCTLR_CFCFG) != 0) {
    mSt.S6Info |= S6_CFCFG;
  }
}

// Step 2, read only: fills S6Cover[K]. BIT30 = exactly one valid SMR matches and its stream is not translated.
STATIC
VOID
Cover6 (
  IN UINT32  N,
  IN UINT32  K
  )
{
  UINT32  I;
  UINT32  Hits;
  UINT32  T;
  UINT32  Reg[4];
  UINT32  *C;

  C    = mSt.S6Cover[K];
  Hits = 0;
  for (I = 0; I < N; I++) {
    if (SmrMatches (mSnap5[I][0], mSid5[K])) {
      if (Hits == 0) {
        C[S6C_INDEX] = BIT31 | I;
        C[S6C_SMR]   = mSnap5[I][0];
        C[S6C_S2CR]  = mSnap5[I][1];
      }

      Hits++;
    }
  }

  if (Hits == 0) {
    return;
  }

  C[S6C_INDEX] |= Hits << 8;
  C[S6C_SCTLR]  = 0xFFFFFFFF;
  C[S6C_CBA2R]  = 0xFFFFFFFF;
  T             = (C[S6C_S2CR] & S2CR_TYPE_MASK) >> S2CR_TYPE_SHIFT;
  if ((T == S2CR_TYPE_TRANS) && Cb6Read (C[S6C_S2CR] & S2CR_CBNDX_MASK, Reg)) {
    C[S6C_SCTLR] = Reg[0];
    C[S6C_CBA2R] = Reg[2];
    if ((Hits == 1) && Cb6Flat (Reg)) {
      C[S6C_INDEX] |= BIT30;
      if ((Reg[2] & CBA2R_VA64) == 0) {
        mSt.S6Info |= S6_VA32;
      }
    }
  } else if ((T == S2CR_TYPE_BYPASS) && (Hits == 1)) {
    C[S6C_INDEX] |= BIT30;
  }
}

// The display SMR/S2CR and SCTLR/CBAR/CBA2R of its bank are exactly what the decision was based on, and no fault came up.
STATIC
BOOLEAN
Same6 (
  VOID
  )
{
  UINT32  I;
  UINT32  Reg[4];

  I = mSt.S6Disp[S6D_INDEX] & 0xFF;
  return (BOOLEAN)((Rd32 (SMMU_BASE + SMMU_SMR (I)) == mSt.S6Disp[S6D_SMR]) && (Rd32 (SMMU_BASE + SMMU_S2CR (I)) == mSt.S6Disp[S6D_S2CR]) &&
                   Cb6Read (mSt.S6Disp[S6D_S2CR] & S2CR_CBNDX_MASK, Reg) && Cb6Flat (Reg) &&
                   (CompareMem (Reg, &mSt.S6Disp[S6D_SCTLR], 3 * sizeof (UINT32)) == 0));
}

STATIC
VOID
Rollback6 (
  VOID
  )
{
  UINTN   K;
  UINT32  I;
  UINT32  *M;

  for (K = 2; K > 0; K--) {
    M = mSt.S5Sme[K - 1];
    I = M[S5M_INDEX] & 0xFF;
    if ((M[S5M_INDEX] & BIT29) == 0) {
      continue;                                 // nothing written for this SID
    }

    if ((M[S5M_INDEX] & BIT30) != 0) {
      Smmu5Wr (SMMU_BASE + SMMU_SMR (I), M[S5M_SMR_OLD]);   // VALID=0: the stream matches nothing again
    }

    Smmu5Wr (SMMU_BASE + SMMU_S2CR (I), M[S5M_S2_OLD]);     // type FAULT; QHEE may ignore it (inert with the SMR invalid, reported)
    M[S5M_SMR_BACK] = Rd32 (SMMU_BASE + SMMU_SMR (I));
    M[S5M_S2_BACK]  = Rd32 (SMMU_BASE + SMMU_S2CR (I));
    if ((M[S5M_SMR_BACK] != M[S5M_SMR_OLD]) || (M[S5M_S2_BACK] != M[S5M_S2_OLD])) {
      mSt.S5Fail |= S5F_NOTRESTORED;
    }
  }

  mSt.Flags |= FL_SMMU_ROLLBACK;
}

// Steps 1..4. N is NUMSMRG, the layout gates have passed, mSnap5 was taken just now.
STATIC
UINT8
Disp6 (
  IN UINT32  N
  )
{
  UINT32   I;
  UINT32   K;
  UINT32   Smr;
  UINT32   S2;
  UINT32   Want;
  UINT32   *M;
  UINT8    R;

  Display6 (N);
  Cover6 (N, 0);
  Cover6 (N, 1);
  if ((mSt.S6Cover[0][S6C_INDEX] & mSt.S6Cover[1][S6C_INDEX] & BIT30) != 0) {
    mSt.S6Info |= S6_COVERED;
#if PIPA_PCIE_SMMU_BYPASS == 7
    // the display bank is not used then: VA32 only says something about the bank(s) that already cover the SIDs (BYPASS: 0xFFFFFFFF)
    mSt.S6Info &= ~S6_VA32;
    if ((mSt.S6Cover[0][S6C_CBA2R] & mSt.S6Cover[1][S6C_CBA2R] & CBA2R_VA64) == 0) {
      mSt.S6Info |= S6_VA32;
      if (PIPA_PCIE_HALT == 0) {
        return R_SMMU_VA32;
      }
    }

#endif
    return R_OK;
  }

  for (K = 0; K < 2; K++) {
    if ((mSt.S6Cover[K][S6C_INDEX] != 0) && ((mSt.S6Cover[K][S6C_INDEX] & BIT30) == 0)) {
      return R_SMMU_EXISTS;                     // routed somewhere else: a second match would be a conflict
    }
  }

  if ((mSt.SmmuMatch[0] != 0) && ((mSt.S6Cover[0][S6C_INDEX] | mSt.S6Cover[1][S6C_INDEX]) == 0)) {
    return R_SMMU_EXISTS;                       // S10 saw a match that is gone now: somebody is changing the table
  }

  if ((((mSt.S6Disp[S6D_INDEX] >> 8) & 0xFF) != 1) || (((mSt.S6Disp[S6D_S2CR] & S2CR_TYPE_MASK) >> S2CR_TYPE_SHIFT) != S2CR_TYPE_TRANS)) {
    return R_SMMU_NODISP;
  }

  if (((mSt.S6Info & S6_CB_READ) == 0) || !Cb6Flat (&mSt.S6Disp[S6D_SCTLR])) {
    return R_SMMU_DISPCB;
  }

#if PIPA_PCIE_SMMU_BYPASS == 7
  // A HALT build never leaves this driver (no ExitBootServices, no DMA), so there the mapping is still made: it shows whether QHEE takes
  // the SMR. Any other build goes on to the OS with DMA above 4 GiB: refuse before the first write.
  if ((PIPA_PCIE_HALT == 0) && ((mSt.S6Info & S6_VA32) != 0)) {
    return R_SMMU_VA32;
  }

#endif
  I = 0;
  for (K = 0; K < 2; K++) {
    if (mSt.S6Cover[K][S6C_INDEX] != 0) {
      continue;                                 // already routed
    }

    M = mSt.S5Sme[K];
    for ( ; (I < N - 1) && (M[S5M_INDEX] == 0); I++) {      // lowest free indices, never N-1
      Smr = Rd32 (SMMU_BASE + SMMU_SMR (I));
      S2  = Rd32 (SMMU_BASE + SMMU_S2CR (I));
      if ((Smr & SMR_VALID) != 0) {
        continue;
      }

      if (!S2crIsFault (S2)) {
        mSt.S5Info++;
        continue;
      }

      M[S5M_INDEX]   = BIT31 | I;
      M[S5M_SMR_OLD] = Smr;
      M[S5M_S2_OLD]  = S2;
    }

    if (M[S5M_INDEX] == 0) {
      return R_SMMU_NOFREE;
    }
  }

  Want = mSt.S6Disp[S6D_S2CR] & S2CR_CBNDX_MASK;            // TYPE TRANS, PRIVCFG 0
  Publish ();                                   // breadcrumb with every old value before the first write
  if (ConOk ()) {
    Print (L"    S11: display SMR[%d] -> CB[%d]; writing S2CR = 0x%08x, then SMR, per SID\n", mSt.S6Disp[S6D_INDEX] & 0xFF, Want, Want);
  }

  R = R_OK;
  for (K = 0; K < 2; K++) {
    M = mSt.S5Sme[K];
    I = M[S5M_INDEX] & 0xFF;
    if (M[S5M_INDEX] == 0) {
      continue;
    }

    if ((Rd32 (SMMU_BASE + SMMU_SMR (I)) != M[S5M_SMR_OLD]) || (Rd32 (SMMU_BASE + SMMU_S2CR (I)) != M[S5M_S2_OLD]) || !Same6 ()) {
      mSt.S5Fail = S5F_MOVED | (K << 8);
      R          = R_SMMU_REJECT;
      break;
    }

    M[S5M_INDEX] |= BIT29;
    Smmu5Wr (SMMU_BASE + SMMU_S2CR (I), Want);  // Wr32 ends with dsb sy
    M[S5M_S2_MID] = Rd32 (SMMU_BASE + SMMU_S2CR (I));
    if (((M[S5M_S2_MID] & S2CR5_MASK) != Want) && !S2crIsFault (M[S5M_S2_MID])) {
      mSt.S5Fail = S5F_S2CR | (K << 8);         // neither ours nor FAULT: never make the SMR valid on that
      R          = R_SMMU_S2CR;
      break;
    }

    M[S5M_INDEX] |= BIT30;
    Smmu5Wr (SMMU_BASE + SMMU_SMR (I), SMR5_NEW (mSid5[K]));
    M[S5M_SMR_NEW] = Rd32 (SMMU_BASE + SMMU_SMR (I));
    M[S5M_S2_NEW]  = Rd32 (SMMU_BASE + SMMU_S2CR (I));
    if (M[S5M_SMR_NEW] != SMR5_NEW (mSid5[K])) {
      if (M[S5M_SMR_NEW] == M[S5M_SMR_OLD]) {
        mSt.Flags |= FL_SMMU_SMR_IGNORED;
      }

      mSt.S5Fail = S5F_SMR | (K << 8);
      R          = R_SMMU_REJECT;
      break;
    }

    if ((M[S5M_S2_NEW] & S2CR5_MASK) != Want) {
      mSt.S5Fail = S5F_S2CR | (K << 8);
      R          = R_SMMU_S2CR;
      break;
    }
  }

  for (K = 0; (K < 2) && (R == R_OK); K++) {    // everything once more
    M = mSt.S5Sme[K];
    I = M[S5M_INDEX] & 0xFF;
    if (M[S5M_INDEX] == 0) {
      continue;
    }

    M[S5M_SMR_NEW] = Rd32 (SMMU_BASE + SMMU_SMR (I));
    M[S5M_S2_NEW]  = Rd32 (SMMU_BASE + SMMU_S2CR (I));
    if (M[S5M_S2_NEW] != Want) {
      mSt.Cb4Diff |= S5X_S2CR0 << K;            // PRIVCFG or other bits: reported
    }

    if ((M[S5M_SMR_NEW] != SMR5_NEW (mSid5[K])) || ((M[S5M_S2_NEW] & S2CR5_MASK) != Want) || !Same6 ()) {
      mSt.S5Fail = S5F_FINAL | (K << 8);
      R          = R_SMMU_FINAL;
    }
  }

  if (R != R_OK) {
    Rollback6 ();
    return R;
  }

  mSt.Flags |= FL_SMMU_CREATED | FL_SMMU_VIA_CB;
  return R_OK;
}

#endif                                          // modes 6 and 7

STATIC
UINT8
StepS11SmmuPair (
  VOID
  )
{
  UINT32  Scr0;
  UINT32  Id0;
  UINT32  Id1;
  UINT32  N;
  UINTN   Gr1;
  UINTN   Pg;
  UINT8   R;

  if (RangeMmio (GICD_BASE5, SIZE_4KB)) {
    mSt.Cb4S2crPre = Rd32 (GICD_TYPER5);        // read only: is the MSI Frame path (message-based SPIs) possible at all?
  }

  if (!RangeMmio (SMMU_BASE, SMMU_MAP_SIZE)) {
    return R_NO_MMIO;                           // the whole SMMU window must be GCD type MMIO
  }

  Scr0 = Rd32 (SMMU_BASE + SMMU_SCR0);
  Id0  = Rd32 (SMMU_BASE + SMMU_ID0);
  Id1  = Rd32 (SMMU_BASE + SMMU_ID1);
  N    = Id0 & 0xFF;
  Pg   = ((Id1 & ID1_PAGESIZE) != 0) ? 16 : 12;
  Gr1  = SMMU_BASE + ((UINTN)1 << Pg);
  if (((mSt.Flags & FL_SMMU_EXIDS) != 0) || ((Scr0 & SCR0_EXIDENABLE) != 0) || (Id0 != mSt.SmmuId0) || (Id1 != mSt.Probe[0]) ||
      ((Id0 & ID0_SMS) == 0) || (N < 4) || (N > 128) || (ID1_NUMCB (Id1) == 0) || (ID1_NUMS2CB (Id1) >= ID1_NUMCB (Id1)) ||
      (ID1_NUMCB (Id1) > (1U << (ID1_NUMPAGENDXB (Id1) + 1))) || (Gr1 + ((UINTN)1 << Pg) > SMMU_BASE + SMMU_MAP_SIZE))
  {
    return R_BAD_ADDR;                          // unknown layout: no write, no snapshot
  }

  mSt.S5Info |= S5_LAYOUT_OK;
  Snap5 (N, FALSE);
#if PIPA_PCIE_SMMU_BYPASS >= 6
  R = Disp6 (N);
  Snap5 (N, TRUE);
  After6 ();
#else
  R = Pair5 (N);
  Snap5 (N, TRUE);
  if ((mSt.S5Sme[1][S5M_INDEX] & BIT31) != 0) {
    // the first SID also in the v5..v8 slots
    mSt.SmmuMatch[3]     = BIT31 | BIT30 | (mSt.S5Sme[0][S5M_INDEX] & 0xFF);
    mSt.SmmuSmr[2]       = mSt.S5Sme[0][S5M_SMR_OLD];
    mSt.SmmuSmr[3]       = mSt.S5Sme[0][S5M_SMR_NEW];
    mSt.SmmuS2cr[3]      = mSt.S5Sme[0][S5M_S2_OLD];
    mSt.SmmuS2crAfter[3] = mSt.S5Sme[0][S5M_S2_MID];
    mSt.SmmuS2crAfter[0] = mSt.S5Sme[0][S5M_S2_NEW];
    mSt.SmmuSmr[1]       = mSt.S5Sme[0][S5M_SMR_BACK];
    mSt.SmmuSmr[0]       = mSt.S5Sme[0][S5M_S2_BACK];
  }

#endif
  return R;
}

#else
// S11 v2 (r4, PIPA_PCIE_SMMU_BYPASS=2, image D3e): CREATE the stream mapping for PCIe0.
// Linux sm8250.dtsi iommu-map: RID 0x0 -> 0x1C00, RID 0x100 -> 0x1C01, each mask 0. Which of the two the
// controller emits without config_sid_1_9_0 is not proven, so one SMR id 0x1C00 mask 0x1 covers exactly
// both and nothing else (PCIe1 = 0x1C80, PCIe2 = 0x1D00). Order as arm_smmu_write_sme(): S2CR, then SMR.
// Guards: no EXIDS; S10 found no matching SMR; a fresh rescan finds none either (sCR0.SMCFCFG=1 would fault
// on a double match); the chosen index is the highest one whose SMR reads VALID=0 right before the write;
// SMR and S2CR are read back, any difference -> old SMR written back first (stream unmatched again), then
// the old S2CR. sCR0 (USFCFG) and every other SMR/S2CR are never written.
STATIC
UINT8
StepS11SmmuCreate (
  VOID
  )
{
  UINT32  N;
  UINT32  I;
  UINT32  J;
  UINT32   OldSmr;
  UINT32   OldS2cr;
#if PIPA_PCIE_SMMU_BYPASS != 4
  UINT32   NewSmr;
  UINT32   NewS2cr;
  UINT32   Type;
  UINT32   Cb;
  UINTN    Gr1;
  UINTN    CbBase;
  BOOLEAN  FaultConv;
  BOOLEAN  CbWritten;
  UINT8    R;

  Cb     = 0;
  Gr1    = 0;
  CbBase = 0;
#endif
  if ((mSt.Flags & FL_SMMU_EXIDS) != 0) {
    return R_BAD_ADDR;
  }

  if (mSt.SmmuMatch[0] != 0) {
    return R_SMMU_EXISTS;                       // something already maps these SIDs: leave it to its owner
  }

  N = mSt.SmmuNumSmr & 0xFF;
  if ((N == 0) || (N > 128)) {
    return R_BAD_ADDR;
  }

  for (J = 0; J < N; J++) {                     // fresh rescan: still no SMR matching 0x1C00/0x1C01
    OldSmr = Rd32 (SMMU_BASE + SMMU_SMR (J));
    if (SmrMatches (OldSmr, SMMU_SID_RP) || SmrMatches (OldSmr, SMMU_SID_EP)) {
      return R_SMMU_EXISTS;
    }
  }

  for (I = N; I > 0; I--) {                     // highest free index (Linux allocates from 0 upwards)
    if ((Rd32 (SMMU_BASE + SMMU_SMR (I - 1)) & SMR_VALID) == 0) {
      break;
    }
  }

  if (I == 0) {
    return R_SMMU_NOFREE;
  }

  I--;
  OldSmr           = Rd32 (SMMU_BASE + SMMU_SMR (I));
  OldS2cr          = Rd32 (SMMU_BASE + SMMU_S2CR (I));
  mSt.SmmuMatch[3] = BIT31 | BIT30 | I;
  mSt.SmmuSmr[2]   = OldSmr;
  mSt.SmmuS2cr[3]  = OldS2cr;
  if ((OldSmr & SMR_VALID) != 0) {
    return R_SMMU_NOFREE;                       // changed under us: write nothing
  }

#if PIPA_PCIE_SMMU_BYPASS == 4
  return S11CbDirect (I, OldSmr, OldS2cr);
#else
  Publish ();                                   // breadcrumb with index/old values before the first write
  if (ConOk ()) {
    Print (L"    S11: write S2CR[%d] = 0x%08x (BYPASS), SMR[%d] = 0x%08x\n", I, SMMU_NEW_S2CR, I, SMMU_NEW_SMR);
  }

  Wr32 (SMMU_BASE + SMMU_S2CR (I), SMMU_NEW_S2CR);
  Wr32 (SMMU_BASE + SMMU_SMR (I), SMMU_NEW_SMR);
  NewSmr               = Rd32 (SMMU_BASE + SMMU_SMR (I));
  NewS2cr              = Rd32 (SMMU_BASE + SMMU_S2CR (I));
  mSt.SmmuSmr[3]       = NewSmr;
  mSt.SmmuS2crAfter[3] = NewS2cr;
  Type                 = (NewS2cr & S2CR_TYPE_MASK) >> S2CR_TYPE_SHIFT;
  if ((NewSmr == SMMU_NEW_SMR) && (Type == S2CR_TYPE_BYPASS)) {
    mSt.Flags |= FL_SMMU_CREATED;
    return R_OK;
  }

  FaultConv = FALSE;
  CbWritten = FALSE;
  if (NewSmr != SMMU_NEW_SMR) {
    if (NewSmr == OldSmr) {
      mSt.Flags |= FL_SMMU_SMR_IGNORED;         // write silently dropped (hypervisor), nothing matched
    }

    R = R_SMMU_REJECT;
  } else {
    mSt.Flags |= FL_SMMU_QUIRK;                 // SMR took, BYPASS did not (arm-smmu-qcom.c bypass quirk)
    R          = R_SMMU_QUIRK;
    FaultConv  = (BOOLEAN)(Type == S2CR_TYPE_FAULT);
    if ((PIPA_PCIE_SMMU_BYPASS == 3) && FaultConv) {
      R = S11CbFallback (I, &Gr1, &CbBase, &Cb, &CbWritten);
      if (R == R_OK) {
        mSt.Flags |= FL_SMMU_CREATED | FL_SMMU_VIA_CB;
        return R_OK;
      }
    }
  }

  // Roll back: unmatch first (stream no longer reaches our S2CR), then S2CR, then the CB (nothing points to it).
  Wr32 (SMMU_BASE + SMMU_SMR (I), OldSmr);
  S2crRestore (I, OldS2cr, FaultConv);
  if (CbWritten) {
    Wr32 (Gr1 + SMMU_GR1_CBAR (Cb), mSt.SmmuS2cr[2]);
    Wr32 (CbBase + SMMU_CB_SCTLR, mSt.SmmuS2cr[1]);   // M was 0 before (checked): never enables translation
  }

  mSt.SmmuSmr[1] = Rd32 (SMMU_BASE + SMMU_SMR (I));
  mSt.SmmuSmr[0] = Rd32 (SMMU_BASE + SMMU_S2CR (I));
  if (CbWritten) {
    mSt.SmmuMatch[1] = Rd32 (Gr1 + SMMU_GR1_CBAR (Cb));   // r6 (reviewer r5): CB state after the rollback
    mSt.SmmuMatch[2] = Rd32 (CbBase + SMMU_CB_SCTLR);
  }

  mSt.Flags     |= FL_SMMU_ROLLBACK;
  return R;
#endif
}

#endif

// ---------------------------------------------------------------------------------------------
// S12 (r6): D3f = SSDT PIPAPCI0 (ACPI v30, PipaPci0Ssdt.h) + FADT OemId "QCOM  " -> "NXPMX6" in place
// (research/uefi-d3-pcie-20261201.md 15.8/15.9; as edk2-rk3588 AcpiPlatformDxe: locate, CopyMem, checksum).
// Gates: S9 OK (caller), RP header type (DBI+0x0E) = 0x01 (bit7 multi-function = 0, type 1 bridge), r7: EP header
// type (cfg 0x0E, Ep[2] bit23) not multi-function, PARF_LTSSM
// still enabled + L0; OEMID builds also check the FADT (checksum 0, OemId QCOM/NXPMX6) BEFORE the SSDT goes in,
// and a failed SSDT readback or FADT patch uninstalls the SSDT again (PCI0 never without NXPMX6). The SSDT goes in through EFI_ACPI_TABLE_PROTOCOL (AcpiTableDxe copies it, sets its checksum
// and re-checksums the XSDT). The FADT is patched afterwards and only when the SSDT is in (SSDT builds): AcpiTableDxe
// keeps exactly one FADT (the one the XSDT points to); the XSDT holds only its address, so the FADT checksum is all
// that changes. RSDP/XSDT OemId stay "QCOM  " (the HAL errata match reads the FACP header only).
// Readback of both through the XSDT of the ACPI 2.0 RSDP in the system table = what the loader hands to Windows.
// ---------------------------------------------------------------------------------------------

STATIC CONST UINT8  mOemQcom[6] = { 'Q', 'C', 'O', 'M', ' ', ' ' };
STATIC CONST UINT8  mOemNxp[6]  = { 'N', 'X', 'P', 'M', 'X', '6' };
STATIC UINT8        mSsdtBuf[sizeof (mPipaPci0Ssdt)];   // writable copy handed to InstallAcpiTable

STATIC
EFI_ACPI_DESCRIPTION_HEADER *
D3fXsdt (
  VOID
  )
{
  EFI_ACPI_2_0_ROOT_SYSTEM_DESCRIPTION_POINTER  *Rsdp;
  EFI_ACPI_DESCRIPTION_HEADER                   *Xsdt;

  Rsdp = NULL;
  if (EFI_ERROR (EfiGetSystemConfigurationTable (&gEfiAcpi20TableGuid, (VOID **)&Rsdp)) || (Rsdp == NULL) ||
      (Rsdp->Signature != EFI_ACPI_2_0_ROOT_SYSTEM_DESCRIPTION_POINTER_SIGNATURE) || (Rsdp->Revision < 2) ||
      (Rsdp->XsdtAddress == 0))
  {
    return NULL;
  }

  Xsdt = (EFI_ACPI_DESCRIPTION_HEADER *)(UINTN)Rsdp->XsdtAddress;
  if ((Xsdt->Signature != EFI_ACPI_2_0_EXTENDED_SYSTEM_DESCRIPTION_TABLE_SIGNATURE) ||
      (Xsdt->Length < sizeof (EFI_ACPI_DESCRIPTION_HEADER)) || (Xsdt->Length > SIZE_64KB))
  {
    return NULL;
  }

  return Xsdt;
}

// First XSDT entry with Signature (and OemTableId when TableId != NULL). XSDT entries are unaligned UINT64.
STATIC
EFI_ACPI_DESCRIPTION_HEADER *
D3fFind (
  IN  EFI_ACPI_DESCRIPTION_HEADER  *Xsdt,
  IN  UINT32                       Signature,
  IN  CONST UINT8                  *TableId,
  OUT UINT32                       *Index
  )
{
  EFI_ACPI_DESCRIPTION_HEADER  *T;
  UINTN                        N;
  UINTN                        I;

  N = (Xsdt->Length - sizeof (EFI_ACPI_DESCRIPTION_HEADER)) / sizeof (UINT64);
  for (I = 0; I < N; I++) {
    T = (EFI_ACPI_DESCRIPTION_HEADER *)(UINTN)ReadUnaligned64 (
                                                (UINT64 *)((UINT8 *)Xsdt + sizeof (EFI_ACPI_DESCRIPTION_HEADER) + I * sizeof (UINT64))
                                                );
    if ((T != NULL) && (T->Signature == Signature) && ((TableId == NULL) || (CompareMem (&T->OemTableId, TableId, 8) == 0))) {
      *Index = (UINT32)I;
      return T;
    }
  }

  return NULL;
}

// Rollback of a just-installed SSDT (readback or FADT patch failed): the table must never stay without the patch.
STATIC
VOID
D3fUninstall (
  IN EFI_ACPI_TABLE_PROTOCOL  *Acpi,
  IN UINTN                    Key
  )
{
  if (!EFI_ERROR (Acpi->UninstallAcpiTable (Acpi, Key))) {
    mSt.EpIdAfterBlk |= BIT30;
  }

  mSt.EpIdAfterBlk &= ~BIT31;                   // r7: no longer "installed and identical"

  mSt.Flags &= ~FL_D3F_SSDT_OK;
}

// FACP from the XSDT, valid length and checksum 0, else NULL.
STATIC
EFI_ACPI_DESCRIPTION_HEADER *
D3fFadt (
  IN EFI_ACPI_DESCRIPTION_HEADER  *Xsdt
  )
{
  EFI_ACPI_DESCRIPTION_HEADER  *T;
  UINT32                       Idx;

  T = (Xsdt != NULL) ? D3fFind (Xsdt, EFI_ACPI_2_0_FIXED_ACPI_DESCRIPTION_TABLE_SIGNATURE, NULL, &Idx) : NULL;
  if ((T == NULL) || (T->Length < sizeof (EFI_ACPI_DESCRIPTION_HEADER)) || (T->Length > SIZE_64KB) ||
      (CalculateSum8 ((UINT8 *)T, T->Length) != 0))
  {
    return NULL;
  }

  return T;
}

STATIC
UINT8
StepS12D3f (
  VOID
  )
{
  EFI_ACPI_TABLE_PROTOCOL      *Acpi;
  EFI_ACPI_DESCRIPTION_HEADER  *Xsdt;
  EFI_ACPI_DESCRIPTION_HEADER  *T;
  EFI_STATUS                   Status;
  UINTN                        Key;
  UINT32                       Idx;
  UINT32                       L;
  UINT8                        Hdr;
  UINT8                        OldOem[6];
  UINT8                        OldSum;
  BOOLEAN                      Installed;
  BOOLEAN                      Exists;

  Hdr            = (UINT8)(Rd32 (PCIE0_DBI + 0x0C) >> 16);   // DBI+0x0E header type
  mSt.RunCounter = (mSt.RunCounter & 0xFFU) | ((UINT32)Hdr << 8);   // r7: keep R_IN_PROGRESS (0x04) in byte 0
  if (Hdr != 0x01) {
    mSt.Flags |= FL_D3F_SKIPPED;                // bit7 = multi-function (dev 0 fn 1..7 would alias), or not a bridge
    return R_D3F_HDR;
  }

  if ((mSt.Ep[2] & BIT23) != 0) {               // r7: EP cfg 0x0C bits 23:16 = header type, bit7 = multi-function:
    mSt.Flags |= FL_D3F_SKIPPED;                // fn 1..7 of 01:00 would be enumerated (NXPMX6 filters dev, not fn)
    return R_D3F_EPMF;
  }

  L = Rd32 (PCIE0_PARF + PARF_LTSSM);
  if ((L & 0x13F) != 0x111) {
    mSt.EpIdAfterBlk = L;
    mSt.Flags       |= FL_D3F_SKIPPED;          // same rule as PIPAPCI0._STA: LTSSM_EN + L0
    return R_D3F_LINK;
  }

  Acpi = NULL;
  Xsdt = D3fXsdt ();
  if ((Xsdt == NULL) ||
      ((PIPA_D3F_SSDT != 0) && (EFI_ERROR (gBS->LocateProtocol (&gEfiAcpiTableProtocolGuid, NULL, (VOID **)&Acpi)) || (Acpi == NULL))))
  {
    return R_D3F_NOACPI;
  }

  // OEMID builds: the FADT is checked BEFORE the SSDT goes in, so that PCI0 never appears without NXPMX6.
  if (PIPA_D3F_OEMID != 0) {
    T = D3fFadt (Xsdt);
    if (T == NULL) {
      return R_D3F_NOFADT;
    }

    mSt.RunCounter  |= (UINT32)T->Checksum << 16;
    mSt.RpIdAfterBlk = ReadUnaligned32 ((UINT32 *)T->OemId);
    if ((CompareMem (T->OemId, mOemNxp, sizeof (mOemNxp)) != 0) && (CompareMem (T->OemId, mOemQcom, sizeof (mOemQcom)) != 0)) {
      return R_D3F_OEMID;                       // unknown firmware: leave its FADT alone, no SSDT either
    }
  }

  Installed = FALSE;
  Exists    = FALSE;
  Key       = 0;
  if (PIPA_D3F_SSDT != 0) {
    T = D3fFind (Xsdt, EFI_ACPI_2_0_SECONDARY_SYSTEM_DESCRIPTION_TABLE_SIGNATURE, &mPipaPci0Ssdt[16], &Idx);
    if (T != NULL) {
      // r7: someone (a second ReadyToBoot?) already put a PIPAPCI0 in: not installed twice, but the FADT below is
      // still made NXPMX6 so that PCI0 never stands without the mirror filter.
      Exists           = TRUE;
      mSt.EpIdAfterBlk = (T->Length & 0xFFFF) | ((Idx & 0x3FFF) << 16);
    }
  }

  if ((PIPA_D3F_SSDT != 0) && !Exists) {
    if (ConOk ()) {
      Print (L"    D3f: installing SSDT PIPAPCI0 (ACPI %a, %d bytes)...\n", D3F_SSDT_NAME, (UINT32)sizeof (mPipaPci0Ssdt));
    }

    CopyMem (mSsdtBuf, mPipaPci0Ssdt, sizeof (mSsdtBuf));
    Status = Acpi->InstallAcpiTable (Acpi, mSsdtBuf, sizeof (mSsdtBuf), &Key);
    if (EFI_ERROR (Status)) {
      mSt.Probe[1] = BIT31 | (UINT32)(Status & 0xFF);
      return R_D3F_INSTALL;
    }

    Installed    = TRUE;
    mSt.Probe[1] = (UINT32)Key;
    Xsdt         = D3fXsdt ();                  // the XSDT may have moved (AcpiTableDxe reallocates it when full)
    T            = (Xsdt != NULL) ?
                   D3fFind (Xsdt, EFI_ACPI_2_0_SECONDARY_SYSTEM_DESCRIPTION_TABLE_SIGNATURE, &mPipaPci0Ssdt[16], &Idx) : NULL;
    if (T != NULL) {
      mSt.EpIdAfterBlk = (T->Length & 0xFFFF) | ((Idx & 0x3FFF) << 16);
    }

    if ((T == NULL) || (T->Length != sizeof (mPipaPci0Ssdt)) ||
        (CompareMem (T, mPipaPci0Ssdt, OFFSET_OF (EFI_ACPI_DESCRIPTION_HEADER, Checksum)) != 0) ||
        (CompareMem ((UINT8 *)T + OFFSET_OF (EFI_ACPI_DESCRIPTION_HEADER, Checksum) + 1,
                     &mPipaPci0Ssdt[OFFSET_OF (EFI_ACPI_DESCRIPTION_HEADER, Checksum) + 1],
                     sizeof (mPipaPci0Ssdt) - OFFSET_OF (EFI_ACPI_DESCRIPTION_HEADER, Checksum) - 1) != 0) ||
        (CalculateSum8 ((UINT8 *)T, T->Length) != 0))
    {
      D3fUninstall (Acpi, Key);
      return R_D3F_RDBACK;
    }

    mSt.EpIdAfterBlk |= BIT31;
    mSt.Flags        |= FL_D3F_SSDT_OK;
  }

  if (PIPA_D3F_OEMID != 0) {
    T = D3fFadt (Xsdt);                         // again through the (possibly new) XSDT
    if ((T == NULL) ||
        ((CompareMem (T->OemId, mOemNxp, sizeof (mOemNxp)) != 0) && (CompareMem (T->OemId, mOemQcom, sizeof (mOemQcom)) != 0)))
    {
      if (Installed) {
        D3fUninstall (Acpi, Key);
      }

      return (T == NULL) ? R_D3F_NOFADT : R_D3F_OEMID;
    }

    CopyMem (OldOem, T->OemId, sizeof (OldOem));
    OldSum = T->Checksum;
    if (CompareMem (T->OemId, mOemNxp, sizeof (mOemNxp)) != 0) {
      Publish ();                               // breadcrumb before the only write to the FADT
      if (ConOk ()) {                           // r7: last line on screen if the write faults (RO page -> exception)
        Print (L"    D3f: patching FADT OemId at 0x%lx (%d bytes)...\n", (UINT64)(UINTN)T, T->Length);
      }

      CopyMem (T->OemId, mOemNxp, sizeof (mOemNxp));
      T->Checksum = 0;
      T->Checksum = CalculateCheckSum8 ((UINT8 *)T, T->Length);
    }

    mSt.RpIdAfterBlk = ReadUnaligned32 ((UINT32 *)T->OemId);
    mSt.RunCounter   = (mSt.RunCounter & 0x00FFFFFFU) | ((UINT32)T->Checksum << 24);
    if ((CompareMem (T->OemId, mOemNxp, sizeof (mOemNxp)) != 0) || (CalculateSum8 ((UINT8 *)T, T->Length) != 0)) {
      CopyMem (T->OemId, OldOem, sizeof (OldOem));   // put the old header back, then remove the SSDT
      T->Checksum = OldSum;
      if (Installed) {
        D3fUninstall (Acpi, Key);
      }

      return R_D3F_FADTSUM;
    }

    mSt.Flags |= FL_D3F_OEMID_OK;
  }

  return Exists ? R_D3F_EXISTS : R_OK;
}

// ---------------------------------------------------------------------------------------------
// Console progress (r3). Only gST->ConOut; no file system is ever opened (read or write).
// ---------------------------------------------------------------------------------------------

STATIC CONST CHAR8  *mStepName[NSTEPS + 3] = {
  "S0 map+snapshot", "S1 rails (RPMh)",   "S2 TLMM PERST#/CLKREQ#",  "S3 GDSC+clocks",
  "S4 BCR+PARF",     "S5 QMP PHY",        "S6 WLAN_EN",              "S7 PERST# off + RC DBI",
  "S8 LTSSM/link",   "S9 iATU+cfg read",  "S10 SMMU read",           "S11 SMMU bypass",
  "S12 D3f ACPI"
};

STATIC UINT64  mRtbTick;

STATIC
BOOLEAN
ConOk (
  VOID
  )
{
  return (BOOLEAN)((gST != NULL) && (gST->ConOut != NULL));
}

STATIC
CONST CHAR8 *
ResName (
  IN UINT8  R
  )
{
  switch (R) {
    case R_NOT_RUN:     return "not run";
    case R_OK:          return "OK";
    case R_DISABLED:    return "disabled";
    case R_SKIPPED:     return "skipped";
    case R_IN_PROGRESS: return "IN PROGRESS";
    case R_NO_MMIO:     return "NO MMIO";
    case R_TIMEOUT:     return "TIMEOUT";
    case R_NO_PROTO:    return "NO PROTOCOL";
    case R_BAD_REV:     return "BAD REVISION";
    case R_BAD_ADDR:    return "BAD ADDRESS";
    case R_RPMH_ERR:    return "RPMH ERROR";
    case R_NO_LINK:     return "NO LINK";
    case R_BAD_ID:      return "BAD ID";
    case R_ATU_ERR:     return "ATU ERROR";
    case R_CLK_STUCK:   return "CLOCK STUCK";
    case R_SMMU_QUIRK:  return "SMMU QUIRK";
    case R_SMMU_EXISTS: return "SMR EXISTS";
    case R_SMMU_NOFREE: return "NO FREE SMR";
    case R_SMMU_REJECT: return "SMR REJECTED";
    case R_SMMU_NOCB:   return "NO FREE CB";
    case R_SMMU_CBFAIL: return "CB REJECTED";
    case R_D3F_HDR:     return "RP HEADER";
    case R_D3F_LINK:    return "LINK NOT L0";
    case R_D3F_NOACPI:  return "NO ACPI";
    case R_D3F_INSTALL: return "INSTALL FAILED";
    case R_D3F_RDBACK:  return "SSDT READBACK";
    case R_D3F_NOFADT:  return "NO FADT";
    case R_D3F_OEMID:   return "FADT OEMID ?";
    case R_D3F_FADTSUM: return "FADT READBACK";
    case R_D3F_EXISTS:  return "SSDT EXISTS";
    case R_D3F_EPMF:    return "EP MULTI-FUNC";
#if PIPA_PCIE_SMMU_BYPASS >= 5
    case R_SMMU_DIAG:   return "SMR DIAG";
    case R_SMMU_S2CR:   return "S2CR REJECTED";
    case R_SMMU_FINAL:  return "FINAL READBACK";
#endif
#if PIPA_PCIE_SMMU_BYPASS >= 6
    case R_SMMU_NODISP: return "NO DISPLAY SMR";
    case R_SMMU_DISPCB: return "DISPLAY CB";
#endif
#if PIPA_PCIE_SMMU_BYPASS == 7
    case R_SMMU_VA32:   return "VA64=0 REFUSED";
#endif
#if PIPA_PCIE_SMMU_BYPASS == 8
    case R_SMMU_MOVED:  return "SMR TABLE CHANGED";
#endif
#if PIPA_PCIE_BDF_WRITE != 0
    case R_BDF_GDSC:     return "GDSC OR RESET";
    case R_BDF_CLK:      return "CLOCK OFF";
    case R_BDF_HWCTL:    return "CLOCK HW_CTL";
    case R_BDF_LINK:     return "LINK NOT L0";
    case R_BDF_CFG:      return "CFG BYPASS OR ONES";
    case R_BDF_EP:       return "EP BME OR ONES";
    case R_BDF_ONES:     return "ENTRY ALL ONES";
    case R_BDF_MOVED:    return "TABLE CHANGING";
    case R_BDF_RESTORED: return "READBACK DIFFERS, RESTORED";
    case R_BDF_NOTREST:  return "READBACK DIFFERS, NOT RESTORED";
    case R_BDF_BLOCKED:  return "WRITE FILTER REFUSED (code bug)";
#endif
    default:            return "?";
  }
}

STATIC
VOID
ConStepStart (
  IN UINTN  S
  )
{
  if (ConOk ()) {
    Print (L"[pcie %6d ms] %a: start\n", ElapsedUs (mRtbTick) / 1000, mStepName[S]);
  }
}

// r5: one unambiguous "S11 RESULT:" line for every outcome of S11 v2/v3 (status fields only).
STATIC
VOID
ConS11Verdict (
  VOID
  )
{
#if PIPA_PCIE_SMMU_BYPASS == 8
  STATIC CONST CHAR8  *Typ[4] = { "TRANS", "BYPASS", "FAULT", "?" };
  UINT32              *M;
  UINT32              K;
  UINT32              V;

  Print (
    L"    S11 r12: %d reads, %d writes, last address 0x%08x (%a), %d ms%a\n", mSt.S8Reads, mSt.S8Writes, mSt.S8LastAddr & ~3U,
    ((mSt.S8LastAddr & 2) != 0) ? "W" : (((mSt.S8LastAddr & 1) != 0) ? "R" : "none"), mSt.S8Us / 1000,
    ((mSt.S8Info & S8_BLOCKED) != 0) ? "  !! ACCESS FILTER REFUSED SOMETHING (code bug)" : ""
    );
#if PIPA_PCIE_SMMU8_WIN != 0
  if ((mSt.SwInfo & SW_SCAN_DONE) != 0) {
    Print (
      L"    S11 SCAN 3 %a: after the last write, %d unexpected entries, %d changed but invalid, %d ms; VALID %08x %08x %08x %08x\n",
      ((mSt.SwInfo & SW_SCAN_OK) != 0) ? "OK" : "FAILED", (mSt.SwInfo >> 8) & 0xFF, (mSt.SwInfo >> 16) & 0xFF, mSt.SwUs / 1000,
      mSt.SwMap[3], mSt.SwMap[2], mSt.SwMap[1], mSt.SwMap[0]
      );
    for (K = 0; K < 2; K++) {
      if ((mSt.S5Sme[K][S5M_INDEX] & BIT29) != 0) {
        Print (
          L"    S11 SCAN 3 ours: SMR[%d] 0x%08x (want 0x%08x) S2CR 0x%08x (want 0x%08x)\n", mSt.S5Sme[K][S5M_INDEX] & 0xFF, mSt.SwOwn[K][0],
          SMR5_NEW (mSid5[K]), mSt.SwOwn[K][1], mSt.S6Disp[S6D_S2CR] & S2CR_CBNDX_MASK
          );
      }
    }

    if (mSt.SwBad[0] != 0) {
      Print (L"    S11 SCAN 3 first unexpected: SMR[%d] 0x%08x S2CR 0x%08x\n", mSt.SwBad[0] & 0xFF, mSt.SwBad[1], mSt.SwBad[2]);
    }
  } else {
    Print (L"    S11 SCAN 3: NOT MADE\n");
  }

#endif
  if (mSt.S8Reads > 2) {
    for (K = 0; K < 2; K++) {
      Print (
        L"    map scan %d (index 127..0): VALID %08x %08x %08x %08x  S2CR-not-FAULT %08x %08x %08x %08x\n", K + 1, mSt.S5Map[K][3],
        mSt.S5Map[K][2], mSt.S5Map[K][1], mSt.S5Map[K][0], mSt.S5Map[K + 2][3], mSt.S5Map[K + 2][2], mSt.S5Map[K + 2][1], mSt.S5Map[K + 2][0]
        );
    }

    V = mSt.S5Cnt & 0xFF;
    Print (L"    S11 valid SMRs in scan 1: %d, SMR/S2CR in index order:\n", V);
    for (K = 0; (K < ARRAY_SIZE (mSt.S5Valid)) && (K < V); K++) {
      Print (L"%a%08x/%08x", ((K % 8) == 0) ? "    " : "  ", mSt.S5Valid[K][0], mSt.S5Valid[K][1]);
      if (((K % 8) == 7) || (K == V - 1) || (K == ARRAY_SIZE (mSt.S5Valid) - 1)) {
        Print (L"\n");
      }
    }

    for (K = 0; (K < ARRAY_SIZE (mSt.S5Diff)) && (mSt.S5Diff[K][0] != 0); K++) {
      Print (
        L"    scan 2 differs from scan 1: SMR[%d] 0x%08x S2CR 0x%08x%a\n", mSt.S5Diff[K][0] & 0xFF, mSt.S5Diff[K][1], mSt.S5Diff[K][2],
        (((mSt.S5Sme[0][S5M_INDEX] & BIT29) != 0) && ((mSt.S5Diff[K][0] & 0xFF) == (mSt.S5Sme[0][S5M_INDEX] & 0xFF))) ? " (ours)" : " NOT OURS"
        );
    }

    V = mSt.S6Disp[S6D_INDEX];
    if (V == 0) {
      Print (L"    S11 DISPLAY: %a\n", (mSt.Result2[1] == R_SMMU_NODISP) ? "no valid SMR covers SID 0x0820" : "not looked for");
    } else {
      Print (
        L"    S11 DISPLAY SMR[%d] 0x%08x (%d valid SMR covers SID 0x0820) -> %a cb %d (S2CR 0x%08x)\n", V & 0xFF, mSt.S6Disp[S6D_SMR],
        (V >> 8) & 0xFF, Typ[(mSt.S6Disp[S6D_S2CR] & S2CR_TYPE_MASK) >> S2CR_TYPE_SHIFT], mSt.S6Disp[S6D_S2CR] & S2CR_CBNDX_MASK, mSt.S6Disp[S6D_S2CR]
        );
    }
  }

  if ((mSt.S8Info & S8_SCTLR) != 0) {
    Print (
      L"    S11 DISPLAY CB SCTLR 0x%08x (M %d). CBAR, CBA2R (VA64), FSR, TCR, TTBR: NOT READ in r12\n", mSt.S6Disp[S6D_SCTLR],
      mSt.S6Disp[S6D_SCTLR] & CB_SCTLR_M
      );
  }

  for (K = 0; K < 2; K++) {
    V = mSt.S6Cover[K][S6C_INDEX];
    if (V != 0) {
      Print (
        L"    S11 SID 0x%04x already matched: SMR[%d] 0x%08x (%d valid) S2CR 0x%08x %a -> %a; its bank is not read\n", mSid5[K], V & 0xFF,
        mSt.S6Cover[K][S6C_SMR], (V >> 8) & 0xFF, mSt.S6Cover[K][S6C_S2CR], Typ[(mSt.S6Cover[K][S6C_S2CR] & S2CR_TYPE_MASK) >> S2CR_TYPE_SHIFT],
        ((V & BIT30) != 0) ? "kept" : "REFUSED"
        );
    }

    M = mSt.S5Sme[K];
    if ((M[S5M_INDEX] & BIT29) != 0) {
      Print (
        L"    S11 SID 0x%04x idx %d: SMR 0x%08x -> 0x%08x (want 0x%08x), S2CR 0x%08x -> 0x%08x (want 0x%08x)\n", mSid5[K], M[S5M_INDEX] & 0xFF,
        M[S5M_SMR_OLD], M[S5M_SMR_NEW], SMR5_NEW (mSid5[K]), M[S5M_S2_OLD], M[S5M_S2_NEW], mSt.S6Disp[S6D_S2CR] & S2CR_CBNDX_MASK
        );
    }
  }

  if ((mSt.S6Info & S6_COVERED) != 0) {
    Print (L"    S11 RESULT: ALREADY-ROUTED (r12): both SIDs already had an SMR with S2CR not FAULT, nothing written. Their banks were not read.\n");
    return;
  }

  if (((mSt.Flags & FL_SMMU_CREATED) != 0) && (((mSt.S5Sme[0][S5M_INDEX] & mSt.S5Sme[1][S5M_INDEX]) & BIT29) == 0)) {
    K = ((mSt.S5Sme[0][S5M_INDEX] & BIT29) != 0) ? 0 : 1;
    Print (
      L"    S11 RESULT: CREATED-ONE (r12): QHEE accepted SID 0x%04x -> display CB[%d]%a; SID 0x%04x already had a route (not read). VA64 not measured.\n",
      mSid5[K], mSt.S6Disp[S6D_S2CR] & S2CR_CBNDX_MASK, (mSt.Cb4Diff != 0) ? ", S2CR with extra bits" : "", mSid5[1 - K]
      );
    return;
  }

  if ((mSt.Flags & FL_SMMU_CREATED) != 0) {
    Print (
      L"    S11 RESULT: CREATED (r12): QHEE accepted both SMR/S2CR pairs, SIDs 0x1C00/0x1C01 -> display CB[%d]%a. VA64 not measured.\n",
      mSt.S6Disp[S6D_S2CR] & S2CR_CBNDX_MASK, (mSt.Cb4Diff != 0) ? ", S2CR with extra bits" : ""
      );
    return;
  }

  if ((mSt.Flags & FL_SMMU_ROLLBACK) == 0) {
    Print (L"    S11 RESULT: NOTHING WRITTEN (%a)\n", ResName (mSt.Result2[1]));
    return;
  }

  for (K = 0; K < 2; K++) {
    M = mSt.S5Sme[K];
    if ((M[S5M_INDEX] & BIT29) != 0) {
      Print (
        L"    S11 after rollback SMR[%d] 0x%08x (old 0x%08x)  S2CR 0x%08x (old 0x%08x)\n", M[S5M_INDEX] & 0xFF, M[S5M_SMR_BACK],
        M[S5M_SMR_OLD], M[S5M_S2_BACK], M[S5M_S2_OLD]
        );
    }
  }

  K = (mSt.S5Fail >> 8) & 1;
#if PIPA_PCIE_SMMU8_WIN != 0
  if ((mSt.S5Fail & 0xFF) == S5F_FINAL) {
    Print (L"    S11 RESULT: SCAN 3 FAILED after both SIDs");
  } else
#endif
  if ((mSt.S5Fail & 0xFF) == S5F_MOVED) {
    Print (L"    S11 RESULT: STOPPED before SID 0x%04x (%a)", mSid5[K], ResName (mSt.Result2[1]));
  } else {
    Print (
      L"    S11 RESULT: REJECTED (%a), idx %d SID 0x%04x",
      ((mSt.Flags & FL_SMMU_SMR_IGNORED) != 0) ? "SMR IGNORED" : (((mSt.S5Fail & 0xFF) == S5F_SMR) ? "SMR readback differs" : "S2CR TRANS not taken"),
      mSt.S5Sme[K][S5M_INDEX] & 0xFF, mSid5[K]
      );
  }

  Print (L" -> ROLLED BACK%a\n", ((mSt.S5Fail & S5F_NOTRESTORED) != 0) ? " INCOMPLETE" : "");
#if PIPA_PCIE_SMMU8_WIN != 0
  if (((mSt.S5Fail & S5F_NOTRESTORED) != 0) && !Incomplete8 ()) {
    Print (L"    S11 only S2CR FAULT 0x000200ff -> 0x00020000 differs: allowed, the boot goes on without PCI0\n");
  }

#endif
#elif PIPA_PCIE_SMMU_BYPASS >= 5
  STATIC CONST CHAR8  *Typ[4]   = { "TRANS ", "BYPASS", "FAULT ", "?     " };
  STATIC CONST CHAR8  *Stage[8] = { "", "SMR diagnostic read back VALID=1", "CB readback gate failed",
                                    "SMR/S2CR changed since the selection", "SMR readback differs", "S2CR not FAULT with the SMR valid",
                                    "S2CR TRANS not taken", "final readback differs" };
#if PIPA_PCIE_SMMU_BYPASS >= 6
  UINT32              *C;
#endif
  UINT32              *M;
  UINT32              I;
  UINT32              K;
  UINT32              V;
  UINT32              N;

  N = mSt.SmmuNumSmr & 0xFF;
  V = mSt.Cb4S2crPre;
  if (V != 0) {
    Print (L"    GICD_TYPER 0x%08x: MBIS %d (1 = message-based SPIs supported), %d SPIs (read only)\n", V, ((V & TYPER_MBIS) != 0) ? 1 : 0, TYPER_SPIS (V));
  } else {
    Print (L"    GICD_TYPER not read (GICD is not GCD MMIO)\n");
  }

  if ((mSt.S5Info & S5_LAYOUT_OK) != 0) {
    Print (
      L"    S11 SNAPSHOT: valid SMRs before %d, entries changed after S11 %d, context banks in use %d\n",
      mSt.S5Cnt & 0xFF, (mSt.S5Cnt >> 8) & 0xFF, (mSt.S5Cnt >> 16) & 0xFF
      );
    for (I = 0; I < 2; I++) {
      Print (
        L"    map %a (index 127..0): VALID %08x %08x %08x %08x  S2CR-not-FAULT %08x %08x %08x %08x\n",
        (I == 0) ? "before" : "after ", mSt.S5Map[I][3], mSt.S5Map[I][2], mSt.S5Map[I][1], mSt.S5Map[I][0],
        mSt.S5Map[I + 2][3], mSt.S5Map[I + 2][2], mSt.S5Map[I + 2][1], mSt.S5Map[I + 2][0]
        );
    }

    K = 0;
    for (I = 0; (I < N) && (K < ARRAY_SIZE (mSt.S5Valid)); I++) {
      if ((mSt.S5Map[0][I / 32] & (1U << (I % 32))) != 0) {
        V = mSt.S5Valid[K][1];
        Print (
          L"%a[%02d] id 0x%04x mask 0x%04x %a cb %02d (S2CR %08x)", ((K & 1) == 0) ? "    SMR" : "   SMR", I,
          mSt.S5Valid[K][0] & 0xFFFF, (mSt.S5Valid[K][0] >> 16) & 0x7FFF, Typ[(V & S2CR_TYPE_MASK) >> S2CR_TYPE_SHIFT],
          V & S2CR_CBNDX_MASK, V
          );
        K++;
        if ((K & 1) == 0) {
          Print (L"\n");
        }
      }
    }

    if ((K & 1) != 0) {
      Print (L"\n");
    }

    for (K = 0; (K < ARRAY_SIZE (mSt.S5Cb)) && (mSt.S5Cb[K][0] != 0); K++) {
      Print (
        L"%aCB %02d x%d CBAR %08x SCTLR %08x", ((K % 3) == 0) ? "    " : "  |  ", mSt.S5Cb[K][0] & 0xFF,
        (mSt.S5Cb[K][0] >> 8) & 0xFF, mSt.S5Cb[K][1], mSt.S5Cb[K][2]
        );
      if ((K % 3) == 2) {
        Print (L"\n");
      }
    }

    if ((K % 3) != 0) {
      Print (L"\n");
    }

    for (K = 0; (K < ARRAY_SIZE (mSt.S5Diff)) && (mSt.S5Diff[K][0] != 0); K++) {
      Print (L"    CHANGED by S11: SMR[%d] now 0x%08x S2CR 0x%08x\n", mSt.S5Diff[K][0] & 0xFF, mSt.S5Diff[K][1], mSt.S5Diff[K][2]);
    }
  }

#if PIPA_PCIE_SMMU_BYPASS >= 6
  V = mSt.S6Disp[S6D_INDEX];
  if (V != 0) {
    Print (
      L"    S11 DISPLAY SMR[%d] 0x%08x (%d valid SMR covers SID 0x0820) -> %a cb %d (S2CR %08x)\n", V & 0xFF, mSt.S6Disp[S6D_SMR],
      (V >> 8) & 0xFF, Typ[(mSt.S6Disp[S6D_S2CR] & S2CR_TYPE_MASK) >> S2CR_TYPE_SHIFT], mSt.S6Disp[S6D_S2CR] & S2CR_CBNDX_MASK, mSt.S6Disp[S6D_S2CR]
      );
  } else {
    Print (L"    S11 DISPLAY: no valid SMR covers SID 0x0820\n");
  }

  if ((mSt.S6Info & S6_CB_READ) != 0) {
    Print (
      L"    S11 DISPLAY CB (read only): SCTLR %08x (M %d CFCFG %d) CBAR %08x (TYPE %d) CBA2R %08x (VA64 %d) FSR %08x TCR %08x TTBR0 %08x%08x\n",
      mSt.S6Disp[S6D_SCTLR], mSt.S6Disp[S6D_SCTLR] & CB_SCTLR_M, ((mSt.S6Info & S6_CFCFG) != 0) ? 1 : 0, mSt.S6Disp[S6D_CBAR],
      (mSt.S6Disp[S6D_CBAR] & CBAR_TYPE_MASK) >> CBAR_TYPE_SHIFT, mSt.S6Disp[S6D_CBA2R], mSt.S6Disp[S6D_CBA2R] & CBA2R_VA64, mSt.S6Disp[S6D_FSR],
      mSt.S6Disp[S6D_TCR], mSt.S6Disp[S6D_TTBR0 + 1], mSt.S6Disp[S6D_TTBR0]
      );
    Print (
      L"    S11 DISPLAY CB after S11: SCTLR %08x CBAR %08x CBA2R %08x FSR %08x%a\n", mSt.S6After[0], mSt.S6After[1], mSt.S6After[2], mSt.S6After[3],
      ((mSt.S6Info & S6_CB_CHANGED) != 0) ? " CHANGED" : " (same setup)"
      );
    if ((mSt.S6Info & S6_FSR_FAULT) != 0) {
      Print (L"    S11 !! FSR of the display bank already holds a fault\n");
    }
  }

  for (K = 0; K < 2; K++) {
    C = mSt.S6Cover[K];
    if (C[S6C_INDEX] != 0) {
      Print (
        L"    S11 SID 0x%04x already matched: SMR[%d] 0x%08x (%d valid) S2CR 0x%08x SCTLR 0x%08x CBA2R 0x%08x: %a\n", mSid5[K], C[S6C_INDEX] & 0xFF,
        C[S6C_SMR], (C[S6C_INDEX] >> 8) & 0xFF, C[S6C_S2CR], C[S6C_SCTLR], C[S6C_CBA2R],
        ((C[S6C_INDEX] & BIT30) != 0) ? "not translated, kept" : "NOT USABLE"
        );
    }

    M = mSt.S5Sme[K];
    if ((M[S5M_INDEX] & BIT29) != 0) {
      Print (
        L"    S11 SID 0x%04x idx %d: S2CR 0x%08x -> 0x%08x, SMR 0x%08x -> 0x%08x%a, S2CR final 0x%08x\n", mSid5[K], M[S5M_INDEX] & 0xFF,
        M[S5M_S2_OLD], M[S5M_S2_MID], M[S5M_SMR_OLD], M[S5M_SMR_NEW], ((M[S5M_INDEX] & BIT30) != 0) ? "" : " (not written)", M[S5M_S2_NEW]
        );
    }
  }

  if ((mSt.S6Info & S6_VA32) != 0) {
    Print (L"    S11 !! FLAG VA32: CBA2R.VA64=0, DMA above 4 GiB faults in this bank; pipasmmu gives no marker (0x2F) -> use a NEW bank (r9)\n");
  }

  if ((mSt.S6Info & S6_COVERED) != 0) {
    Print (L"    S11 RESULT: ALREADY-COVERED (" PIPA_PCIE_REV L"): both SIDs are routed without translation, nothing written\n");
  } else if ((mSt.Flags & FL_SMMU_CREATED) != 0) {
    Print (
      L"    S11 RESULT: CREATED-DISPCB (" PIPA_PCIE_REV L"): SIDs 0x1C00/0x1C01 -> display CB[%d], %a%a\n", mSt.S6Disp[S6D_S2CR] & S2CR_CBNDX_MASK,
      ((mSt.S6Info & S6_VA32) == 0) ? "VA64=1 OK" : "VA64=0 NOT FIT FOR WI-FI", (mSt.Cb4Diff != 0) ? ", S2CR with extra bits" : ""
      );
  } else if ((mSt.Flags & FL_SMMU_ROLLBACK) != 0) {
    K = (mSt.S5Fail >> 8) & 1;
    M = mSt.S5Sme[K];
    Print (
      L"    S11 RESULT: %a, idx %d SID 0x%04x -> ROLLED BACK%a\n",
      ((mSt.Flags & FL_SMMU_SMR_IGNORED) != 0) ? "SMR IGNORED" : Stage[mSt.S5Fail & 7], M[S5M_INDEX] & 0xFF, mSid5[K],
      ((mSt.S5Fail & S5F_NOTRESTORED) != 0) ? " INCOMPLETE" : ""
      );
    for (K = 0; K < 2; K++) {
      M = mSt.S5Sme[K];
      if ((M[S5M_INDEX] & BIT29) != 0) {
        Print (
          L"    S11 after rollback SMR[%d] 0x%08x (old 0x%08x)  S2CR 0x%08x (old 0x%08x)\n", M[S5M_INDEX] & 0xFF, M[S5M_SMR_BACK],
          M[S5M_SMR_OLD], M[S5M_S2_BACK], M[S5M_S2_OLD]
          );
      }
    }
  } else {
    Print (L"    S11 RESULT: nothing written (%a); free SMRs skipped (S2CR not FAULT): %d\n", ResName (mSt.Result2[1]), mSt.S5Info & 0xFF);
  }

#else
  for (K = 0; K < 2; K++) {
    V = mSt.S5Diag[K][0];
    if ((V & (S5D_WRITTEN | S5D_WASVALID)) != 0) {
      Print (
        L"    S11 DIAG SMR[%d] VALID=0 test 0x%08x: old 0x%08x, read 0x%08x = %a, back 0x%08x%a (S2CR 0x%08x)\n", V & 0xFF, SMR5_DIAG,
        mSt.S5Diag[K][1], mSt.S5Diag[K][2],
        ((V & S5D_WASVALID) != 0) ? "SKIPPED (valid)" : (((V & S5D_TOOK) != 0) ? "ACCEPTED" :
                                                         ((mSt.S5Diag[K][2] == mSt.S5Diag[K][1]) ? "IGNORED" : "CHANGED DIFFERENTLY")),
        mSt.S5Diag[K][3], ((V & S5D_STUCK) != 0) ? " NOT RESTORED" : "", mSt.S5Diag[K][4]
        );
    }
  }

  if ((mSt.Flags & FL_SMMU_CB_WRITTEN) == 0) {
    Print (
      L"    S11 RESULT: no mapping written (%a)%a%a; skipped: %d free SMRs (S2CR not FAULT), %d CBs (stale FSR 0x%08x)\n",
      ResName (mSt.Result2[1]), (mSt.S5Fail != 0) ? ": " : "", Stage[mSt.S5Fail & 7], mSt.S5Info & 0xFF, mSt.Cb4Info & 0xFF, mSt.Cb4Fsr
      );
    return;
  }

  V = mSt.SmmuS2cr[0] & 0xFF;
  Print (
    L"    S11 CB[%d] SCTLR 0x%08x -> 0x%08x (want 0x%08x)  CBAR 0x%08x -> 0x%08x (want 0x%08x)\n", V, mSt.SmmuS2cr[1],
    mSt.SmmuS2crAfter[1], CB4_SCTLR, mSt.SmmuS2cr[2], mSt.SmmuS2crAfter[2], CB4_CBAR
    );
  Print (
    L"    S11 CB[%d] CBA2R 0x%08x -> 0x%08x (want 1)  TCR2 0x%08x FSR 0x%08x  readback diff mask 0x%03x\n", V, mSt.Cb4Old[0], mSt.Cb4Cba2r,
    mSt.Cb4Tcr2, mSt.Cb4Fsr, mSt.Cb4Diff
    );
  for (K = 0; K < 2; K++) {
    M = mSt.S5Sme[K];
    if ((M[S5M_INDEX] & BIT30) != 0) {
      Print (
        L"    S11 SID 0x%04x SMR[%d] 0x%08x -> 0x%08x (want 0x%08x)  S2CR 0x%08x, SMR valid 0x%08x, TRANS 0x%08x%a (want 0x%08x)\n", mSid5[K],
        M[S5M_INDEX] & 0xFF, M[S5M_SMR_OLD], M[S5M_SMR_NEW], SMR5_NEW (mSid5[K]), M[S5M_S2_OLD], M[S5M_S2_MID], M[S5M_S2_NEW],
        ((M[S5M_INDEX] & BIT29) != 0) ? "" : " not written", V
        );
    }
  }

  if ((mSt.Flags & FL_SMMU_CREATED) != 0) {
    Print (
      L"    S11 RESULT: CREATED-CB (r9): SMR[%d] SID 0x1C01 + SMR[%d] SID 0x1C00 -> CB[%d], %a, mask 0x%03x%a\n", mSt.S5Sme[0][S5M_INDEX] & 0xFF,
      mSt.S5Sme[1][S5M_INDEX] & 0xFF, V, (mSt.Cb4Diff != 0) ? "readback WITH DIFFERENCES" : "readback identical", mSt.Cb4Diff,
      (((mSt.SmmuS2crAfter[2] & CBAR_TYPE_MASK) >> CBAR_TYPE_SHIFT) == CBAR_TYPE_S1_TRANS_S2_TRANS) ? ", CBAR TYPE 3 (nested by hyp)" : ""
      );
    return;
  }

  K = (mSt.S5Fail >> 8) & 1;
  M = mSt.S5Sme[K];
  if ((mSt.S5Fail & 0xFF) == S5F_CB) {
    Print (L"    S11 RESULT: CB[%d] REJECTED (diff mask 0x%03x), SMR/S2CR never written -> ", V, mSt.Cb4Diff);
  } else if (((mSt.S5Fail & 0xFF) == S5F_SMR) && ((mSt.Flags & FL_SMMU_SMR_IGNORED) != 0)) {
    Print (L"    S11 RESULT: SMR IGNORED idx %d (SID 0x%04x, readback 0x%08x = old) -> ", M[S5M_INDEX] & 0xFF, mSid5[K], M[S5M_SMR_NEW]);
  } else {
    Print (L"    S11 RESULT: %a, idx %d SID 0x%04x -> ", Stage[mSt.S5Fail & 7], M[S5M_INDEX] & 0xFF, mSid5[K]);
  }

  Print (
    L"ROLLED BACK%a%a\n", ((mSt.S5Fail & S5F_NOTRESTORED) != 0) ? " INCOMPLETE" : "",
    ((mSt.S5Info & S5_CB_KEPT) != 0) ? " (CB left in its M=0 state: a valid SMR still uses it)" : ""
    );
  for (K = 0; K < 2; K++) {
    M = mSt.S5Sme[K];
    if ((M[S5M_INDEX] & BIT30) != 0) {
      Print (
        L"    S11 after rollback SMR[%d] 0x%08x (old 0x%08x)  S2CR 0x%08x (old 0x%08x)\n", M[S5M_INDEX] & 0xFF, M[S5M_SMR_BACK],
        M[S5M_SMR_OLD], M[S5M_S2_BACK], M[S5M_S2_OLD]
        );
    }
  }

  Print (
    L"    S11 after rollback CB[%d] CBAR 0x%08x (old 0x%08x) SCTLR 0x%08x (old 0x%08x) CBA2R 0x%08x (old 0x%08x) not-restored mask 0x%02x\n", V,
    mSt.SmmuMatch[1], mSt.SmmuS2cr[2], mSt.SmmuMatch[2], mSt.SmmuS2cr[1], mSt.Cb4Cba2rBack, mSt.Cb4Old[0], mSt.Cb4DiffBack
    );
#endif
#elif PIPA_PCIE_SMMU_BYPASS == 4
  UINT32  I;
  UINT32  Cb;

  I  = mSt.SmmuMatch[3] & 0xFF;
  Cb = mSt.SmmuS2cr[0] & 0xFF;
  if ((mSt.Flags & FL_SMMU_CB_WRITTEN) == 0) {
    Print (
      L"    S11 RESULT: nothing written (%a); CBs skipped for a stale FSR %d (last FSR 0x%08x)\n",
      ResName (mSt.Result2[1]), mSt.Cb4Info & 0xFF, mSt.Cb4Fsr
      );
    return;
  }

  Print (
    L"    S11 CB[%d]: SCTLR 0x%08x -> 0x%08x (want 0x%02x), CBAR 0x%08x -> 0x%08x (want 0x%08x), CBA2R 0x%08x -> 0x%08x (want 1), TCR2 0x%08x FSR 0x%08x diff 0x%02x\n",
    Cb, mSt.SmmuS2cr[1], mSt.SmmuS2crAfter[1], CB4_SCTLR, mSt.SmmuS2cr[2], mSt.SmmuS2crAfter[2], CB4_CBAR, mSt.Cb4Old[0],
    mSt.Cb4Cba2r, mSt.Cb4Tcr2, mSt.Cb4Fsr, mSt.Cb4Diff
    );
  Print (
    L"    S11 CB[%d] old: TCR 0x%08x TTBR0 0x%08x%08x TTBR1 0x%08x%08x MAIR 0x%08x 0x%08x\n",
    Cb, mSt.Cb4Old[1], mSt.Cb4Old[3], mSt.Cb4Old[2], mSt.Cb4Old[5], mSt.Cb4Old[4], mSt.Cb4Old[6], mSt.Cb4Old[7]
    );
  if ((mSt.Flags & FL_SMMU_CREATED) != 0) {
    Print (
      L"    S11 RESULT: CREATED-CB (r8 direct): S2CR[%d] 0x%08x (TRANS cb %d), before SMR 0x%08x, S2CR written again after SMR: %d\n",
      I, mSt.SmmuS2crAfter[0], Cb, mSt.Cb4S2crPre, ((mSt.Cb4Info & CB4_S2CR_AGAIN) != 0) ? 1 : 0
      );
    return;
  }

  if ((mSt.Cb4Info & CB4_S2CR_WRITTEN) == 0) {
    Print (L"    S11 RESULT: CB registers did not take (line above); S2CR and SMR never written -> ROLLED BACK\n");
  } else if ((mSt.Cb4Info & CB4_SMR_WRITTEN) == 0) {
    Print (
      L"    S11 RESULT: S2CR did not take before the SMR (0x%08x, want 0x%08x); SMR never written -> ROLLED BACK\n",
      mSt.Cb4S2crPre, Cb
      );
  } else if (mSt.SmmuSmr[3] != SMMU_NEW_SMR) {
    Print (
      L"    S11 RESULT: SMR %a (readback 0x%08x, want 0x%08x) -> ROLLED BACK\n",
      ((mSt.Flags & FL_SMMU_SMR_IGNORED) != 0) ? "write IGNORED by hyp" : "changed differently", mSt.SmmuSmr[3], SMMU_NEW_SMR
      );
  } else {
    Print (L"    S11 RESULT: S2CR REJECTED with the SMR valid (0x%08x, want 0x%08x) -> ROLLED BACK\n", mSt.SmmuS2crAfter[0], Cb);
  }

  Print (
    L"    S11 after rollback: SMR[%d] 0x%08x (old 0x%08x), S2CR 0x%08x (old 0x%08x), CB[%d] CBAR 0x%08x (old 0x%08x), SCTLR 0x%08x (old 0x%08x), CBA2R 0x%08x (old 0x%08x), not restored mask 0x%02x\n",
    I, mSt.SmmuSmr[1], mSt.SmmuSmr[2], mSt.SmmuSmr[0], mSt.SmmuS2cr[3], Cb, mSt.SmmuMatch[1], mSt.SmmuS2cr[2],
    mSt.SmmuMatch[2], mSt.SmmuS2cr[1], mSt.Cb4Cba2rBack, mSt.Cb4Old[0], mSt.Cb4DiffBack
    );
#else
  UINT32  I;
  UINT32  T;
  UINT32  Cb;

  I  = mSt.SmmuMatch[3] & 0xFF;
  T  = (mSt.SmmuS2crAfter[3] & S2CR_TYPE_MASK) >> S2CR_TYPE_SHIFT;
  Cb = mSt.SmmuS2cr[0] & 0xFF;
  if ((mSt.Flags & FL_SMMU_VIA_CB) != 0) {
    Print (
      L"    S11 RESULT: CREATED-CB: hyp turned S2CR BYPASS into FAULT (0x%08x); bypass emulated by CB[%d]: SCTLR 0x%08x -> 0x%08x (M=0), CBAR 0x%08x -> 0x%08x, S2CR[%d] 0x%08x (TRANS cb %d)\n",
      mSt.SmmuS2crAfter[3], Cb, mSt.SmmuS2cr[1], mSt.SmmuS2crAfter[1], mSt.SmmuS2cr[2], mSt.SmmuS2crAfter[2], I,
      mSt.SmmuS2crAfter[0], Cb
      );
    return;
  }

  if ((mSt.Flags & FL_SMMU_CREATED) != 0) {
    Print (L"    S11 RESULT: CREATED: SMR[%d] 0x%08x, S2CR BYPASS kept (0x%08x)\n", I, mSt.SmmuSmr[3], mSt.SmmuS2crAfter[3]);
    return;
  }

  if ((mSt.Flags & FL_SMMU_ROLLBACK) == 0) {
    Print (L"    S11 RESULT: nothing written (%a)\n", ResName (mSt.Result2[1]));
    return;
  }

  if ((mSt.Flags & FL_SMMU_SMR_IGNORED) != 0) {
    Print (L"    S11 RESULT: SMR write IGNORED by hyp (readback 0x%08x = old) -> ROLLED BACK\n", mSt.SmmuSmr[3]);
  } else if (mSt.SmmuSmr[3] != SMMU_NEW_SMR) {
    Print (L"    S11 RESULT: SMR changed differently (readback 0x%08x, want 0x%08x) -> ROLLED BACK\n", mSt.SmmuSmr[3], SMMU_NEW_SMR);
  } else if (T != S2CR_TYPE_FAULT) {
    Print (L"    S11 RESULT: QUIRK: S2CR changed differently (0x%08x, TYPE %d, neither BYPASS nor FAULT) -> ROLLED BACK\n", mSt.SmmuS2crAfter[3], T);
  } else if (PIPA_PCIE_SMMU_BYPASS != 3) {
    Print (L"    S11 RESULT: QUIRK: S2CR BYPASS read back as FAULT (0x%08x); no CB fallback in this build -> ROLLED BACK\n", mSt.SmmuS2crAfter[3]);
  } else if (mSt.Result2[1] == R_SMMU_NOCB) {
    Print (L"    S11 RESULT: QUIRK: S2CR BYPASS read back as FAULT (0x%08x); NO FREE context bank -> ROLLED BACK\n", mSt.SmmuS2crAfter[3]);
  } else {
    Print (
      L"    S11 RESULT: QUIRK + CB fallback REJECTED: CB[%d] SCTLR 0x%08x -> 0x%08x, CBAR 0x%08x -> 0x%08x, S2CR 0x%08x (want 0x%08x) -> ROLLED BACK\n",
      Cb, mSt.SmmuS2cr[1], mSt.SmmuS2crAfter[1], mSt.SmmuS2cr[2], mSt.SmmuS2crAfter[2], mSt.SmmuS2crAfter[0], Cb
      );
  }

  Print (
    L"    S11 after rollback: SMR[%d] 0x%08x (want 0x%08x = old), S2CR 0x%08x (old 0x%08x)\n",
    I, mSt.SmmuSmr[1], mSt.SmmuSmr[2], mSt.SmmuSmr[0], mSt.SmmuS2cr[3]
    );
  if ((mSt.Flags & FL_SMMU_CB_WRITTEN) != 0) {
    Print (
      L"    S11 after rollback: CB[%d] CBAR 0x%08x (old 0x%08x), SCTLR 0x%08x (old 0x%08x)\n",
      Cb, mSt.SmmuMatch[1], mSt.SmmuS2cr[2], mSt.SmmuMatch[2], mSt.SmmuS2cr[1]
      );
  }
#endif
}

// r6: the D3f lines (status fields only).
STATIC
VOID
ConD3f (
  VOID
  )
{
  UINT8  R;
  UINT8  Hdr;

  R   = (UINT8)(mSt.RunCounter & 0xFF);
  Hdr = (UINT8)(mSt.RunCounter >> 8);
  if ((mSt.Flags & FL_D3F_SSDT_OK) != 0) {
    Print (
      L"    D3f: SSDT PIPAPCI0 installed (key 0x%x, XSDT[%d], %d bytes, readback identical, ACPI %a)\n",
      mSt.Probe[1], (mSt.EpIdAfterBlk >> 16) & 0x3FFF, mSt.EpIdAfterBlk & 0xFFFF, D3F_SSDT_NAME
      );
  }

  if ((mSt.Flags & FL_D3F_OEMID_OK) != 0) {
    Print (
      L"    D3f: FADT OemId %a NXPMX6, checksum ok (0x%02x -> 0x%02x)\n",
      (((mSt.RunCounter >> 16) & 0xFF) == (mSt.RunCounter >> 24)) ? "was already" : "QCOM ->",
      (mSt.RunCounter >> 16) & 0xFF, mSt.RunCounter >> 24
      );
  }

  if ((mSt.EpIdAfterBlk & BIT30) != 0) {
    Print (L"    D3f: SSDT PIPAPCI0 (key 0x%x) UNINSTALLED again (rollback)\n", mSt.Probe[1]);
  }

  switch (R) {
    case R_OK:
      Print (L"    D3f RESULT: OK (RP header type 0x%02x)\n", Hdr);
      break;
    case R_SKIPPED:
      Print (L"    D3f SKIPPED: S9 not OK (S9 result 0x%02x) - no SSDT, FADT untouched\n", mSt.Result[9]);
      break;
    case R_D3F_EPMF:
      Print (L"    D3f SKIPPED: EP 01:00.0 is multi-function (cfg 0x0C = 0x%08x, header type 0x%02x) - no SSDT, FADT untouched\n", mSt.Ep[2], (mSt.Ep[2] >> 16) & 0xFF);
      break;
    case R_D3F_EXISTS:
      Print (
        L"    D3f: SSDT PIPAPCI0 was ALREADY in the XSDT (XSDT[%d], %d bytes) - not installed twice; FADT %a\n",
        (mSt.EpIdAfterBlk >> 16) & 0x3FFF, mSt.EpIdAfterBlk & 0xFFFF, ((mSt.Flags & FL_D3F_OEMID_OK) != 0) ? "NXPMX6" : "NOT patched"
        );
      break;
    case R_D3F_HDR:
      Print (L"    D3f SKIPPED: RP header type 0x%02x (want 0x01: bit7 multi-function must be 0) - no SSDT, FADT untouched\n", Hdr);
      break;
    case R_D3F_LINK:
      Print (L"    D3f SKIPPED: PARF_LTSSM 0x%08x (want 0x111 enabled+L0) - no SSDT, FADT untouched\n", mSt.EpIdAfterBlk);
      break;
    case R_D3F_INSTALL:
      Print (L"    D3f FAILED: InstallAcpiTable error 0x%02x - no SSDT, FADT untouched\n", mSt.Probe[1] & 0xFF);
      break;
    case R_D3F_RDBACK:
      Print (L"    D3f FAILED: SSDT readback (key 0x%x, found 0x%08x) - SSDT removed, FADT untouched\n", mSt.Probe[1], mSt.EpIdAfterBlk);
      break;
    case R_D3F_OEMID:
      Print (L"    D3f SKIPPED: FADT OemId unexpected (first 4 bytes 0x%08x) - no SSDT, FADT untouched\n", mSt.RpIdAfterBlk);
      break;
    case R_D3F_NOFADT:
      Print (L"    D3f SKIPPED: no FACP in the XSDT or its checksum is bad - no SSDT, FADT untouched\n");
      break;
    case R_D3F_FADTSUM:
      Print (
        L"    D3f FAILED: FADT readback OemId 0x%08x checksum 0x%02x -> 0x%02x - old header restored, SSDT removed\n",
        mSt.RpIdAfterBlk, (mSt.RunCounter >> 16) & 0xFF, mSt.RunCounter >> 24
        );
      break;
    default:
      Print (L"    D3f RESULT: %a (0x%02x)\n", ResName (R), R);
      break;
  }
}

// Key registers of step S (status fields only; no hardware access here).
#if PIPA_PCIE_SMMU_BYPASS >= 7
STATIC
VOID
ConBdfSid (
  VOID
  )
{
  UINT32  K;

  Print (
#if PIPA_PCIE_BDF_WRITE != 0
    L"    S9b BDF->SID as found, before any write: %a (0x%02x) LTSSM %08x CFG %08x [0x00] %08x [0x15] %08x not zero: %d of 256\n",
#else
    L"    S9b BDF->SID (read only, nothing written): %a (0x%02x) LTSSM %08x CFG %08x [0x00] %08x [0x15] %08x not zero: %d of 256\n",
#endif
    ResName ((UINT8)mSt.S7Info), mSt.S7Info & 0xFF, mSt.S7Ltssm, mSt.S7Cfg, mSt.S7Entry[0], mSt.S7Entry[1], mSt.S7Count
    );
  if ((mSt.S7Info & S7_DONE) == 0) {
    Print (L"    S9b RESULT: NOT READ\n");
    return;
  }

  for (K = 0; (K < ARRAY_SIZE (mSt.S7NonZero)) && (mSt.S7NonZero[K][0] != 0); K++) {
    Print (L"%a[0x%02x] %08x", ((K % 4) == 0) ? "    " : "  |  ", mSt.S7NonZero[K][0] & 0xFF, mSt.S7NonZero[K][1]);
    if ((K % 4) == 3) {
      Print (L"\n");
    }
  }

  if ((K % 4) != 0) {
    Print (L"\n");
  }

  if (mSt.S7Count > K) {
    Print (L"    ... and %d more entries that are not zero\n", mSt.S7Count - K);
  }

  Print (
#if PIPA_PCIE_BDF_WRITE != 0
    L"    S9b FOUND: %a (want CFG bit0 = 0, [0x15] = %08x, the rest 0)\n",
#else
    L"    S9b RESULT: %a (want CFG bit0 = 0, [0x15] = %08x, the rest 0)\n",
#endif
    ((mSt.S7Info & S7_BDF_OK) != 0) ? "BDF_OK" :
    (((mSt.S7Info & S7_BDF_ZERO) != 0) ? "BDF_ZERO (ambiguous)" :
     (((mSt.S7Info & S7_BDF_BYPASS) != 0) ? "BDF_OTHER, CFG BYPASS bit set" : "BDF_OTHER")),
    BDF_TO_SID_EP
    );
}

#endif
#if PIPA_PCIE_BDF_WRITE != 0
// The outcome of S9b in three lines, from the record only: after the write, and again next to every last screen (S11 scrolls it away).
STATIC
VOID
ConBdfWrite (
  VOID
  )
{
  UINTN  K;

  if (!ConOk ()) {
    return;
  }

  Print (
    L"    S9b WRITE RESULT: %a (0x%02x), %a%d writes, rollback %a (%d entries not back; 257 = no clocks)\n    S9b",
    (((mSt.BwInfo & 0xFF) == R_OK) && ((mSt.BwInfo & BW_BACK2_BAD) == 0)) ? "BDF_OK" : (((mSt.BwInfo & BW_BACK2_BAD) != 0) ? "READBACK 2 FAILED" : ResName ((UINT8)mSt.BwInfo)),
    mSt.BwInfo & 0xFF, ((mSt.BwInfo & BW_ALREADY) != 0) ? "already as wanted, " : "", mSt.BwWrites,
    ((mSt.BwInfo & BW_ROLLED) == 0) ? "none" : (((mSt.BwNotRestored == 0) && ((mSt.BwInfo & BW_BLOCKED) == 0)) ? "RESTORED" : "INCOMPLETE"), mSt.BwNotRestored
    );
  for (K = 0; K < 2; K++) {
    if (mSt.BwDiff[K] == BW_NOT_READ) {
      Print (L"%a readback %d not made", (K == 0) ? "" : ";", K + 1);
    } else {
      Print (
        L"%a readback %d %a, %d mismatches (first 0x%02x), CFG %08x", (K == 0) ? "" : ";", K + 1, ((mSt.BwInfo & ((K == 0) ? BW_BACK1_OK : BW_BACK2_OK)) != 0) ? "OK" : "FAILED",
        mSt.BwDiff[K] & 0xFFFF, (mSt.BwDiff[K] >> 16) & 0xFF, mSt.BwCfg[K]
        );
    }
  }

  Print (
    L"\n    S9b [0x00] %08x -> %08x -> %08x, [0x15] %08x -> %08x -> %08x (found, readback 1, readback 2; ffffffff = not read)\n",
    mSt.BwOld[0], mSt.BwNew[0], mSt.BwAfter[0], mSt.BwOld[1], mSt.BwNew[1], mSt.BwAfter[1]
    );
  Print (
    L"    S9b last clock and link check %a: GDSCR %08x BCR %08x VOTE %08x CFG_AHB %08x AUX %08x SLV_AXI %08x MSTR_AXI %08x (HW_CTL = bit 1) LTSSM %08x EP cmd %08x\n",
    ResName ((UINT8)mSt.BwGate), mSt.BwGcc[0], mSt.BwGcc[1], mSt.BwGcc[2], mSt.BwGcc[3], mSt.BwGcc[4], mSt.BwGcc[5], mSt.BwGcc[6], mSt.BwLtssm, mSt.BwEpCmd
    );
}

// As the stop after Incomplete8(): no register access, no return to BDS.
STATIC
VOID
BdfStop (
  VOID
  )
{
  mSt.SwInfo    |= SW_STOPPED | SW_NO_PCI0;
  mSt.Flags     |= FL_D3F_SKIPPED;
  mSt.RunCounter = R_SKIPPED;
  Publish ();
  ConBdfWrite ();
  if (ConOk ()) {
    Print (L"STOPPED: the BDF->SID table is not in a known state, Windows is NOT started. Photograph the screen, then hold POWER to switch off.\n");
  }

  gBS->SetWatchdogTimer (0, 0, 0, NULL);
  for ( ; ;) {
    gBS->Stall (1000 * 1000);
  }
}

#endif

STATIC
VOID
ConStepRegs (
  IN UINTN  S
  )
{
  UINTN  K;

  switch (S) {
    case 0:
      Print (
        L"    GCD type GCC/ctl/space/TLMM %d/%d/%d/%d act %d/%d/%d/%d; GDSCR 0x%08x; PERST io 0x%08x WLAN_EN io 0x%08x\n",
        mSt.GcdBefore[0], mSt.GcdBefore[1], mSt.GcdBefore[2], mSt.GcdBefore[3],
        mSt.GcdAction[0], mSt.GcdAction[1], mSt.GcdAction[2], mSt.GcdAction[3],
        mSt.Pre[0], mSt.Pre[26], mSt.Pre[24]
        );
      break;
    case 1:
      Print (
        L"    RPMh cmds %d issue 0x%lx req %d churn 0x%lx; cmd-db ldoa5 0x%x ldoa9 0x%x smpc8 0x%x\n",
        mSt.NumCmds, mSt.StIssue, mSt.ReqId, mSt.StChurn, mSt.CmdDb[0], mSt.CmdDb[1], mSt.CmdDb[5]
        );
      break;
    case 3:
      Print (
        L"    GDSC poll %d us, stuck mask 0x%x; GDSCR 0x%08x pipe 0x%08x aux 0x%08x\n",
        mSt.GdscPollUs, mSt.ClkStuckMask, mSt.Clk[0], mSt.Clk[12], mSt.Clk[11]
        );
      break;
    case 4:
      Print (
        L"    PARF SYS_CTRL 0x%08x AXI_HALT 0x%08x LTSSM 0x%08x DEVTYPE 0x%08x\n",
        mSt.Parf[0], mSt.Parf[4], mSt.Parf[5], mSt.Parf[9]
        );
      break;
    case 5:
      Print (
        L"    PHY PCS_STATUS1 0x%08x (bit6=0 ok) poll %d us PWRDN 0x%08x START 0x%08x\n",
        mSt.PhyStatus1, mSt.PhyPollUs, mSt.PhyPwrDn, mSt.PhyStart
        );
      break;
    case 7:
      Print (
        L"    WLAN_EN->PERST# %d ms (>=160) PERST# %d ms; RP ID 0x%08x class 0x%08x DWC 0x%08x/0x%08x LNKCAP 0x%08x\n",
        mSt.WlanPerstMs, mSt.PerstMs, mSt.RpId, mSt.RpClassRev, mSt.DwcVersion, mSt.DwcVersionType, mSt.LnkCap
        );
      break;
    case 8:
      Print (
        L"    link %d ms LNKCTL/STA 0x%08x LTSSM 0x%02x (0x11=L0) DEBUG1 0x%08x PARF_LTSSM 0x%08x\n",
        mSt.LinkMs, mSt.LnkCtlSta, mSt.Debug0 & 0x3F, mSt.Debug1, mSt.ParfLtssm
        );
      break;
    case 9:
      Print (
        L"    EP ID 0x%08x (want 0x110117cb) class 0x%08x hdr 0x%08x BAR0 0x%08x\n",
        mSt.Ep[0], mSt.Ep[1], mSt.Ep[2], mSt.Ep[3]
        );
      Print (
        L"    iATU0 0x%08x/0x%08x lim 0x%08x; iATU1 0x%08x; blocker SYS_CTRL 0x%08x; MSI_EN 0x%08x\n",
        mSt.AtuCtrl1, mSt.AtuCtrl2, mSt.AtuLimit, mSt.AtuMem[0], mSt.Blk[0], mSt.Msi[2]
        );
      if ((mSt.Flags & FL_EP_CFG) != 0) {       // r6 (blocker SYS_CTRL above is then EP cmd/status)
        Print (
          L"    EP SUBSYS 0x%08x (INF wants 0x010817cb) REV 0x%02x (INF: 00/01) cmd 0x%04x status 0x%04x BAR0 0x%08x\n",
          mSt.Blk[1], mSt.Ep[1] & 0xFF, mSt.Blk[0] & 0xFFFF, mSt.Blk[0] >> 16, mSt.Ep[3]
          );
        Print (
          L"    EP MSI cap @0x%02x MsgCtl 0x%04x (MMC %d = %d vectors, 64-bit %d, per-vector mask %d, enabled %d); MSI-X cap @0x%02x\n",
          mSt.Blk[2] & 0xFF, mSt.Blk[3] >> 16, (mSt.Blk[3] >> 17) & 7, 1U << ((mSt.Blk[3] >> 17) & 7), (mSt.Blk[3] >> 23) & 1,
          (mSt.Blk[3] >> 24) & 1, (mSt.Blk[3] >> 16) & 1, (mSt.Blk[2] >> 16) & 0xFF
          );
      }

      break;
    case 10:
    case 11:
      Print (
        L"    sCR0 0x%08x ID0 0x%08x ID1 0x%08x NUMSMRG %d valid %d prio 0x%02x guard 0x%02x CurrentEL %d\n",
        mSt.SmmuScr0, mSt.SmmuId0, mSt.Probe[0], mSt.SmmuNumSmr & 0xFF, mSt.SmmuNumSmr >> 16, mSt.SmmuPrio, mSt.SmmuGuard,
        mSt.Flags & FL_CUREL_MASK
        );
      for (K = 0; (K < 4) && (mSt.SmmuMatch[K] != 0); K++) {
        Print (
          L"    SMR[%d] 0x%08x S2CR 0x%08x after-S11 0x%08x\n",
          mSt.SmmuMatch[K] & 0xFF, mSt.SmmuSmr[K], mSt.SmmuS2cr[K], mSt.SmmuS2crAfter[K]
          );
      }

#if PIPA_PCIE_SMMU_BYPASS >= 5
      if (S == 11) {
        ConS11Verdict ();                       // r9: always, also for EXISTS / refused
      }

#else
      if ((S == 11) && (mSt.SmmuMatch[3] & BIT30) != 0) {
        Print (
          L"    S11 create: SMR[%d] 0x%08x -> 0x%08x (want 0x%08x)  S2CR 0x%08x -> 0x%08x " S11_WANT_TXT L"%a\n",
          mSt.SmmuMatch[3] & 0xFF, mSt.SmmuSmr[2], mSt.SmmuSmr[3], SMMU_NEW_SMR, mSt.SmmuS2cr[3], mSt.SmmuS2crAfter[3],
          ((mSt.Flags & FL_SMMU_VIA_CB) != 0) ? " CREATED-CB" :
          (((mSt.Flags & FL_SMMU_CREATED) != 0) ? " CREATED" : (((mSt.Flags & FL_SMMU_ROLLBACK) != 0) ? " ROLLED BACK" : ""))
          );
        ConS11Verdict ();
      }

#endif
      break;
    case 12:
      ConD3f ();
      break;
    default:
      break;                                    // S2, S6: nothing beyond the result
  }
}

STATIC
VOID
ConStepEnd (
  IN UINTN   S,
  IN UINT8   R,
  IN UINT32  Us
  )
{
  if (!ConOk ()) {
    return;
  }

  Print (L"[pcie %6d ms] %a: %a (0x%02x) %d us\n", ElapsedUs (mRtbTick) / 1000, mStepName[S], ResName (R), R, Us);
  if (R != R_DISABLED) {
    ConStepRegs (S);
  }
}

STATIC
CHAR16
HexDigit (
  IN UINT8  N
  )
{
  return (CHAR16)((N < 10) ? (L'0' + N) : (L'a' + N - 10));
}

// Raw record as hex, BytesPerLine per row: "0x0000: 50504349..." (decodable with pciestatus.py --hex).
STATIC
VOID
ConHexDump (
  IN UINTN  BytesPerLine
  )
{
  CONST UINT8  *P;
  CHAR16       Line[8 + 2 * 64 + 1];
  UINTN        O;
  UINTN        I;
  UINTN        N;

  P = (CONST UINT8 *)&mSt;
  for (O = 0; O < sizeof (mSt); O += BytesPerLine) {
    Line[0] = HexDigit ((UINT8)((O >> 8) & 0xF));
    Line[1] = HexDigit ((UINT8)((O >> 4) & 0xF));
    Line[2] = HexDigit ((UINT8)(O & 0xF));
    Line[3] = L':';
    Line[4] = L' ';
    N       = 5;
    for (I = 0; (I < BytesPerLine) && (O + I < sizeof (mSt)); I++) {
      Line[N++] = HexDigit ((UINT8)(P[O + I] >> 4));
      Line[N++] = HexDigit ((UINT8)(P[O + I] & 0xF));
    }

    Line[N] = L'\0';
    Print (L"%s\n", Line);
  }
}

#if PIPA_PCIE_SMMU_BYPASS >= 5
#define S5_ONE_PAGE_ROWS  120                   // worst case of the sim (fits the 225x151 console of U1)
#define S5_PAGE_PAUSE_S   60
#endif

// Halt build: full summary on a clean screen.
STATIC
VOID
ConSummary (
  VOID
  )
{
  UINTN  S;
  UINTN  Cols;
  UINTN  Rows;
  UINTN  Bpl;
  UINT8  R;

  if (!ConOk ()) {
    return;
  }

  Cols = 80;
  Rows = 25;
  if ((gST->ConOut->Mode == NULL) ||
      EFI_ERROR (gST->ConOut->QueryMode (gST->ConOut, (UINTN)gST->ConOut->Mode->Mode, &Cols, &Rows)))
  {
    Cols = 80;
    Rows = 25;
  }

  gST->ConOut->SetAttribute (gST->ConOut, EFI_TEXT_ATTR (EFI_WHITE, EFI_BLACK));
  gST->ConOut->ClearScreen (gST->ConOut);
  Print (
    L"PipaPcieDxe " PIPA_PCIE_REV L" HALT  status v%d  build MAX_STEP %d BLOCKER %d SMMU_BYPASS %d PROBE %d L16A %d D3F %d/%d/osc0 %d  console %dx%d\n",
    mSt.Version, PIPA_PCIE_MAX_STEP, PIPA_PCIE_BLOCKER, PIPA_PCIE_SMMU_BYPASS, PIPA_PCIE_PROBE_MIRROR,
    PIPA_PCIE_VOTE_L16A, PIPA_D3F_SSDT, PIPA_D3F_OEMID, PIPA_D3F_OSC0, (UINT32)Cols, (UINT32)Rows
    );
  Print (L"flags 0x%08x  cur 0x%02x  total %d ms\n", mSt.Flags, mSt.CurStep, ElapsedUs (mRtbTick) / 1000);
  for (S = 0; S < NSTEPS; S++) {
    Print (L"  %-24a %-12a (0x%02x) %8d us\n", mStepName[S], ResName (mSt.Result[S]), mSt.Result[S], mSt.StepUs[S]);
  }

  Print (L"  %-24a %-12a (0x%02x)\n", mStepName[10], ResName (mSt.Result2[0]), mSt.Result2[0]);
  Print (L"  %-24a %-12a (0x%02x)\n", mStepName[11], ResName (mSt.Result2[1]), mSt.Result2[1]);
  Print (L"  %-24a %-12a (0x%02x)\n", mStepName[12], ResName ((UINT8)mSt.RunCounter), mSt.RunCounter & 0xFF);
  for (S = 0; S < NSTEPS + 3; S++) {
    R = (S < NSTEPS) ? mSt.Result[S] : ((S < NSTEPS + 2) ? mSt.Result2[S - NSTEPS] : (UINT8)mSt.RunCounter);
    if (((R != R_NOT_RUN) && (R != R_DISABLED) && (R != R_SKIPPED)) || ((S == 12) && (R == R_SKIPPED))) {
      ConStepRegs (S);                          // only steps that actually ran (and the D3f SKIPPED reason)
    }

#if PIPA_PCIE_SMMU_BYPASS >= 7
    if (S == 9) {
      ConBdfSid ();
    }

#endif
  }

#if PIPA_PCIE_SMMU_BYPASS >= 5
  if (Rows < S5_ONE_PAGE_ROWS) {                // r9: small console: second page (S11 again, record), no key needed
    gBS->SetWatchdogTimer (0, 0, 0, NULL);
    Print (L"PAGE 1 of 2 - photograph now; page 2 in %d s\n", S5_PAGE_PAUSE_S);
    gBS->Stall (S5_PAGE_PAUSE_S * 1000 * 1000);
    gST->ConOut->ClearScreen (gST->ConOut);
    Print (L"PAGE 2 of 2  PipaPcieDxe " PIPA_PCIE_REV L" status v%d flags 0x%08x\n", mSt.Version, mSt.Flags);
#if PIPA_PCIE_SMMU_BYPASS >= 7
    ConBdfSid ();
#endif
    ConStepRegs (11);
  }

#endif
  Print (L"final: GDSCR 0x%08x PERST io 0x%08x WLAN_EN io 0x%08x pipe 0x%08x\n", mSt.Fin[0], mSt.Fin[26], mSt.Fin[24], mSt.Fin[12]);
  Bpl = (Cols >= 5 + 2 * 64 + 1) ? 64 : ((Cols >= 5 + 2 * 32 + 1) ? 32 : 16);
  Print (L"raw record %d bytes, %d per line:\n", (UINT32)sizeof (mSt), (UINT32)Bpl);
  ConHexDump (Bpl);
  Print (L"Also in volatile variable PipaPcieStatus {7c3a9e52-1d4b-4f6a-8e21-5b9c0d73a416} (lost on reset).\n");
  Print (L"HALTED by design (PIPA_PCIE_HALT=1): nothing else runs. Photograph the screen, then hold POWER to switch off.\n");
}

// ---------------------------------------------------------------------------------------------
// Driver
// ---------------------------------------------------------------------------------------------

typedef UINT8 (*STEP_FN)(VOID);

STATIC UINT8 StepS9Default (VOID)
{
  // r3: the ECAM blocker is a build flag only (PIPA_PCIE_BLOCKER, default 0 = off).
  return StepS9Cfg ((BOOLEAN)(PIPA_PCIE_BLOCKER != 0));
}

STATIC CONST STEP_FN  mSteps[NSTEPS] = {
  StepS0Map, StepS1Rails, StepS2Gpio, StepS3Clocks, StepS4Parf,
  StepS5Phy, StepS6Wlan,  StepS7Rc,   StepS8Link,   StepS9Default
};

STATIC
VOID
EFIAPI
OnReadyToBoot (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  UINTN    S;
  UINT64   T0;
  BOOLEAN  Failed;
  UINT8    R;

  if (mDone) {
    return;
  }

  mDone       = TRUE;
  mRtbTick    = Ticks ();
  mSt.MaxStep = PIPA_PCIE_MAX_STEP;
  if (PIPA_PCIE_HALT != 0) {
    mSt.Flags |= FL_HALT_BUILD;
  }

  if (PIPA_PCIE_SMMU_BYPASS != 0) {
    mSt.Flags |= FL_SMMU_BUILD;
  }

  if (PIPA_PCIE_SMMU_BYPASS >= 2) {
    mSt.Flags |= FL_SMMU_CREATE_BUILD;
  }

  if (PIPA_PCIE_SMMU_BYPASS >= 3) {
    mSt.Flags |= FL_SMMU_CB_BUILD;
  }

  if (PIPA_D3F_SSDT != 0) {
    mSt.Flags |= FL_D3F_SSDT_BUILD;
  }

  if (PIPA_D3F_OEMID != 0) {
    mSt.Flags |= FL_D3F_OEMID_BUILD;
  }

  mSt.Flags |= CurrentEl () & FL_CUREL_MASK;    // r5: 1 = EL1 (a hypervisor owns EL2), 2 = EL2

  if (ConOk ()) {
    mSt.Flags |= FL_CONOUT;
    Print (
      L"PipaPcieDxe " PIPA_PCIE_REV L": MAX_STEP %d BLOCKER %d SMMU_BYPASS %d PROBE %d L16A %d HALT %d D3F_SSDT %d D3F_OEMID %d OSC0 %d (no file access)\n",
      PIPA_PCIE_MAX_STEP, PIPA_PCIE_BLOCKER, PIPA_PCIE_SMMU_BYPASS, PIPA_PCIE_PROBE_MIRROR, PIPA_PCIE_VOTE_L16A,
      PIPA_PCIE_HALT, PIPA_D3F_SSDT, PIPA_D3F_OEMID, PIPA_D3F_OSC0
      );
  }

  Failed = FALSE;
  for (S = 0; S < NSTEPS; S++) {
    if (S > mSt.MaxStep) {
      mSt.Result[S] = R_DISABLED;
      continue;
    }

    if (Failed) {
      mSt.Result[S] = R_SKIPPED;
      ConStepEnd (S, R_SKIPPED, 0);
      continue;
    }

    mSt.CurStep   = (UINT32)S;
    mSt.Result[S] = R_IN_PROGRESS;
    Publish ();                                 // breadcrumb in the variable (BS|RT, volatile)
    ConStepStart (S);                           // and on screen: if the step hangs, this is the last line
    T0            = Ticks ();
    mSt.Result[S] = mSteps[S]();
    mSt.StepUs[S] = ElapsedUs (T0);
    if (mSt.Result[S] != R_OK) {
      Failed = TRUE;                            // never continue past a failed step
    }

    Publish ();
    ConStepEnd (S, mSt.Result[S], mSt.StepUs[S]);
  }

#if PIPA_PCIE_SMMU_BYPASS >= 7
  mSt.S7Info  = R_IN_PROGRESS;
  mSt.CurStep = 0x9B;
  Publish ();
  if (ConOk ()) {
#if PIPA_PCIE_BDF_WRITE != 0
    Print (L"[pcie %6d ms] S9b BDF->SID table: reading it, then the gates and the write ...\n", ElapsedUs (mRtbTick) / 1000);
#else
    Print (L"[pcie %6d ms] S9b BDF->SID table, read only ...\n", ElapsedUs (mRtbTick) / 1000);
#endif
  }

  R          = StepS9bBdfSid ();
  mSt.S7Info = (mSt.S7Info & ~0xFFU) | R;
  Publish ();
  if (ConOk ()) {
    ConBdfSid ();
  }

#endif
#if PIPA_PCIE_BDF_WRITE != 0
  // r13: the table is written here, before S10/S11/S12, which all need BDF_OK. Refused or fully taken back: Windows boots without PCI0.
  mSt.CurStep = 0x9C;
  mSt.BwInfo  = R_IN_PROGRESS;
  Publish ();
  R          = BdfWrite9b ();
  mSt.BwInfo = (mSt.BwInfo & ~0xFFU) | R;
  Publish ();
  if ((R == R_BDF_NOTREST) || (R == R_BDF_BLOCKED)) {
    BdfStop ();
  }

  ConBdfWrite ();
  if (!BdfOk () && ConOk ()) {
    Print (L"    S9b: the table is not BDF_OK: S10, S11 and S12 are skipped, Windows gets no PCI0\n");
  }

#endif
  // S10 (read only) whenever S0 mapped everything; S11 only in a PIPA_PCIE_SMMU_BYPASS=1 build with a found link.
#if PIPA_PCIE_BDF_WRITE != 0
  if ((mSt.Result[0] == R_OK) && BdfOk ()) {
#else
  if (mSt.Result[0] == R_OK) {
#endif
    mSt.CurStep    = 10;
    mSt.Result2[0] = R_IN_PROGRESS;
    Publish ();
    ConStepStart (10);
    T0             = Ticks ();
    mSt.Result2[0] = StepS10SmmuRead ();
    Publish ();
    ConStepEnd (10, mSt.Result2[0], ElapsedUs (T0));
  } else {
    mSt.Result2[0] = R_DISABLED;
  }

#if PIPA_PCIE_BDF_WRITE != 0
  if ((mSt.Result2[0] == R_OK) && (mSt.Result[9] == R_OK) && BdfOk ()) {
#else
  if ((PIPA_PCIE_SMMU_BYPASS != 0) && (mSt.Result2[0] == R_OK) && (mSt.Result[9] == R_OK)) {
#endif
    mSt.CurStep    = 11;
    mSt.Result2[1] = R_IN_PROGRESS;
    Publish ();
    ConStepStart (11);
    T0             = Ticks ();
#if PIPA_PCIE_SMMU_BYPASS >= 5
    mSt.Result2[1] = StepS11SmmuPair ();
#if PIPA_PCIE_SMMU8_WIN != 0
    if (Incomplete8 ()) {
      mSt.SwInfo    |= SW_STOPPED | SW_NO_PCI0;
      mSt.Flags     |= FL_D3F_SKIPPED;
      mSt.RunCounter = R_SKIPPED;
    }

#endif
#else
    mSt.Result2[1] = (PIPA_PCIE_SMMU_BYPASS >= 2) ? StepS11SmmuCreate () : StepS11SmmuBypass ();
#endif
    Publish ();
    ConStepEnd (11, mSt.Result2[1], ElapsedUs (T0));
#if PIPA_PCIE_SMMU8_WIN != 0
    if ((mSt.SwInfo & SW_STOPPED) != 0) {
#if PIPA_PCIE_BDF_WRITE != 0
      ConBdfWrite ();
#endif
      // As the end of a HALT build: TPL_CALLBACK, so a Stall loop; no register access after the verdict, no return to BDS.
      Print (L"STOPPED: S11 is INCOMPLETE (rollback or access filter), Windows is NOT started. Photograph the screen, then hold POWER to switch off.\n");
      gBS->SetWatchdogTimer (0, 0, 0, NULL);
      for ( ; ;) {
        gBS->Stall (1000 * 1000);
      }
    }

#endif
#if PIPA_PCIE_BDF_WRITE != 0
    if (!BdfReadback (1)) {                     // does the table still hold after S11, whatever S11 said
      mSt.BwInfo |= BW_BACK2_BAD;
      BdfStop ();
    }

    mSt.BwInfo |= BW_BACK2_OK;
    Publish ();
#endif
  } else {
    mSt.Result2[1] = R_DISABLED;
  }

  // S12 (r6) D3f: gate = S9 OK only. S11 is NOT a gate: enumeration of PCI0 is config reads (no DMA), pci.sys
  // enables no bus mastering without a function driver, and _OSC grants no PME (no RP MSI). The S11 verdict is
  // reported on its own; Wi-Fi (qcwlan, DMA + MSI) needs S11 CREATED/CREATED-CB later (W4).
  // r12w: S11 IS a gate: without a clean CREATED of both SIDs no SSDT and no FADT patch, so Windows boots as with the base image (no PCI0,
  // no Wi-Fi driver, no DMA of the endpoint). A function driver would otherwise start DMA through streams whose route is not proven.
#if PIPA_PCIE_SMMU8_WIN != 0
#if PIPA_PCIE_BDF_WRITE != 0
  if (((PIPA_D3F_SSDT != 0) || (PIPA_D3F_OEMID != 0)) && (!RouteOk8 () || !BdfOk () || ((mSt.BwInfo & BW_BACK2_OK) == 0))) {
#else
  if (((PIPA_D3F_SSDT != 0) || (PIPA_D3F_OEMID != 0)) && !RouteOk8 ()) {
#endif
    mSt.RunCounter = R_SKIPPED;
    mSt.Flags     |= FL_D3F_SKIPPED;
    mSt.SwInfo    |= SW_NO_PCI0;
    if (ConOk ()) {
#if PIPA_PCIE_BDF_WRITE != 0
      Print (
        L"    S12 WITHHELD: S9b is not BDF_OK or S11 is not CREATED for both SIDs (S9 0x%02x, S9b 0x%02x, S11 0x%02x): no SSDT, FADT untouched, Windows gets no PCI0\n",
        mSt.Result[9], mSt.BwInfo & 0xFF, mSt.Result2[1]
        );
#else
      Print (L"    S12 WITHHELD: S11 is not CREATED for both SIDs (S9 0x%02x, S11 0x%02x): no SSDT, FADT untouched, Windows gets no PCI0\n", mSt.Result[9], mSt.Result2[1]);
#endif
    }
  } else
#endif
  if ((PIPA_D3F_SSDT != 0) || (PIPA_D3F_OEMID != 0)) {
    if (mSt.Result[9] == R_OK) {
      mSt.CurStep    = 12;
      mSt.RunCounter = R_IN_PROGRESS;
      Publish ();
      ConStepStart (12);
      T0             = Ticks ();
      R              = StepS12D3f ();
      mSt.RunCounter = (mSt.RunCounter & ~0xFFU) | R;
      Publish ();
      ConStepEnd (12, R, ElapsedUs (T0));
    } else {
      mSt.RunCounter = R_SKIPPED;
      mSt.Flags     |= FL_D3F_SKIPPED;
      if (ConOk ()) {
        ConD3f ();
      }
    }
  } else {
    mSt.RunCounter = R_DISABLED;
  }

  Snapshot (mSt.Fin);
  mSt.CurStep = 0xFF;
  if (PIPA_PCIE_HALT == 0) {
    Publish ();
#if PIPA_PCIE_SMMU8_WIN != 0
    // the tail with the S11 fields also on its own, whether or not the firmware took the whole record
    gRT->SetVariable (L"PipaPcieStatus2", &mStatusGuid, STATUS_ATTRIBUTES, sizeof (mSt) - STATUS_HEAD, (UINT8 *)&mSt + STATUS_HEAD);
#if PIPA_PCIE_BDF_WRITE != 0
    ConBdfWrite ();
#endif
    if (ConOk ()) {
      Print (L"[pcie %6d ms] PHOTOGRAPH NOW: the boot goes on in %d s\n", ElapsedUs (mRtbTick) / 1000, SW_PHOTO_S);
      gBS->Stall (SW_PHOTO_S * 1000 * 1000);
    }

#endif
    if (ConOk ()) {
      Print (L"[pcie %6d ms] done, continuing boot\n", ElapsedUs (mRtbTick) / 1000);
    }

    return;
  }

  // Halt build: summary on screen, then stop for good. No ResetSystem, no return to BDS.
  // This runs at TPL_CALLBACK, where WaitForEvent/WaitForKey are not allowed (UEFI 2.x: TPL_APPLICATION
  // only), so the stop is a Stall loop. Timer interrupts keep running; the UEFI watchdog is disabled
  // first so that nothing resets the board behind the maintainer's back. The maintainer holds POWER to switch off.
  mSt.Flags |= FL_HALT_DONE;
  Publish ();
  ConSummary ();
  gBS->SetWatchdogTimer (0, 0, 0, NULL);
  for ( ; ;) {
    gBS->Stall (1000 * 1000);
  }
}

EFI_STATUS
EFIAPI
PipaPcieDxeEntry (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  ZeroMem (&mSt, sizeof (mSt));
  mSt.Magic        = SIGNATURE_32 ('P', 'P', 'C', 'I');
  mSt.Version      = PIPA_PCIE_STATUS_V;        // r7: layout = v6; S12 0x29 EP multi-function, 0x28 EXISTS patches FADT; r8 (mode 4): 832 B
  mSt.Size         = (UINT16)sizeof (mSt);
  mSt.BuildMaxStep = PIPA_PCIE_MAX_STEP;
  mSt.MaxStep      = PIPA_PCIE_MAX_STEP;
  mSt.CurStep      = 0xFE;                      // entry, before ReadyToBoot
#if PIPA_PCIE_SMMU_BYPASS >= 5
  Publish ();
#else
  gRT->SetVariable (mStatusName, &mStatusGuid, STATUS_ATTRIBUTES, sizeof (mSt), &mSt);
#endif
  return EfiCreateEventReadyToBootEx (TPL_CALLBACK, OnReadyToBoot, NULL, &mRtbEvent);
}
