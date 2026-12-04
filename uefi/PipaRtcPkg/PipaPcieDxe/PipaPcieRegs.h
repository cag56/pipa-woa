/** @file
  SM8250 PCIe0 (QCA6390 on pipa) register map for PipaPcieDxe.
  Every value is taken from Linux v7.1 (torvalds tag v7.1) or the live pipa DT; file:line in comments.
  Copyright (c) 2026 cag56
  SPDX-License-Identifier: MIT
**/

#ifndef PIPA_PCIE_REGS_H_
#define PIPA_PCIE_REGS_H_

//
// MMIO windows (sm8250.dtsi:955 gcc, :2133-2138 pcie0, :2226 phy, :5123-5126 tlmm)
//
#define GCC_BASE                0x00100000UL
#define GCC_SIZE                0x001F0000UL
#define PCIE0_PARF              0x01C00000UL      // "parf" 0x3000
#define PCIE0_MHI               0x01C03000UL      // "mhi"  0x1000
#define PCIE0_PHY               0x01C06000UL      // phy@1c06000 0x1000
#define PCIE0_CTL_SIZE          0x00008000UL      // 0x01C00000..0x01C07FFF (0x01C08000 = pcie1, not touched)
#define PCIE0_DBI               0x60000000UL      // "dbi" 0xf1d
#define PCIE0_ELBI              0x60000F20UL      // "elbi" 0xa8
#define PCIE0_ATU               0x60001000UL      // "atu" 0x1000 (unrolled iATU)
#define PCIE0_CFG               0x60100000UL      // "config" 0x100000 (bus 1 in the MCFG of image A..D)
#define PCIE0_SPACE_SIZE        0x00200000UL      // DBI..end of config; MEM window 0x60300000+ is not touched
#define TLMM_NORTH              0x0F900000UL      // gpio20/21/79/80/81 are NORTH (pinctrl-sm8250.c:1151,1152,1210-1212)
#define TLMM_NORTH_SIZE         0x00300000UL

//
// GCC (gcc-sm8250.c, v7.1)
//
#define GCC_PCIE_0_BCR          0x6B000           // :3540
#define GCC_PCIE_0_PHY_BCR      0x6C01C           // :3543
#define GCC_PCIE_0_GDSCR        0x6B004           // :3225 pcie_0_gdsc, pwrsts RET_ON, no flags
#define GCC_PCIE_0_AUX_RCGR     0x6B038           // :266 gcc_pcie_0_aux_clk_src, mnd 16, parent_map_2
#define GCC_PCIE_PHY_REFGEN_RCGR 0x6F014          // :314 gcc_pcie_phy_refgen_clk_src, parent_map_0
#define GCC_BRANCH_VOTE_1       0x52008           // enable_reg of the voted PCIe0 branches
#define   VOTE_PCIE0_SLV_AXI    BIT0              // :1674-1681 halt 0x6b014 (hwcg)
#define   VOTE_PCIE0_MSTR_AXI   BIT1              // :1648-1653 halt 0x6b01c
#define   VOTE_PCIE0_CFG_AHB    BIT2              // :1633-1640 halt 0x6b024 (hwcg)
#define   VOTE_PCIE0_AUX        BIT3              // :1615-1620 halt 0x6b028
#define   VOTE_PCIE0_PIPE       BIT4              // :1661-1666 halt 0x6b02c, BRANCH_HALT_SKIP
#define   VOTE_PCIE0_SLV_Q2A    BIT5              // :1689-1694 halt 0x6b010
#define   VOTE_PCIE0_ALL        (BIT0 | BIT1 | BIT2 | BIT3 | BIT4 | BIT5)
#define GCC_PCIE0_SLV_AXI_CBCR  0x6B014
#define GCC_PCIE0_MSTR_AXI_CBCR 0x6B01C
#define GCC_PCIE0_CFG_AHB_CBCR  0x6B024
#define GCC_PCIE0_AUX_CBCR      0x6B028
#define GCC_PCIE0_PIPE_CBCR     0x6B02C
#define GCC_PCIE0_SLV_Q2A_CBCR  0x6B010
#define GCC_AGGRE_NOC_PCIE_TBU_CBCR 0x9000C       // :1059 BRANCH_HALT_VOTED, enable bit0 in CBCR
#define GCC_DDRSS_PCIE_SF_TBU_CBCR  0x8D058       // :1282
#define GCC_PCIE_PHY_AUX_CBCR   0x6F004           // :1890 BRANCH_HALT
#define GCC_PCIE_WIFI_CLKREF_EN 0x8C004           // :1908 BRANCH_HALT (DT "ref" of pcie0_phy, sm8250.dtsi:2230)
#define GCC_PCIE0_PHY_REFGEN_CBCR 0x6F02C         // :1562 BRANCH_HALT, parent refgen_clk_src

// gdsc.c v7.1
#define GDSC_PWR_ON             BIT31             // :20
#define GDSC_HW_CONTROL         BIT1              // :25
#define GDSC_SW_OVERRIDE        BIT2              // :24
#define GDSC_SW_COLLAPSE        BIT0              // :26
#define GDSC_WAIT_MASK          0x00FFF000U       // EN_REST 23:20, EN_FEW 19:16, CLK_DIS 15:12 (:21-23)
#define GDSC_WAIT_VAL           ((0x2U << 20) | (0x8U << 16) | (0x2U << 12))   // :37-39 (gdsc_init :423)
#define GDSC_POLL_US            2000              // :49 STATUS_POLL_TIMEOUT_US

// clk-branch.h v7.1
#define CBCR_CLK_ENABLE         BIT0              // :71
#define CBCR_HW_CTL             BIT1              // hwcg_bit default 1
#define CBCR_CLK_OFF            BIT31             // :63
#define CBCR_FSM(v)             (((v) >> 28) & 0x7)   // :64, FSM_STATUS_ON = 2 (:65)
#define BRANCH_POLL_US          200               // clk-branch.c:80

// RCG2 (clk-rcg2.c): CMD bit0 UPDATE, bit31 ROOT_OFF; CFG = +4: SRC_DIV 4:0, SRC_SEL 10:8, MODE 13:12, HW_CLK_CTRL 20
#define RCG_CMD_UPDATE          BIT0
#define RCG_CMD_ROOT_OFF        BIT31
#define RCG_CFG_MASK            0x0010371FU
#define RCG_AUX_CFG             0x001U            // F(19200000, P_BI_TCXO, 1, 0, 0): div 2*1-1, src 0 (gcc-sm8250.c:261)
#define RCG_REFGEN_CFG          0x10BU            // F(100000000, P_GPLL0_OUT_MAIN, 6, 0, 0): div 11, src 1 (:309, parent_map_0 :110)

//
// TLMM (pinctrl-sm8250.c:25-64): CFG = tile + 0x1000*n, IO = +4
//   CFG: pull 1:0 (0 none, 1 down, 3 up), func 5:2, drv 8:6 (mA/2-1), OE 9.  IO: bit0 in, bit1 out
//
#define TLMM_CFG(n)             (TLMM_NORTH + 0x1000UL * (n))
#define TLMM_IO(n)              (TLMM_NORTH + 0x1000UL * (n) + 4)
#define GPIO_WLAN_EN            20                // live DT qca6390-pmu wlan-enable-gpios
#define GPIO_BT_EN              21                // live DT bt-enable-gpios (read only)
#define GPIO_PERST              79                // sm8250.dtsi:2204 perst-gpios, ACTIVE_LOW
#define GPIO_CLKREQ             80                // :5816 clkreq-pins, function pci_e0 (= func 1)
#define GPIO_WAKE               81                // :2205 wake-gpios
#define TLMM_CFG_PERST          0x201U            // gpio, 2 mA, pull-down, OE (sm8250.dtsi:5809-5814)
#define TLMM_CFG_CLKREQ         0x007U            // pci_e0 (func 1), 2 mA, pull-up (:5816-5821)
#define TLMM_CFG_WAKE           0x003U            // gpio, 2 mA, pull-up, input (:5823-5828)
#define TLMM_CFG_WLAN_EN        0x3C3U            // gpio, 16 mA, pull-up, OE (pipa dts wlan-default-state; live gpio20 "out high func0 16mA pull up")
#define TLMM_IO_OUT_HIGH        BIT1

//
// PARF (pcie-qcom.c v7.1)
//
#define PARF_SYS_CTRL                 0x000      // :45
#define   MAC_PHY_POWERDOWN_IN_P2_D_MUX_EN BIT29 // :87
#define   PCIE_ECAM_BLOCKER_EN        BIT26      // commit 4660e50cf818 (reverted), SM8250 support unknown
#define PARF_PM_CTRL                  0x020      // :46
#define   REQ_NOT_ENTR_L1             BIT5       // :98
#define PARF_PHY_CTRL                 0x040      // :49
#define   PHY_TEST_PWR_DOWN           BIT0       // :112
#define PARF_MHI_CLOCK_RESET_CTRL     0x174      // :54
#define   MHI_BYPASS                  BIT4       // :127
#define PARF_AXI_MSTR_WR_ADDR_HALT_V2 0x1A8      // :56
#define   AXI_HALT_EN                 BIT31      // :130
#define PARF_LTSSM                    0x1B0      // :58
#define   LTSSM_EN                    BIT8       // :133
#define PARF_DBI_BASE_ADDR_V2         0x350      // :61
#define PARF_DBI_BASE_ADDR_V2_HI      0x354
#define PARF_SLV_ADDR_SPACE_SIZE_V2   0x358      // :63
#define PARF_SLV_ADDR_SPACE_SIZE_V2_HI 0x35C
#define   SLV_ADDR_SPACE_SZ           0x80000000U // :122 (written to _HI, :411)
#define PARF_BLOCK_SLV_AXI_WR_BASE    0x360      // 4660e50cf818
#define PARF_BLOCK_SLV_AXI_WR_BASE_HI 0x364
#define PARF_BLOCK_SLV_AXI_WR_LIMIT   0x368
#define PARF_BLOCK_SLV_AXI_WR_LIMIT_HI 0x36C
#define PARF_BLOCK_SLV_AXI_RD_BASE    0x370
#define PARF_BLOCK_SLV_AXI_RD_BASE_HI 0x374
#define PARF_BLOCK_SLV_AXI_RD_LIMIT   0x378
#define PARF_BLOCK_SLV_AXI_RD_LIMIT_HI 0x37C
#define PARF_ECAM_BASE                0x380
#define PARF_ECAM_BASE_HI             0x384
#define PARF_ATU_BASE_ADDR            0x634      // :66
#define PARF_ATU_BASE_ADDR_HI         0x638
#define PARF_DEVICE_TYPE              0x1000     // :68
#define PARF_BDF_TO_SID(i)            (0x2000 + ((UINTN)(i) << 2))   // :69 256 entries; read only, written only by PIPA_PCIE_BDF_WRITE=1
#define   BDF_TO_SID_ENTRIES          256U       // CRC8_TABLE_SIZE
#define   BDF_TO_SID_EP_IDX           0x15U      // crc8 (poly 7, MSB first) of BDF 0x0100
#define   BDF_TO_SID_EP               0x01000100U // BDF 0x0100 -> SID 0x1C00 + 1, NEXT 0
#define PARF_BDF_TO_SID_CFG           0x2C00     // :70 read only here
#define   BDF_TO_SID_BYPASS           BIT0       // :143
#define   DEVICE_TYPE_RC              0x4        // :140

//
// QMP PHY v4 (phy-qcom-qmp-pcie.c:3416 offsets_v4x1: pcs 0x800; pcs-v4.h)
//
#define PHY_PCS_SW_RESET        0x800            // pcs-v4.h:10
#define PHY_PCS_STATUS1         0x814            // :15
#define PHY_PCS_POWER_DOWN_CTRL 0x840            // :26
#define PHY_PCS_START_CTRL      0x844            // :27
#define   PHY_SW_RESET          BIT0             // phy-qcom-qmp.h:69
#define   PHY_PWRDN_CTRL        (BIT0 | BIT1)    // SW_PWRDN | REFCLK_DRV_DSBL (:71-72, qmp-pcie.c:3814)
#define   PHY_START             (BIT0 | BIT1)    // SERDES_START | PCS_START (:75-76)
#define   PHY_PHYSTATUS         BIT6             // :79 (qmp-pcie.c:3815)
#define PHY_INIT_TIMEOUT_US     10000            // qmp-pcie.c:44

//
// DWC DBI (pcie-designware.h v7.1) and PCI config
//
#define DBI_PORT_LINK_CONTROL   0x710            // :87
#define   PORT_LINK_DLL_LINK_EN BIT5             // :88
#define   PORT_LINK_FAST_LINK   BIT7             // :89
#define   PORT_LINK_MODE_MASK   (0x3FU << 16)    // :90
#define   PORT_LINK_MODE_1_LANE (0x1U << 16)     // :92
#define DBI_PORT_DEBUG0         0x728            // :101, LTSSM state 5:0 (:102)
#define DBI_PORT_DEBUG1         0x72C            // :104
#define DBI_LINK_WIDTH_SPEED    0x80C            // :108
#define   PORT_LOGIC_SPEED_CHANGE BIT17          // :110
#define   PORT_LOGIC_WIDTH_MASK (0x1FU << 8)     // :111
#define   PORT_LOGIC_WIDTH_1    (0x1U << 8)      // :113
#define DBI_MISC_CONTROL_1      0x8BC            // :196
#define   DBI_RO_WR_EN          BIT0             // :197
#define DBI_VERSION_NUMBER      0x8F8            // :154
#define DBI_VERSION_TYPE        0x8FC            // :155
#define ATU_OB(i)               (PCIE0_ATU + ((UINTN)(i) << 9))   // PCIE_ATU_UNROLL_BASE :168
#define ATU_CTRL1               0x00
#define ATU_CTRL2               0x04
#define ATU_LOWER_BASE          0x08
#define ATU_UPPER_BASE          0x0C
#define ATU_LIMIT               0x10
#define ATU_LOWER_TARGET        0x14
#define ATU_UPPER_TARGET        0x18
#define ATU_UPPER_LIMIT         0x20
#define   ATU_TYPE_CFG0         0x4              // :175
#define   ATU_ENABLE            BIT31            // :181
#define   ATU_CFG_SHIFT_MODE    BIT28            // :183
#define   ATU_BUS(b)            ((UINT32)(b) << 24)  // :190

#define PCI_EXP_LNKCAP          0x0C
#define PCI_EXP_LNKCTL          0x10             // LNKSTA = +0x12 (upper half)
#define PCI_EXP_LNKSTA_DLLLA    BIT13            // pci_regs.h:593 (in the 16-bit LNKSTA)

// Timing (drivers/pci/pci.h v7.1, pcie-qcom.c, pwrseq-qcom-wcn.c)
#define PERST_DELAY_US          1000             // pcie-qcom.c:168
#define PCIE_T_PVPERL_MS        100              // pci.h:31
#define PCIE_LINK_WAIT_MS       900              // pci.h:64-65 (10 x 90 ms)
#define PCIE_RESET_CONFIG_WAIT_MS 100            // pci.h:61, Gen3-capable RP (LnkCap 8GT/s)
#define QCA6390_PWUP_DELAY_MS   60               // pwrseq-qcom-wcn.c:324

// DWC iMSI-RX (pcie-designware.h:118-120): read only. PipaPcieDxe never programs it, so inbound MWr to the
// GIC MSI Frame doorbell 0x17A10040 (MADT of D1) are not intercepted by the controller.
#define DBI_MSI_ADDR_LO         0x820
#define DBI_MSI_ADDR_HI         0x824
#define DBI_MSI_INTR0_ENABLE    0x828

// Outbound MEM window, 1:1 (sm8250.dtsi:2149 ranges <0x02000000 0 0x60300000 0 0x60300000 0 0x3d00000>,
// dmesg "MEM 0x0060300000..0x0063ffffff -> 0x0060300000"). ACPI PCI0._CRS must use exactly this window.
#define PCIE0_MEM_BASE          0x60300000UL
#define PCIE0_MEM_SIZE          0x03D00000UL      // end 0x63FFFFFF
#define ATU_TYPE_MEM            0x0               // pcie-designware.h:173

// apps_smmu (sm8250.dtsi:5878-5880 reg 0x15000000 0x100000; RegisterMap "SMMU" 0x15000000 0xD0000)
// arm-smmu.h v7.1: sCR0 0x0 (:27), ID0 0x20 (:45), SMR(n) 0x800+4n (:100), S2CR(n) 0xC00+4n (:105)
#define SMMU_BASE               0x15000000UL
#define SMMU_GR0_SIZE           0x00001000UL
#define SMMU_SCR0               0x000
#define SMMU_ID0                0x020
#define   SCR0_EXIDENABLE       BIT3              // arm-smmu.h:36
#define SMMU_SMR(n)             (0x800 + ((n) << 2))
#define SMMU_S2CR(n)            (0xC00 + ((n) << 2))
#define   SMR_VALID             BIT31             // :101, MASK 31:16 (:102), ID 15:0 (:103)
#define   S2CR_TYPE_SHIFT       16                // :113, 0 TRANS, 1 BYPASS, 2 FAULT
#define   S2CR_TYPE_MASK        (0x3U << 16)
#define   S2CR_CBNDX_MASK       0xFFU             // :120
#define   S2CR_TYPE_TRANS       0U
#define   S2CR_TYPE_BYPASS      1U
#define   S2CR_TYPE_FAULT       2U
// r5 (S11 v3: context bank with SCTLR.M=0 = arm-smmu-qcom.c v7.1 qcom_smmu_cfg_probe():486-497 bypass emulation)
#define SMMU_ID1                0x024             // arm-smmu.h:59
#define   ID1_PAGESIZE          BIT31             // :60  1 = 64 KiB register pages, 0 = 4 KiB
#define   ID1_NUMPAGENDXB(v)    (((v) >> 28) & 0x7U)  // :61  numpage = 2^(NUMPAGENDXB+1)
#define   ID1_NUMS2CB(v)        (((v) >> 16) & 0xFFU) // :62  stage-2-only CBs come first
#define   ID1_NUMCB(v)          ((v) & 0xFFU)         // :63
#define SMMU_GR1_CBAR(n)        ((n) << 2)        // :123, GR1 = register page 1
#define   CBAR_TYPE_SHIFT       16                // :125
#define   CBAR_TYPE_MASK        (0x3U << 16)
#define   CBAR_TYPE_S1_TRANS_S2_BYPASS 1U         // :128
#define   CBAR_TYPE_S1_TRANS_S2_TRANS  3U         // :130
#define SMMU_CB_SCTLR           0x000             // :145; CB n = register page numpage + n (:518)
#define   CB_SCTLR_M            BIT0              // :154
// r8 (PIPA_PCIE_SMMU_BYPASS=4), arm-smmu.h v7.1
#define SMMU_GR1_CBA2R(n)       (0x800 + ((n) << 2))  // :141
#define   CBA2R_VA64            BIT0              // :143
#define   CB_SCTLR_CFCFG        BIT7              // :147  1 = stall on a context fault; never set by this driver
#define SMMU_CB_TCR2            0x010             // :163  read only here
#define SMMU_CB_TTBR0           0x020             // :169
#define SMMU_CB_TTBR1           0x028             // :170
#define SMMU_CB_TCR             0x030             // :173
#define SMMU_CB_MAIR0           0x038             // :194
#define SMMU_CB_FSR             0x058             // :200
#define   CB_FSR_FAULT          0xC00001FEU       // :213-224 (MULTI SS UUT ASF TLBLKF TLBMCF EF PF AFF TF)
#define CB4_CBAR                0x0001F000U       // TYPE S1_TRANS_S2_BYPASS (:128), MEMATTR WB (:133), BPSHCFG 0, VMID 0
#define CB4_SCTLR               0x00000060U       // CFRE (:150) | CFIE (:149); CFCFG 0 (:147), HUPCF 0 (:148), M 0 (:154)
// r9 (PIPA_PCIE_SMMU_BYPASS=5)
#define   ID0_SMS               BIT27             // arm-smmu.h:49  stream matching supported
#define SMR5_DIAG               0x00001C00U       // diagnostic SMR value: id 0x1C00, mask 0, VALID=0 (matches nothing)
#define S2CR5_MASK              (S2CR_TYPE_MASK | S2CR_CBNDX_MASK)   // 0x300FF: what must read back as TRANS -> CB
#define GICD_BASE5              0x17A00000UL      // live DT interrupt-controller@17a00000 (GICv3), 64 KiB GICD
#define GICD_TYPER5             (GICD_BASE5 + 0x4)
#define   TYPER_SPIS(v)         (32U * ((v) & 0x1FU))   // ITLinesNumber: SPIs = 32 * (N + 1) - 32
#define   TYPER_MBIS            BIT16             // message-based SPIs (GICD_SETSPI_NSR)
#define SMR5_NEW(Sid)           (SMR_VALID | (Sid))   // mask 0: exactly one SID (as Linux, HALIOMMU, woa-pipa-v2)
#define SMMU_SID_DISPLAY        0x0820            // r10: live DT display-subsystem@ae00000 iommus = <&apps_smmu 0x820 0x402>
#define SMMU_MAP_SIZE           0x000D0000UL      // RegisterMap "SMMU" length in the base firmware
#define SMMU_SID_RP             0x1C00            // iommu-map 0x0 -> 0x1c00 (sm8250.dtsi:2193)
#define SMMU_SID_EP             0x1C01            // iommu-map 0x100 -> 0x1c01 (:2194)

#define QCA6390_ID              0x110117CBU      // live DT wifi@0 "pci17cb,1101", dmesg [17cb:1101]

#endif
