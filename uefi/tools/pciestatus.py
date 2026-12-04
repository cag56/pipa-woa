#!/usr/bin/env python3
"""Decode the PipaPcieDxe status record (UEFI-D3).

Record: 768 bytes, version 1/2 (r1/r2) or 3 (r3: same layout, flags bits 2/4/15 re-defined, no log file)
or 4 (r4: same layout; SmmuNumSmr = NUMSMRG | valid<<16; S11 v2 'create SMR' result in SMMU slot 3;
flags 18 create build, 23 created, 24 rolled back)
or 5 (r5: same layout; flags 0-1 CurrentEL, 19 CB-fallback build, 25 created via CB, 26 SMR write ignored,
27 CB written; Probe[0] = SMMU ID1 when no mirror probe; S11 v3 CB/rollback fields in free SMMU slots 0..2)
or 6 (r6: same layout; flags 3 EP cfg extras, 5/28 D3f SSDT/OEMID build, 29 SSDT installed, 30 FADT OemId NXPMX6,
31 D3f skipped; RunCounter = D3f result | RP header type<<8 | FADT checksum before<<16 | after<<24;
Probe[1] = SSDT TableKey; RpIdAfterBlk = FADT OemId[0..3]; EpIdAfterBlk = SSDT readback (len | XSDT idx<<16 |
BIT30 uninstalled again | BIT31 identical) or PARF_LTSSM (result 0x21); Blk[0..3] = EP cfg 0x04, 0x2C, MSI|MSI-X<<16 offsets, MSI dword 0;
SmmuMatch[1]/[2] = CBAR/SCTLR read back after a rollback with CB written)
or 7 (r7: same as 6; S12 result byte stays 0x04 while running, 0x29 EP multi-function, 0x28 still patches the FADT,
a rollback clears the "identical" bit; SSDT length 567 = ACPI v30, 566 = v30b)
or 8 (r8, only PIPA_PCIE_SMMU_BYPASS=4 builds: 832 bytes = v7 layout + 64 bytes Cb4*: CBA2R/TCR/TTBR0/TTBR1/MAIR before,
TCR2, FSR, CBA2R after and after a rollback, readback masks, S2CR before the SMR was valid; S11 takes the context bank at
once, S2CR BYPASS is not probed; SmmuS2crAfter[3] = S2CR right after the SMR became valid)
or 9 (r9, only PIPA_PCIE_SMMU_BYPASS=5 builds: 1492 bytes = v8 layout + 660 bytes S5*: SMR diagnostic of index N-1/N-2, the two
SMR/S2CR pairs 0x1C01 and 0x1C00, snapshot of all SMR/S2CR before and after S11, context banks in use). If the firmware refused
the whole variable, bytes 0..831 are in PipaPcieStatus and the rest in PipaPcieStatus2: decode with --tail FILE2.
or 10 (r10, only PIPA_PCIE_SMMU_BYPASS=6 builds: 1592 bytes = v9 layout + 100 bytes S6*: display SMR (SID 0x820) and its context
bank, read only, before and after S11; existing matches of the PCIe SIDs. S5Sme[0] is SID 0x1C00 here, [1] is 0x1C01)
or 11 (r11, only PIPA_PCIE_SMMU_BYPASS=7 builds: 1680 bytes = v10 layout + 88 bytes S7*: BDF->SID table of PARF, read only)
or 12 (r12, only PIPA_PCIE_SMMU_BYPASS=8 + PIPA_PCIE_HALT=1 builds: 1704 bytes = v11 layout + 24 bytes S8*: access counters, last address,
SCTLR address, duration). S11 reads only ID0/ID1, SMR/S2CR and SCTLR of the display bank: 0xFFFFFFFF in the other S5*/S6* fields = not read
or 13 (r12w, only SMMU_BYPASS=8 + PIPA_PCIE_SMMU8_WIN=1, boots on: 1756 bytes = v12 layout + 52 bytes Sw*: the third SMR/S2CR scan, made
after the last write; FL_SMMU_CREATED then needs a clean scan 3, and S12 (PCI0) needs CREATED for both SIDs)
or 14 (r13, v13 + PIPA_PCIE_BDF_WRITE=1: same 1756 bytes, the 192 bytes of S5Cb (offset 1300) are the Bw* fields of the BDF->SID write)
Sources (r3 never writes any file; the ESP log pcie-log.bin of r1/r2 is gone):
  * volatile variable PipaPcieStatus {7c3a9e52-1d4b-4f6a-8e21-5b9c0d73a416}, BS|RT, same boot only:
      Windows: pciestatus.ps1 (saves C:\\pipa\\out\\pcie-*.bin -> decode the .bin here)
      efivarfs dump: prepends 4 attribute bytes - use --efivar
  * the hex dump on the screen of a PIPA_PCIE_HALT=1 image (photo -> transcribe -> --hex)
usage: pciestatus.py FILE [--efivar] [--json] [--tail FILE2]
       pciestatus.py --hex "50504349 0300 ..."   (hex digits; spaces, newlines and "0x00:" offsets ignored)
"""
import json
import struct
import sys

FMT = '<IHHIIIII10B4B4BH10I29I29I29I7IQQII2I10I4I8I5I3I4I4I2I2I' + '2B2B3I3I3I4I4I4I4I'
SIZE = struct.calcsize(FMT)
assert SIZE == 768, SIZE
FMT8 = '<8I8I'                           # v8 tail (PIPA_PCIE_SMMU_BYPASS=4 builds only)
SIZE8 = SIZE + struct.calcsize(FMT8)
assert SIZE8 == 832, SIZE8
FMT9 = '<3I10I16I16I48I24I48I'           # v9 tail (PIPA_PCIE_SMMU_BYPASS=5 builds only)
SIZE9 = SIZE8 + struct.calcsize(FMT9)
assert SIZE9 == 1492, SIZE9
FMT10 = '<I10I4I10I'                     # v10 tail (PIPA_PCIE_SMMU_BYPASS=6 builds only)
SIZE10 = SIZE9 + struct.calcsize(FMT10)
assert SIZE10 == 1592, SIZE10
FMT11 = '<6I16I'                         # v11 tail (PIPA_PCIE_SMMU_BYPASS=7 builds only)
SIZE11 = SIZE10 + struct.calcsize(FMT11)
assert SIZE11 == 1680, SIZE11
FMT12 = '<6I'                            # v12 tail (PIPA_PCIE_SMMU_BYPASS=8 builds only)
SIZE12 = SIZE11 + struct.calcsize(FMT12)
assert SIZE12 == 1704, SIZE12
FMT13 = '<13I'                           # v13 tail (PIPA_PCIE_SMMU8_WIN=1 builds only)
SIZE13 = SIZE12 + struct.calcsize(FMT13)
assert SIZE13 == 1756, SIZE13
CB4_REGS = ['CBA2R', 'TCR', 'TTBR0 lo', 'TTBR0 hi', 'TTBR1 lo', 'TTBR1 hi', 'MAIR0', 'MAIR1']


def rec_size(raw):
    """Record size from the header (version at 4, size at 6)."""
    vs = struct.unpack_from('<HH', raw, 4) if len(raw) >= 8 else (0, 0)
    return vs[1] if vs in ((8, SIZE8), (9, SIZE9), (10, SIZE10), (11, SIZE11), (12, SIZE12), (13, SIZE13), (14, SIZE13)) else SIZE


def regs(mask):
    return ', '.join(n for i, n in enumerate(CB4_REGS) if mask >> i & 1) or 'none'



STEPS = ['S0 map+snapshot', 'S1 rails (RPMh)', 'S2 TLMM PERST#/CLKREQ#/WAKE#', 'S3 GDSC+clocks',
         'S4 BCR+PARF', 'S5 QMP PHY', 'S6 WLAN_EN', 'S7 PERST# off + RC DBI', 'S8 LTSSM/link',
         'S9 iATU bus1 + cfg read + blocker']
RES = {0: 'not run', 1: 'OK', 2: 'disabled (max step)', 3: 'skipped (earlier failure)',
       4: 'IN PROGRESS (hung or reset here)', 0x10: 'no MMIO', 0x11: 'TIMEOUT', 0x12: 'no protocol',
       0x13: 'bad protocol revision', 0x14: 'bad cmd-db address', 0x15: 'RPMh error', 0x16: 'NO LINK',
       0x17: 'unexpected ID', 0x18: 'iATU error', 0x19: 'clock stuck off',
       0x1A: 'SMMU bypass quirk (BYPASS reads back as non-bypass, restored)',
       0x1B: 'SMR exists for 0x1C00/0x1C01 (S11 v2 created nothing)', 0x1C: 'no free SMR (nothing written)',
       0x1D: 'SMR write rejected (readback differs, rolled back)',
       0x1E: 'QUIRK and no free context bank for the CB fallback (rolled back)',
       0x1F: 'CB fallback written but readback differs (rolled back)',
       0x20: 'D3f: RP header type not 0x01 (multi-function/not a bridge) - nothing done',
       0x21: 'D3f: PARF_LTSSM not enabled+L0 - nothing done', 0x22: 'D3f: no ACPI table protocol / RSDP / XSDT',
       0x23: 'D3f: InstallAcpiTable failed', 0x24: 'D3f: SSDT readback differs (FADT untouched)',
       0x25: 'D3f: no FADT / bad FADT checksum (FADT untouched)', 0x26: 'D3f: FADT OemId unexpected (untouched)',
       0x27: 'D3f: FADT patch readback differs', 0x28: 'D3f: SSDT PIPAPCI0 already present (v7: FADT still patched)',
       0x29: 'D3f: EP 01:00.0 multi-function (cfg 0x0E bit7) - nothing done'}
RES8 = dict(RES)                         # v8: no BYPASS probe, so no "quirk" wording
RES8.update({0x1E: 'no free context bank (nothing written)', 0x1F: 'context bank / S2CR readback differs (rolled back)'})
RES9 = dict(RES8)                        # v9 (mode 5)
RES9.update({0x10: 'SMMU window not GCD MMIO (nothing written)', 0x14: 'unknown SMMU layout / EXIDENABLE (nothing written)',
             0x1B: 'SMR exists for 0x1C00/0x1C01 (nothing written, no diagnostic)', 0x1C: 'fewer than 2 free SMRs (no mapping written)',
             0x1E: 'no free context bank (no mapping written)', 0x1F: 'context bank readback gate failed (rolled back)',
             0x2A: 'SMR diagnostic read back VALID=1 (no mapping written)', 0x2B: 'S2CR did not take (rolled back)',
             0x2C: 'final readback differs (rolled back)'})
RES10 = dict(RES9)                       # v10 (mode 6)
RES10.update({0x01: 'OK', 0x1B: 'a SID is already matched and not usable, or the table is changing (nothing written)',
              0x2D: 'no single valid SMR for SID 0x820 with S2CR TRANS (nothing written)',
              0x2E: 'display context bank not usable: SCTLR.M=1, CBAR TYPE not 1/3, FSR fault or page not readable (nothing written)'})
RES10[0x2F] = 'VA64=0 in the bank our SIDs would use: refused (v11, not a HALT build), nothing written'
RES12 = dict(RES10)                      # v12 (mode 8)
RES12.update({0x12: 'no console: no access made', 0x1B: 'a SID is already matched, and its S2CR is FAULT or more than one SMR matches', 0x1C: 'no free SMR below N-1',
              0x2E: 'display bank not usable: SCTLR.M=1, or CB number/page out of range', 0x30: 'the SMR table changed between the two scans'})
STAGE9 = ['', 'SMR diagnostic read back VALID=1', 'CB readback gate failed', 'SMR/S2CR changed since the selection', 'SMR readback differs',
          'S2CR no longer FAULT with the SMR valid', 'S2CR TRANS not taken', 'final readback differs']
# apps_smmu stream IDs of sm8250.dtsi (Linux v7.1, line of the "iommus"/"iommu-map"): (id, mask, name)
SIDS = [(0x000, 0, 'USB1 dwc3 :4224'), (0x020, 0, 'USB2 dwc3 :4313'), (0x043, 0, 'QUP1 :1790'), (0x056, 0, 'GPI DMA1 :1777'),
        (0x063, 0, 'QUP2 :1023'), (0x076, 0, 'GPI DMA2 :1010'), (0x0E0, 0, 'UFS :2521'), (0x4E0, 0, 'UFS :2521'),
        (0x4A0, 0, 'SDHC2 (microSD) :3998'), (0x541, 0, 'SLPI fastrpc :3131'), (0x542, 0, 'SLPI fastrpc :3137'),
        (0x543, 0, 'SLPI fastrpc :3143'), (0x586, 0x11, 'crypto :2609'), (0x592, 0, 'crypto :2609'), (0x596, 0x11, 'crypto :2609'),
        (0x598, 0, 'crypto :2609'), (0x599, 0, 'crypto :2609'), (0x59F, 0, 'crypto :2609'), (0x5A3, 0, 'QUP0 :1363'),
        (0x5B6, 0, 'GPI DMA0 :1350'), (0x820, 0x402, 'display MDSS :4690'), (0x2100, 0x400, 'video venus :4342'),
        (0x1801, 0, 'ADSP audio q6asm :6061'), (0x1803, 0, 'ADSP fastrpc :6087'), (0x1804, 0, 'ADSP fastrpc :6093'),
        (0x1805, 0, 'ADSP fastrpc :6099'), (0x1C00, 0, 'PCIe0 root port :2193'), (0x1C01, 0, 'PCIe0 endpoint (QCA6390) :2194'),
        (0x1C80, 0, 'PCIe1 :2320'), (0x1C81, 0, 'PCIe1 :2321'), (0x1D00, 0, 'PCIe2 :2447'), (0x1D01, 0, 'PCIe2 :2448')]
SIDS += [(i, 0x400, 'camera camss :4606') for i in (0x800, 0x801, 0x840, 0x841, 0xC00, 0xC01, 0xC40, 0xC41)]
SIDS += [(0x1000 + i, 0x460, 'CDSP fastrpc :3833') for i in range(1, 9)]


def who(sid, mask):
    """Names of the sm8250.dtsi clients whose stream IDs overlap id/mask of an SMR."""
    out = []
    for i, m, n in SIDS:
        if (sid ^ i) & ~(mask | m) & 0xFFFF == 0 and n not in out:
            out.append(n)
    return ', '.join(out) or 'unknown (not in sm8250.dtsi)'


FLAGS_V3 = {0: '-', 1: '-', 2: 'HALT build', 3: '-', 4: 'console (ConOut) present', 5: '-',
            14: 'halted (summary on screen)', 15: 'SMMU_BYPASS build', 18: '-', 19: '-'}
FLAGS_V4 = {18: 'S11 v2 create build (SMMU_BYPASS=2)', 23: 'S11 v2 CREATED SMR+S2CR', 24: 'S11 v2 ROLLED BACK'}
FLAGS_V5 = {0: 'CurrentEL bit0', 1: 'CurrentEL bit1', 18: 'S11 create build (SMMU_BYPASS>=2)',
            19: 'S11 v3 CB-fallback build (SMMU_BYPASS=3)', 25: 'S11 CREATED via context bank (SCTLR.M=0)',
            26: 'S11 SMR write IGNORED (read back = old)', 27: 'S11 CB SCTLR/CBAR written'}
SSDT_VER = {567: 'ACPI v30', 566: 'ACPI v30b, _OSC CTRL 0'}
FLAGS_V6 = {3: 'EP cfg extras (0x04/0x2C/MSI) read', 5: 'D3f SSDT build', 28: 'D3f OEMID build',
            29: 'D3f SSDT PIPAPCI0 INSTALLED', 30: 'D3f FADT OemId NXPMX6 (checksum ok)', 31: 'D3f SKIPPED (gate)'}
FLAGS = ['pcie-off', 'pcie-max', 'pcie-halt', 'pcie-noblk', 'log file', 'log file too short', 'L16A voted',
         'blocker programmed', 'blocker bit26 reads 1', 'ATU shift mode reads 1', 'ATU 4K fallback',
         'GDSC was already on', 'mirror probe', 'RPMh redundant (req 0)', 'halt reboot',
         'pcie-smmu-bypass', 'SMMU bypass quirk', 'MEM iATU enabled', 'pcie-nosmmu', 'pcie-blk',
         'SMMU sCR0.EXIDENABLE (S11 refused)', 'SMMU SMR outside 0x1C00..0x1C7F (S11 skips it)',
         'SMMU SMR covers priority SID 0x1C00']
SNAP = ['GDSCR', 'PCIE_0_BCR', 'PCIE_0_PHY_BCR', 'AUX_RCG_CMD', 'AUX_RCG_CFG', 'REFGEN_RCG_CMD',
        'REFGEN_RCG_CFG', 'BRANCH_VOTE_1', 'slv_axi', 'mstr_axi', 'cfg_ahb', 'aux', 'pipe', 'slv_q2a',
        'aggre_noc_tbu', 'ddrss_sf_tbu', 'phy_aux', 'wifi_clkref', 'phy_refgen',
        'gpio20 cfg', 'gpio21 cfg', 'gpio79 cfg', 'gpio80 cfg', 'gpio81 cfg',
        'gpio20 io', 'gpio21 io', 'gpio79 io', 'gpio80 io', 'gpio81 io']
RES_NAMES = ['ldoa5', 'ldoa9', 'smpa4', 'smpa5', 'smpa6', 'smpc8', 'ldoa16']
GCD = {0: 'NonExistent', 1: 'Reserved', 2: 'SystemMemory', 3: 'MMIO', 0xFF: '?'}
GCD_ACT = {0: 'as is', 1: 'added+UC', 2: 'UC set', 0xFF: 'FAILED'}
LTSSM = {0x00: 'DETECT_QUIET', 0x01: 'DETECT_ACT', 0x02: 'POLL_ACTIVE', 0x03: 'POLL_COMPLIANCE',
         0x04: 'POLL_CONFIG', 0x05: 'PRE_DETECT_QUIET', 0x06: 'DETECT_WAIT', 0x07: 'CFG_LINKWD_START',
         0x08: 'CFG_LINKWD_ACEPT', 0x09: 'CFG_LANENUM_WAI', 0x0A: 'CFG_LANENUM_ACEPT', 0x0B: 'CFG_COMPLETE',
         0x0C: 'CFG_IDLE', 0x0D: 'RCVRY_LOCK', 0x0E: 'RCVRY_SPEED', 0x0F: 'RCVRY_RCVRCFG', 0x10: 'RCVRY_IDLE',
         0x11: 'L0', 0x12: 'L0S', 0x13: 'L123_SEND_EIDLE', 0x14: 'L1_IDLE', 0x15: 'L2_IDLE', 0x16: 'L2_WAKE',
         0x17: 'DISABLED_ENTRY', 0x18: 'DISABLED_IDLE', 0x19: 'DISABLED', 0x1A: 'LPBK_ENTRY',
         0x1B: 'LPBK_ACTIVE', 0x1C: 'LPBK_EXIT', 0x1D: 'LPBK_EXIT_TIMEOUT', 0x1E: 'HOT_RESET_ENTRY',
         0x1F: 'HOT_RESET', 0x20: 'RCVRY_EQ0', 0x21: 'RCVRY_EQ1', 0x22: 'RCVRY_EQ2', 0x23: 'RCVRY_EQ3'}


def decode(raw):
    v = list(struct.unpack(FMT, raw[:SIZE]))
    d = {}
    def take(n=1):
        out = v[:n]
        del v[:n]
        return out if n > 1 else out[0]
    d['magic'], d['version'], d['size'], d['run'], d['build_max'], d['max'], d['flags'], d['cur'] = take(8)
    d['result'] = take(10); d['gcd_before'] = take(4); d['gcd_action'] = take(4); d['wlan_perst_ms'] = take()
    d['step_us'] = take(10); d['pre'] = take(29); d['clk'] = take(29); d['fin'] = take(29)
    d['cmddb'] = take(7); d['st_issue'] = take(); d['st_churn'] = take(); d['req_id'] = take(); d['ncmds'] = take()
    d['gdsc_poll_us'], d['clk_stuck'] = take(2); d['parf'] = take(10)
    d['phy_status1'], d['phy_poll_us'], d['phy_pwrdn'], d['phy_start'] = take(4)
    (d['perst_ms'], d['rp_id'], d['rp_classrev'], d['rp_bus'], d['cap'], d['lnkcap'], d['dwc_ver'],
     d['dwc_type']) = take(8)
    d['link_ms'], d['lnkctlsta'], d['debug0'], d['debug1'], d['parf_ltssm'] = take(5)
    d['atu_ctrl1'], d['atu_ctrl2'], d['atu_limit'] = take(3)
    d['ep'] = take(4); d['blk'] = take(4); d['rp_id_blk'], d['ep_id_blk'] = take(2); d['probe'] = take(2)
    d['result2'] = take(2); d['smmu_prio'], d['smmu_guard'] = take(2); d['msi'] = take(3); d['atu_mem'] = take(3)
    d['smmu_scr0'], d['smmu_id0'], d['smmu_nsmr'] = take(3)
    d['smmu_match'] = take(4); d['smmu_smr'] = take(4); d['smmu_s2cr'] = take(4); d['smmu_s2cr_after'] = take(4)
    assert not v
    if d['version'] >= 8 and len(raw) >= SIZE8:
        t = list(struct.unpack_from(FMT8, raw, SIZE))
        d['cb4_old'] = t[:8]
        (d['cb4_tcr2'], d['cb4_fsr'], d['cb4_cba2r'], d['cb4_cba2r_back'], d['cb4_diff'], d['cb4_diff_back'],
         d['cb4_s2cr_pre'], d['cb4_info']) = t[8:]
    if d['version'] in (9, 10, 11, 12, 13, 14) and len(raw) >= SIZE9:
        t = list(struct.unpack_from(FMT9, raw, SIZE8))
        d['s5_info'], d['s5_fail'], d['s5_cnt'] = t[:3]
        d['s5_diag'] = [t[3:8], t[8:13]]
        d['s5_sme'] = [t[13:21], t[21:29]]
        d['s5_map'] = [sum(w << (32 * i) for i, w in enumerate(t[29 + 4 * k:33 + 4 * k])) for k in range(4)]
        d['s5_valid'] = [t[45 + 2 * k:47 + 2 * k] for k in range(24)]
        d['s5_diff'] = [t[93 + 3 * k:96 + 3 * k] for k in range(8)]
        d['s5_cb'] = [t[117 + 3 * k:120 + 3 * k] for k in range(16)]
        if d['version'] == 14:
            b = t[117:165]
            d['s5_cb'], d['bw'] = [], {'info': b[0], 'gcc': b[1:8], 'ltssm': b[8], 'ep': b[9], 'gate': b[10], 'writes': b[11], 'old': b[12:14],
                                       'new': b[14:16], 'after': b[16:18], 'diff': b[18:20], 'cfg': b[20:22], 'notrestored': b[22], 'spare': b[23:]}
    if d['version'] in (10, 11, 12, 13, 14) and len(raw) >= SIZE10:
        t = list(struct.unpack_from(FMT10, raw, SIZE9))
        d['s6_info'], d['s6_disp'], d['s6_after'], d['s6_cover'] = t[0], t[1:11], t[11:15], [t[15:20], t[20:25]]
    if d['version'] in (11, 12, 13, 14) and len(raw) >= SIZE11:
        t = list(struct.unpack_from(FMT11, raw, SIZE10))
        d['s7_info'], d['s7_cfg'], d['s7_entry'], d['s7_count'], d['s7_ltssm'] = t[0], t[1], t[2:4], t[4], t[5]
        d['s7_nonzero'] = [t[6 + 2 * k:8 + 2 * k] for k in range(8)]
    if d['version'] in (12, 13, 14) and len(raw) >= SIZE12:
        d['s8_info'], d['s8_reads'], d['s8_writes'], d['s8_last'], d['s8_sctlr_at'], d['s8_us'] = struct.unpack_from(FMT12, raw, SIZE11)
    if d['version'] in (13, 14) and len(raw) >= SIZE13:
        t = list(struct.unpack_from(FMT13, raw, SIZE12))
        d['sw_info'], d['sw_own'], d['sw_bad'], d['sw_us'] = t[0], [t[1:3], t[3:5]], t[9:12], t[12]
        d['sw_map'] = sum(w << (32 * i) for i, w in enumerate(t[5:9]))
    return d


def report_cb4(d, p, typ):
    """S11 of a mode 4 record (v8), one block."""
    f = d['flags']
    cb = d['smmu_s2cr'][0] & 0xFF
    info = d['cb4_info']
    if not f >> 27 & 1:
        p('  S11 RESULT: nothing written (%s); CBs skipped for a stale FSR: %d, last FSR %s' %
          (RES8.get(d['result2'][1], '?'), info & 0xFF, h(d['cb4_fsr'])))
        return
    m = d['smmu_match'][3]
    old = d['cb4_old']
    sc = d['smmu_s2cr_after'][1]
    cbar = d['smmu_s2cr_after'][2]
    p('  S11 v4 (context bank first) CB[%d], SMR/S2CR index %d, CBs skipped for a stale FSR: %d' % (cb, m & 0xFF, info & 0xFF))
    p('    SCTLR %s -> %s (M=%d CFRE=%d CFIE=%d CFCFG=%d HUPCF=%d; want 0x60)' %
      (h(d['smmu_s2cr'][1]), h(sc), sc & 1, sc >> 5 & 1, sc >> 6 & 1, sc >> 7 & 1, sc >> 8 & 1))
    p('    CBAR  %s -> %s (TYPE %d MEMATTR 0x%x BPSHCFG %d; want 0x0001f000)' %
      (h(d['smmu_s2cr'][2]), h(cbar), cbar >> 16 & 3, cbar >> 12 & 0xF, cbar >> 8 & 3))
    p('    CBA2R %s -> %s (VA64=%d; want 1)' % (h(old[0]), h(d['cb4_cba2r']), d['cb4_cba2r'] & 1))
    p('    old TCR 0x%08x TTBR0 0x%08x%08x TTBR1 0x%08x%08x MAIR 0x%08x 0x%08x -> 0; TCR2 0x%08x (read only), FSR 0x%08x' %
      (old[1], old[3], old[2], old[5], old[4], old[6], old[7], d['cb4_tcr2'], d['cb4_fsr']))
    p('    registers that did not read back as written: %s' % regs(d['cb4_diff']))
    s = d['smmu_s2cr_after']
    if info >> 8 & 1:
        p('    SMR %s -> %s (want 0x80011c00); S2CR %s -> before SMR %s, after SMR %s, final %s (%s cb %d)%s' %
          (h(d['smmu_smr'][2]), h(d['smmu_smr'][3]), h(d['smmu_s2cr'][3]), h(d['cb4_s2cr_pre']), h(s[3]), h(s[0]),
           typ[(s[0] >> 16) & 3], s[0] & 0xFF, '; S2CR written again after the SMR' if info >> 9 & 1 else ''))
    if f >> 23 & 1:
        v = 'CREATED-CB (r8 direct: S2CR TRANS -> CB with M=0, BYPASS not probed)'
    elif not info >> 10 & 1:
        v = 'CB registers did not take; S2CR and SMR never written -> ROLLED BACK'
    elif not info >> 8 & 1:
        v = 'S2CR did not take before the SMR (%s, want TRANS cb %d); SMR never written -> ROLLED BACK' % (
            h(d['cb4_s2cr_pre']), cb)
    elif d['smmu_smr'][3] != 0x80011C00:
        v = 'SMR %s -> ROLLED BACK' % ('write IGNORED by hyp' if f >> 26 & 1 else 'changed differently')
    else:
        v = 'S2CR REJECTED with the SMR valid -> ROLLED BACK'
    p('  S11 RESULT: ' + v)
    if f >> 24 & 1:
        bad = [n for n, a, b in (('SMR', d['smmu_smr'][1], d['smmu_smr'][2]), ('S2CR', d['smmu_smr'][0], d['smmu_s2cr'][3]),
                                 ('CBAR', d['smmu_match'][1], d['smmu_s2cr'][2]),
                                 ('SCTLR', d['smmu_match'][2], d['smmu_s2cr'][1])) if a != b]
        bad += [n for i, n in enumerate(CB4_REGS) if d['cb4_diff_back'] >> i & 1]
        p('  S11 after rollback: SMR %s (old %s), S2CR %s (old %s), CBAR %s (old %s), SCTLR %s (old %s), CBA2R %s (old %s)' %
          tuple(h(x) for x in (d['smmu_smr'][1], d['smmu_smr'][2], d['smmu_smr'][0], d['smmu_s2cr'][3], d['smmu_match'][1],
                               d['smmu_s2cr'][2], d['smmu_match'][2], d['smmu_s2cr'][1], d['cb4_cba2r_back'], old[0])))
        p('  S11 rollback: ' + ('NOT RESTORED: ' + ', '.join(bad) if bad else 'every register back to its old value'))


def report_snap(d, p, typ):
    """GICD_TYPER and the read-only SMMU snapshot (v9, v10)."""
    info, cnt = d['s5_info'], d['s5_cnt']
    if info >> 12 & 1:
        p('  S11 !!! a write outside the allowed set was BLOCKED (code bug)')
    g = d['cb4_s2cr_pre']
    p('  GICD_TYPER %s' % ('0x%08x: MBIS %d (message-based SPIs %ssupported), %d SPIs (INTID 32..%d)' % (
        g, g >> 16 & 1, '' if g >> 16 & 1 else 'NOT ', 32 * (g & 31), 31 + 32 * (g & 31)) if g else 'not read (GICD not GCD MMIO)'))
    if info >> 13 & 1:
        p('  S11 diagnostic: an entry is not back at its old value (VALID=0, inert); the mapping went on')
    if info >> 8 & 1:
        nv, nd, ncb = cnt & 0xFF, cnt >> 8 & 0xFF, cnt >> 16 & 0xFF
        bits = [[i for i in range(128) if m >> i & 1] for m in d['s5_map']]
        p('  SMMU snapshot (read only): %d valid SMRs before S11, %d after; %d entries changed; %d context banks in use' %
          (nv, len(bits[1]), nd, ncb))
        for i, (smr, s2) in zip(bits[0], d['s5_valid']):
            sid, mask = smr & 0xFFFF, smr >> 16 & 0x7FFF
            p('    SMR[%2d] 0x%08x id 0x%04x mask 0x%04x -> S2CR 0x%08x %-6s cb %3d  %s' %
              (i, smr, sid, mask, s2, typ[s2 >> 16 & 3], s2 & 0xFF, who(sid, mask)))
        if nv > 24:
            p('    ... %d more valid entries (only the bitmap has them)' % (nv - 24))
        odd = [i for i in bits[2] if i not in bits[0]]
        p('    invalid SMRs whose S2CR is not FAULT (before): %s' % (', '.join(map(str, odd)) or 'none'))
        for c, cbar, sctlr in d['s5_cb'][:ncb]:
            p('    CB[%2d] used by %d SMR(s): CBAR %s (TYPE %d) SCTLR %s (M=%d CFCFG=%d)' %
              (c & 0xFF, c >> 8 & 0xFF, h(cbar), cbar >> 16 & 3, h(sctlr), sctlr & 1, sctlr >> 7 & 1))
        for i, smr, s2 in d['s5_diff'][:nd]:
            p('    changed by S11: SMR[%d] now 0x%08x, S2CR 0x%08x (%s cb %d)' % (i & 0xFF, smr, s2, typ[s2 >> 16 & 3], s2 & 0xFF))
        if nd > 8:
            p('    ... %d more changed entries' % (nd - 8))


def report_s7(d, p):
    """S9b of a mode 7 record (v11): the BDF->SID table, read only (v14: as found, before the write)."""
    i, nz = d['s7_info'], [x for x in d['s7_nonzero'] if x[0]]
    p('S9b BDF->SID (' + ('as found, before any write' if 'bw' in d else 'read only') + '): %s (0x%02x) LTSSM %08x CFG %08x [0x00] %08x [0x15] %08x not zero: %d of 256' %
      (RES.get(i & 0xFF, '?'), i & 0xFF, d['s7_ltssm'], d['s7_cfg'], d['s7_entry'][0], d['s7_entry'][1], d['s7_count']))
    if not i >> 8 & 1:
        p('  S9b RESULT: NOT READ')
        return
    for k, v in nz:
        p('  [0x%02x] %08x: BDF %02x:%02x.%d -> SID 0x%04x, next 0x%02x' %
          (k & 0xFF, v, v >> 24, v >> 19 & 31, v >> 16 & 7, 0x1C00 + (v >> 8 & 0xFF), v & 0xFF))
    if d['s7_count'] > len(nz):
        p('  ... and %d more entries that are not zero' % (d['s7_count'] - len(nz)))
    p('  S9b ' + ('FOUND' if 'bw' in d else 'RESULT') + ': %s (want CFG bit0 = 0, [0x15] = 01000100, the rest 0)' %
      ('BDF_OK' if i >> 9 & 1 else 'BDF_ZERO (ambiguous)' if i >> 10 & 1 else 'BDF_OTHER, CFG BYPASS bit set' if i >> 12 & 1 else 'BDF_OTHER'))
    want = 12 if d['s7_cfg'] & 1 else 10 if d['s7_count'] == 0 else 9 if d['s7_count'] == 1 and nz[0] == [0x80000015, 0x01000100] else 11
    if not i >> want & 1 or bin(i >> 9 & 7).count('1') != 1:
        p('  S9b !!! the flags disagree with the register values')


RES14 = {0x03: 'skipped', 0x04: 'IN PROGRESS (hung or reset here)', 0x10: 'NO MMIO', 0x12: 'NO PROTOCOL', 0x31: 'GDSC OR RESET',
         0x32: 'CLOCK OFF', 0x33: 'CLOCK HW_CTL', 0x34: 'LINK NOT L0', 0x35: 'CFG BYPASS OR ONES', 0x36: 'EP BME OR ONES', 0x37: 'ENTRY ALL ONES',
         0x38: 'TABLE CHANGING', 0x39: 'READBACK DIFFERS, RESTORED', 0x3A: 'READBACK DIFFERS, NOT RESTORED', 0x3B: 'WRITE FILTER REFUSED (code bug)'}


def bdf_stop(d):
    return 'bw' in d and (d['bw']['info'] & 0xFF in (0x3A, 0x3B) or bool(d['bw']['info'] >> 13 & 1))


def report_bw(d, p):
    """The BDF->SID write of a v14 record (S9b, before S10)."""
    b = d['bw']
    i, r, nr = b['info'], b['info'] & 0xFF, 0xFFFFFFFF
    if not i:
        p('  S9b WRITE: not reached')
        return
    written, rolled, blocked = i >> 9 & 1, i >> 14 & 1, i >> 15 & 1
    p('  S9b WRITE RESULT: %s (0x%02x), %s%d writes, rollback %s (%d entries not back; 257 = no clocks)' %
      ('READBACK 2 FAILED' if i >> 13 & 1 else 'BDF_OK' if r == 1 else RES14.get(r, '?'), r, 'already as wanted, ' if i >> 10 & 1 else '', b['writes'],
       'none' if not rolled else 'RESTORED' if not b['notrestored'] and not blocked else 'INCOMPLETE', b['notrestored']))
    for k in range(2):
        x = b['diff'][k]
        p('    readback %d %s' % (k + 1, 'not made' if x == nr else '%s, %d mismatches (first 0x%02x), CFG %08x' %
                                  ('OK' if i >> (11 + k) & 1 else 'FAILED', x & 0xFFFF, x >> 16 & 0xFF, b['cfg'][k])))
    p('    [0x00] %08x -> %08x -> %08x, [0x15] %08x -> %08x -> %08x (found, readback 1, readback 2; ffffffff = not read)' %
      (b['old'][0], b['new'][0], b['after'][0], b['old'][1], b['new'][1], b['after'][1]))
    p('    last clock and link check %s: GDSCR %08x BCR %08x VOTE %08x CFG_AHB %08x AUX %08x SLV_AXI %08x MSTR_AXI %08x (HW_CTL = bit 1) LTSSM %08x EP cmd %08x' %
      tuple(['OK' if b['gate'] == 1 else RES14.get(b['gate'], 'not run')] + b['gcc'] + [b['ltssm'], b['ep']]))
    if blocked:
        p('  S9b !!! the write filter refused an address or a value (code bug); that write was not made')
    stopped = d['sw_info'] >> 3 & 1 if 'sw_info' in d else 0
    if bdf_stop(d):
        p('  BOOT STOPPED at S9b: the BDF->SID table is not in a known state, no OS was started')
        if not stopped:
            p('  S9b !!! the boot was not stopped')
    elif r == 4:
        p('  S9b: the record was saved while the write step ran')
        return
    elif r != 1:
        p('  S9b: %s; S10, S11 and S12 skipped, Windows has no PCI0 in this boot' % ('old table written back' if written else 'nothing written'))
        if d['result2'][1] not in (0, 2):
            p('  S9b !!! S11 ran without BDF_OK')
    if d['sw_info'] >> 2 & 1:
        p('  S12 withheld: no SSDT, FADT untouched, Windows has no PCI0 in this boot')
    good = [k for k in range(2) if b['diff'][k] == 0 and b['cfg'][k] == d['s7_cfg'] and (b['new'], b['after'])[k] == [0, 0x01000100]]
    if (bool(i >> 11 & 1) != (0 in good) and not blocked) or (bool(i >> 12 & 1) != (1 in good)) or (r == 1) != bool(i >> 11 & 1) and r != 4 or \
       (written and not b['writes'] and not blocked) or (b['writes'] and not written) or (r == 0x39) and (b['notrestored'] or not rolled) or \
       d['run'] & 0xFF == 1 and not i >> 12 & 1 or r == 1 and written and b['writes'] != 257:
        p('  S9b !!! the flags disagree with the register values')


def report_s6(d, p, typ):
    """S11 of a mode 6 or 7 record (v10, v11)."""
    rev = 'r%d' % d['version']
    report_snap(d, p, typ)
    f, info, fail, disp, sme = d['flags'], d['s6_info'], d['s5_fail'], d['s6_disp'], d['s5_sme']
    sids = (0x1C00, 0x1C01)
    if disp[0]:
        p('  S11 display: SMR[%d] 0x%08x (valid SMRs covering SID 0x0820: %d) -> S2CR 0x%08x %s cb %d' %
          (disp[0] & 0xFF, disp[1], disp[0] >> 8 & 0xFF, disp[2], typ[disp[2] >> 16 & 3], disp[2] & 0xFF))
    else:
        p('  S11 display: no valid SMR covers SID 0x0820')
    if info & 1:
        p('    bank before (read only): SCTLR 0x%08x (M=%d CFCFG=%d HUPCF=%d) CBAR 0x%08x (TYPE %d) CBA2R 0x%08x (VA64=%d) FSR 0x%08x TCR 0x%08x TTBR0 0x%08x%08x' %
          (disp[3], disp[3] & 1, disp[3] >> 7 & 1, disp[3] >> 8 & 1, disp[4], disp[4] >> 16 & 3, disp[5], disp[5] & 1, disp[6], disp[7], disp[9], disp[8]))
        p('    bank after S11:          SCTLR 0x%08x CBAR 0x%08x CBA2R 0x%08x FSR 0x%08x%s' %
          (*d['s6_after'], '  <- CHANGED (not by this driver)' if info >> 4 & 1 else ' (same setup)'))
        if info >> 2 & 1:
            p('    WARNING: FSR of the display bank already held a fault before S11')
    for sid, c, m in zip(sids, d['s6_cover'], sme):
        if c[0]:
            p('    SID 0x%04x already matched by SMR[%d] 0x%08x (%d valid): S2CR 0x%08x %s cb %d, SCTLR %s, CBA2R %s -> %s' %
              (sid, c[0] & 0xFF, c[1], c[0] >> 8 & 0xFF, c[2], typ[c[2] >> 16 & 3], c[2] & 0xFF, h(c[3]), h(c[4]),
               'not translated, kept' if c[0] >> 30 & 1 else 'NOT USABLE'))
        if m[0] >> 29 & 1:
            p('    SID 0x%04x idx %d: S2CR 0x%08x -> 0x%08x, SMR 0x%08x -> 0x%08x%s, S2CR final 0x%08x' %
              (sid, m[0] & 0xFF, m[3], m[4], m[1], m[2], '' if m[0] >> 30 & 1 else ' (not written)', m[5]))
    if info >> 6 & 1:
        p('  S11 !! FLAG VA32: CBA2R.VA64=0, DMA above 4 GiB faults in this bank; pipasmmu gives no marker (0x2F) -> use a NEW bank (r9)')
    if info >> 5 & 1:
        p('  S11 RESULT: ALREADY-COVERED (%s): both SIDs are routed without translation, nothing written' % rev)
    elif f >> 23 & 1:
        p('  S11 RESULT: CREATED-DISPCB (%s): SIDs 0x1C00/0x1C01 -> display CB[%d], %s%s' %
          (rev, disp[2] & 0xFF, 'VA64=0 NOT FIT FOR WI-FI' if info >> 6 & 1 else 'VA64=1 OK', ', S2CR with extra bits' if d['cb4_diff'] else ''))
    elif f >> 24 & 1:
        k = fail >> 8 & 1
        p('  S11 RESULT: %s, idx %d SID 0x%04x -> ROLLED BACK' % ('SMR IGNORED' if f >> 26 & 1 else STAGE9[fail & 7], sme[k][0] & 0xFF, sids[k]))
        bad = ['%s[%d] 0x%08x (old 0x%08x)' % (n, m[0] & 0xFF, b, o) for m in sme if m[0] >> 29 & 1
               for n, b, o in (('SMR', m[6], m[1]), ('S2CR', m[7], m[3])) if b != o]
        p('  S11 rollback: ' + ('NOT RESTORED: ' + ', '.join(bad) if bad else 'every register back to its old value'))
        if bool(bad) != bool(fail >> 31):
            p('  S11 !!! the record flag NOT RESTORED (%d) disagrees with the register values' % (fail >> 31))
    else:
        p('  S11 RESULT: nothing written (%s); free SMRs skipped (S2CR not FAULT): %d' % (RES10.get(d['result2'][1], '?'), d['s5_info'] & 0xFF))


def report_sw(d, p):
    """Scan 3 of a v13 record and what the flag CREATED rests on there."""
    w, disp, sme = d['sw_info'], d['s6_disp'], d['s5_sme']
    if w & 1:
        p('  scan 3 (after the last write): %s, %d unexpected entries, %d changed but invalid in both scans, %d ms; valid: %s' %
          ('OK' if w >> 1 & 1 else 'FAILED', w >> 8 & 0xFF, w >> 16 & 0xFF, d['sw_us'] // 1000,
           ' '.join(str(i) for i in range(128) if d['sw_map'] >> i & 1) or 'none'))
        good = True
        for sid, m, o in zip((0x1C00, 0x1C01), sme, d['sw_own']):
            if m[0] >> 29 & 1:
                ok = o[0] == 0x80000000 | sid and o[1] & 0x300FF == disp[2] & 0xFF
                good &= ok
                p('    ours: SMR[%d] 0x%08x S2CR 0x%08x %s' % (m[0] & 0xFF, o[0], o[1], 'as wanted' if ok else '<- NOT AS WANTED'))
        if d['sw_bad'][0]:
            p('    first unexpected: SMR[%d] 0x%08x S2CR 0x%08x' % (d['sw_bad'][0] & 0xFF, d['sw_bad'][1], d['sw_bad'][2]))
        if bool(w >> 1 & 1) != (good and not w >> 8 & 0xFF and not d['s8_info'] >> 4 & 1) or bool(w >> 8 & 0xFF) != bool(d['sw_bad'][0]):
            p('  S11 !!! the scan 3 flag disagrees with the register values')
    else:
        p('  scan 3: not made')
    for k, sid in enumerate((0x1C00, 0x1C01)):
        if w >> (4 + k) & 1:
            p('    rollback: the SMR written for 0x%04x read valid and not ours before the rollback write: NOT written back' % sid)
    if d['flags'] >> 23 & 1 and not w >> 1 & 1:
        p('  S11 !!! CREATED without a clean scan 3')
    inc = d['s8_info'] >> 4 & 1 or w >> 4 & 3 or d['flags'] >> 24 & 1 and any(
        m[6] != m[1] or m[7] != m[3] and (m[6] >> 31 or (m[3], m[7]) != (0x200FF, 0x20000)) for m in sme if m[0] >> 29 & 1)
    if bdf_stop(d):
        pass                            # report_bw() names this stop
    elif w >> 3 & 1:
        p('  BOOT STOPPED after S11: incomplete rollback or filter refusal, no OS was started')
        if not inc:
            p('  S11 !!! STOPPED disagrees with the register values')
    elif inc:
        p('  S11 !!! incomplete rollback, but the boot was not stopped')
    if w >> 2 & 1 and 'bw' not in d:
        p('  S12 withheld: S11 is not a clean CREATED of both SIDs; no SSDT, FADT untouched, Windows has no PCI0 in this boot')


def report_s8(d, p, typ):
    """S11 of a mode 8 record (v12): only ID0/ID1, SMR/S2CR and SCTLR of the display bank were ever read."""
    f, info, fail, disp, sme, last = d['flags'], d['s8_info'], d['s5_fail'], d['s6_disp'], d['s5_sme'], d['s8_last']
    sids = (0x1C00, 0x1C01)
    p('  S11 r12: %d reads, %d writes, last access %s, %d ms' %
      (d['s8_reads'], d['s8_writes'], '%s 0x%08x' % ('W' if last & 2 else 'R', last & ~3) if last else 'none', d['s8_us'] // 1000))
    p('  not read in r12: GICD, CBAR, CBA2R (VA64), FSR, TCR, TTBR and every other context bank')
    if info >> 4 & 1:
        p('  S11 !!! the access filter refused an address or a value (code bug); that access was not made')
    bits = [[i for i in range(128) if m >> i & 1] for m in d['s5_map']]
    if 'sw_info' in d:
        report_sw(d, p)
    if d['s8_reads'] > 2:
        nv, nd = d['s5_cnt'] & 0xFF, d['s5_cnt'] >> 8 & 0xFF
        p('  scan for SID 0x1c00: %d valid SMRs' % nv)
        for i, (smr, s2) in zip(bits[0], d['s5_valid']):
            sid, mask = smr & 0xFFFF, smr >> 16 & 0x7FFF
            p('    SMR[%2d] 0x%08x id 0x%04x mask 0x%04x -> S2CR 0x%08x %-6s cb %3d  %s' %
              (i, smr, sid, mask, s2, typ[s2 >> 16 & 3], s2 & 0xFF, who(sid, mask)))
        if nv > 24:
            p('    ... %d more valid entries (only the bitmap has them)' % (nv - 24))
        p('    invalid SMRs whose S2CR is not FAULT: %s' % (', '.join(str(i) for i in bits[2] if i not in bits[0]) or 'none'))
        if bits[1] or bits[3]:
            p('  scan for SID 0x1c01: %d valid SMRs; entries that differ from the first scan: %d (expected: only the index written for SID 0x1c00)' %
              (len(bits[1]), nd))
        for i, smr, s2 in d['s5_diff'][:nd]:
            p('    differs: SMR[%d] 0x%08x, S2CR 0x%08x (%s cb %d)%s' % (i & 0xFF, smr, s2, typ[s2 >> 16 & 3], s2 & 0xFF,
              '' if sme[0][0] >> 29 & 1 and i & 0xFF == sme[0][0] & 0xFF else '  <- NOT OURS'))
        if disp[0]:
            p('  S11 display: SMR[%d] 0x%08x (valid SMRs covering SID 0x0820: %d) -> S2CR 0x%08x %s cb %d' %
              (disp[0] & 0xFF, disp[1], disp[0] >> 8 & 0xFF, disp[2], typ[disp[2] >> 16 & 3], disp[2] & 0xFF))
        else:
            p('  S11 display: %s' % ('no valid SMR covers SID 0x0820' if d['result2'][1] == 0x2D else 'not looked for'))
    if info >> 1 & 1:
        p('    bank: SCTLR 0x%08x (M=%d) at 0x%08x' % (disp[3], disp[3] & 1, d['s8_sctlr_at']))
    for sid, c, m in zip(sids, d['s6_cover'], sme):
        if c[0]:
            p('    SID 0x%04x already matched by SMR[%d] 0x%08x (%d valid): S2CR 0x%08x %s cb %d -> %s; that bank is not read' %
              (sid, c[0] & 0xFF, c[1], c[0] >> 8 & 0xFF, c[2], typ[c[2] >> 16 & 3], c[2] & 0xFF, 'kept' if c[0] >> 30 & 1 else 'REFUSED'))
        if m[0] >> 29 & 1:
            p('    SID 0x%04x idx %d: SMR 0x%08x -> 0x%08x, S2CR 0x%08x -> 0x%08x' % (sid, m[0] & 0xFF, m[1], m[2], m[3], m[5]))
    k = fail >> 8 & 1
    wr = [i for i, m in enumerate(sme) if m[0] >> 29 & 1]
    if d['s6_info'] >> 5 & 1:
        p('  S11 RESULT: ALREADY-ROUTED (r12): both SIDs already had an SMR with S2CR not FAULT, nothing written. Their banks were not read.')
        if wr or not all(c[0] >> 30 & 1 for c in d['s6_cover']):
            p('  S11 !!! ALREADY-ROUTED disagrees with the record')
    elif f >> 23 & 1 and len(wr) == 1:
        p('  S11 RESULT: CREATED-ONE (r12): QHEE accepted SID 0x%04x -> display CB[%d]%s; SID 0x%04x already had a route (not read). VA64 not measured.' %
          (sids[wr[0]], disp[2] & 0xFF, ', S2CR with extra bits' if d['cb4_diff'] else '', sids[1 - wr[0]]))
        if sme[wr[0]][2] != 0x80000000 | sids[wr[0]] or sme[wr[0]][5] & 0x300FF != disp[2] & 0xFF or not d['s6_cover'][1 - wr[0]][0] >> 30 & 1:
            p('  S11 !!! CREATED-ONE disagrees with the register values')
    elif f >> 23 & 1:
        p('  S11 RESULT: CREATED (r12): QHEE accepted both SMR/S2CR pairs, SIDs 0x1C00/0x1C01 -> display CB[%d]%s. VA64 not measured.' %
          (disp[2] & 0xFF, ', S2CR with extra bits' if d['cb4_diff'] else ''))
        if any(m[2] != 0x80000000 | s or m[5] & 0x300FF != disp[2] & 0xFF for s, m in zip(sids, sme)):
            p('  S11 !!! CREATED disagrees with the register values')
    elif f >> 24 & 1:
        kept = d.get('sw_info', 0) & 0x30
        why = ('STOPPED before SID 0x%04x (%s)' % (sids[k], RES12.get(d['result2'][1], '?')) if fail & 0xFF == 3 else
               'SCAN 3 FAILED after both SIDs' if fail & 0xFF == 7 else
               'REJECTED (%s), idx %d SID 0x%04x' % ('SMR IGNORED' if f >> 26 & 1 else STAGE9[fail & 7], sme[k][0] & 0xFF, sids[k]))
        bad = ['%s[%d] 0x%08x (old 0x%08x)' % (n, m[0] & 0xFF, b, o) for m in sme if m[0] >> 29 & 1
               for n, b, o in (('SMR', m[6], m[1]), ('S2CR', m[7], m[3])) if b != o]
        p('  S11 RESULT: %s -> ROLLED BACK%s' % (why, ' INCOMPLETE: ' + ', '.join(bad) if bad else ' INCOMPLETE' if kept else ''))
        if bool(bad or kept) != bool(fail >> 31):
            p('  S11 !!! the record flag NOT RESTORED (%d) disagrees with the register values' % (fail >> 31))
    elif d['result2'][1] == 4:
        p('  S11 RESULT: NOT FINISHED (the record was saved while S11 ran)')
    else:
        p('  S11 RESULT: NOTHING WRITTEN (%s)' % RES12.get(d['result2'][1], '?'))


def report_s5(d, p, typ):
    """S11 of a mode 5 record (v9)."""
    report_snap(d, p, typ)
    f, info, fail = d['flags'], d['s5_info'], d['s5_fail']
    for g in d['s5_diag']:
        if g[0] >> 30:
            st = ('SKIPPED (VALID was 1)' if g[0] >> 30 & 1 else 'ACCEPTED' if g[0] >> 29 & 1 else
                  'IGNORED' if g[2] == g[1] else 'CHANGED DIFFERENTLY')
            p('  S11 diagnostic SMR[%d] (VALID=0, 0x00001c00): old 0x%08x, read 0x%08x = %s, back 0x%08x%s; S2CR 0x%08x' %
              (g[0] & 0xFF, g[1], g[2], st, g[3], '' if g[3] == g[1] or g[0] >> 30 & 1 else ' <- NOT RESTORED', g[4]))
    sme = d['s5_sme']
    if not f >> 27 & 1:
        p('  S11 RESULT: no mapping written (%s); skipped free SMRs with S2CR not FAULT: %d, CBs with a stale FSR: %d (last FSR 0x%08x)' %
          (RES9.get(d['result2'][1], '?'), info & 0xFF, d['cb4_info'] & 0xFF, d['cb4_fsr']))
        return
    cb, old = d['smmu_s2cr'][0] & 0xFF, d['cb4_old']
    df = d['cb4_diff']
    p('  S11 v5 CB[%d]: SCTLR %s -> %s (want 0x60), CBAR %s -> %s (want 0x0001f000), CBA2R %s -> %s (want 1), TCR2 0x%08x, FSR 0x%08x' %
      (cb, h(d['smmu_s2cr'][1]), h(d['smmu_s2cr_after'][1]), h(d['smmu_s2cr'][2]), h(d['smmu_s2cr_after'][2]), h(old[0]),
       h(d['cb4_cba2r']), d['cb4_tcr2'], d['cb4_fsr']))
    p('    old TCR 0x%08x TTBR0 0x%08x%08x TTBR1 0x%08x%08x MAIR 0x%08x 0x%08x -> 0' %
      (old[1], old[3], old[2], old[5], old[4], old[6], old[7]))
    p('    readback WITH DIFFERENCES, mask 0x%03x: %s' % (df, ', '.join(
        n for i, n in enumerate(CB4_REGS + ['CBAR', 'SCTLR', 'S2CR[0x1C01] extra bits', 'S2CR[0x1C00] extra bits']) if df >> i & 1)) if df else '    readback identical (mask 0x000)')
    for sid, m in zip((0x1C01, 0x1C00), sme):
        if m[0] >> 30 & 1:
            p('    SID 0x%04x SMR[%d] 0x%08x -> 0x%08x (want 0x%08x); S2CR 0x%08x, with the SMR valid 0x%08x, %s' %
              (sid, m[0] & 0xFF, m[1], m[2], 0x80000000 | sid, m[3], m[4],
               'after the TRANS write 0x%08x (want 0x%08x)' % (m[5], cb) if m[0] >> 29 & 1 else 'not written'))
    if f >> 23 & 1:
        p('  S11 RESULT: CREATED-CB (r9): SMR[%d] 0x1C01 + SMR[%d] 0x1C00 -> CB[%d] (M=0), %s, mask 0x%03x%s' %
          (sme[0][0] & 0xFF, sme[1][0] & 0xFF, cb, 'readback WITH DIFFERENCES' if df else 'readback identical', df,
           ', CBAR TYPE 3 (nested by hyp)' if d['smmu_s2cr_after'][2] >> 16 & 3 == 3 else ''))
        return
    k, st = fail >> 8 & 1, fail & 7
    if st == 4 and f >> 26 & 1:
        v = 'SMR IGNORED idx %d (SID 0x%04x)' % (sme[k][0] & 0xFF, (0x1C01, 0x1C00)[k])
    elif st == 2:
        v = 'CB[%d] REJECTED; SMR and S2CR never written' % cb
    else:
        v = '%s, idx %d SID 0x%04x' % (STAGE9[st], sme[k][0] & 0xFF, (0x1C01, 0x1C00)[k])
    p('  S11 RESULT: %s -> ROLLED BACK' % v if f >> 24 & 1 else '  S11 RESULT: %s (no rollback flag: interrupted?)' % v)
    bad = []
    for m in sme:
        if m[0] >> 30 & 1:
            bad += ['%s[%d] 0x%08x (old 0x%08x)' % (n, m[0] & 0xFF, b, o) for n, b, o in (('SMR', m[6], m[1]), ('S2CR', m[7], m[3])) if b != o]
    if d['smmu_match'][1] != d['smmu_s2cr'][2]:
        bad.append('CBAR %s (old %s)' % (h(d['smmu_match'][1]), h(d['smmu_s2cr'][2])))
    if d['smmu_match'][2] != d['smmu_s2cr'][1]:
        bad.append('SCTLR %s (old %s)' % (h(d['smmu_match'][2]), h(d['smmu_s2cr'][1])))
    bad += [n for i, n in enumerate(CB4_REGS) if d['cb4_diff_back'] >> i & 1]
    p('  S11 rollback: ' + ('NOT RESTORED: ' + ', '.join(bad) if bad else 'every register back to its old value') +
      ('; CB deliberately kept (a valid SMR still uses it)' if info >> 11 & 1 else ''))
    if bool(bad) != bool(fail >> 31):
        p('  S11 !!! the record flag NOT RESTORED (%d) disagrees with the register values' % (fail >> 31))


def h(x):
    return 'n/a' if x == 0xFFFFFFFF else '0x%08x' % x


def report(d):
    p = print
    if d['magic'] != 0x49435050:
        p('bad magic 0x%08x (file never written by PipaPcieDxe?)' % d['magic'])
        return 2
    cur = {0xFE: 'entry only (ReadyToBoot never ran)', 0xFF: 'finished'}.get(d['cur'], 'S%d' % d['cur'])
    if d['version'] >= 6:
        cur = {12: 'S12 D3f', 0x9B: 'S9b BDF->SID read', 0x9C: 'S9b BDF->SID write'}.get(d['cur'], cur)
        p('PipaPcieStatus v%d size %d  build max S%d, effective max S%d, state: %s' %
          (d['version'], d['size'], d['build_max'], d['max'], cur))
    else:
        p('PipaPcieStatus v%d size %d run #%d  build max S%d, effective max S%d, state: %s' %
          (d['version'], d['size'], d['run'], d['build_max'], d['max'], cur))
    names = list(FLAGS)
    if d['version'] >= 3:
        for i, n in FLAGS_V3.items():
            names[i] = n
    names += ['-'] * (32 - len(names))
    fv = dict(FLAGS_V4)                     # never mutate the module tables (reviewer r5)
    if d['version'] >= 5:
        fv.update(FLAGS_V5)
    if d['version'] >= 6:
        fv.update(FLAGS_V6)
    if d['version'] in (10, 11, 12, 13, 14):
        fv[19] = 'S11 v6 display context-bank build (SMMU_BYPASS=%d)' % (min(d['version'], 12) - 4)
    elif d['version'] == 9:
        fv[19] = 'S11 v5 two exact SMRs + context-bank build (SMMU_BYPASS=5)'
    elif d['version'] >= 8:
        fv[19] = 'S11 v4 direct context-bank build (SMMU_BYPASS=4)'
    if d['version'] >= 4:
        for i, n in fv.items():
            names[i] = n
    p('flags 0x%x: %s' % (d['flags'], ', '.join(n for i, n in enumerate(names) if d['flags'] >> i & 1) or '-'))
    for i, name in enumerate(STEPS):
        r = d['result'][i]
        p('  %-36s %-34s %8d us' % (name, RES.get(r, '0x%02x' % r), d['step_us'][i]))
    p('GCD: ' + ', '.join('%s %s/%s' % (n, GCD.get(t, t), GCD_ACT.get(a, a)) for n, t, a in
                          zip(['GCC', 'PCIe ctl', 'PCIe space', 'TLMM N'], d['gcd_before'], d['gcd_action'])))
    p('snapshot            pre         after S3    final')
    for i, n in enumerate(SNAP):
        line = '  %-16s %s  %s  %s' % (n, h(d['pre'][i]), h(d['clk'][i]), h(d['fin'][i]))
        if i == 0:
            line += '   (bit31 PWR_ON, bit0 SW_COLLAPSE)'
        elif 8 <= i <= 18:
            line += '   (bit31 CLK_OFF)'
        p(line)
    p('cmd-db: ' + ', '.join('%s=%s' % (n, h(a) if a else '0') for n, a in zip(RES_NAMES, d['cmddb'])))
    p('RPMh: %d cmds, issue 0x%x, req %d, churn 0x%x' % (d['ncmds'], d['st_issue'], d['req_id'], d['st_churn']))
    p('GDSC poll %s us, clocks stuck mask 0x%x' % (d['gdsc_poll_us'], d['clk_stuck']))
    p('PARF: ' + ' '.join(h(x) for x in d['parf']) + '  (SYS PM PHY MHI AXI LTSSM DBI ATU SLV_HI DEVTYPE)')
    p('PHY: PCS_STATUS1 %s (bit6 PHYSTATUS must be 0), poll %s us, PWRDN %s, START %s' %
      (h(d['phy_status1']), d['phy_poll_us'], h(d['phy_pwrdn']), h(d['phy_start'])))
    if d['version'] >= 2:
        p('timing: WLAN_EN high -> PERST# deassert %d ms (Linux: 60 pwup + 100 T_PVPERL = >= 160)' %
          d['wlan_perst_ms'])
    p('RC: PERST# %d ms, ID %s, class/rev %s, bus %s, PCIe cap @0x%x, LNKCAP %s, DWC ver %s type %s' %
      (d['perst_ms'], h(d['rp_id']), h(d['rp_classrev']), h(d['rp_bus']), d['cap'], h(d['lnkcap']),
       h(d['dwc_ver']), h(d['dwc_type'])))
    sta = d['lnkctlsta'] >> 16 if d['lnkctlsta'] != 0xFFFFFFFF else 0
    p('link: %d ms, LNKSTA 0x%04x (Gen%d x%d, DLLLA %d), LTSSM %s, DEBUG1 %s, PARF_LTSSM %s' %
      (d['link_ms'], sta, sta & 0xF, (sta >> 4) & 0x3F, (sta >> 13) & 1,
       LTSSM.get(d['debug0'] & 0x3F, hex(d['debug0'] & 0x3F)), h(d['debug1']), h(d['parf_ltssm'])))
    p('iATU0: CTRL1 %s CTRL2 %s LIMIT %s' % (h(d['atu_ctrl1']), h(d['atu_ctrl2']), h(d['atu_limit'])))
    ep = d['ep'][0]
    p('bus1 dev0: ID %s %s, class/rev %s, hdr %s, BAR0 %s' %
      (h(ep), '<- QCA6390 17cb:1101 OK' if ep == 0x110117CB else '', h(d['ep'][1]), h(d['ep'][2]), h(d['ep'][3])))
    f = d['flags']
    if d['version'] < 6 or f >> 7 & 1:
        p('blocker readback: SYS_CTRL %s ECAM_BASE %s RD %s..%s; RP after %s, EP after %s' %
          tuple(h(x) for x in d['blk'] + [d['rp_id_blk'], d['ep_id_blk']]))
    if d['version'] >= 6 and f >> 3 & 1:
        b = d['blk']
        mc = b[3] >> 16
        rev = d['ep'][1] & 0xFF
        p('EP cfg: SUBSYS %s %s, REV 0x%02x %s, cmd 0x%04x status 0x%04x' %
          (h(b[1]), '<- qcwlan6800 INF match' if b[1] == 0x010817CB else '(INF wants 0x010817cb)', rev,
           'OK (INF REV_00/01)' if rev in (0, 1) else '(INF wants REV_00/01)', b[0] & 0xFFFF, b[0] >> 16))
        p('EP MSI cap @0x%02x MsgCtl 0x%04x: MMC %d (%d vectors), MME %d, 64-bit %d, per-vector mask %d, enabled %d; MSI-X cap @0x%02x' %
          (b[2] & 0xFF, mc, (mc >> 1) & 7, 1 << ((mc >> 1) & 7), (mc >> 4) & 7, (mc >> 7) & 1, (mc >> 8) & 1, mc & 1,
           (b[2] >> 16) & 0xFF))
    if d['version'] >= 5 and not d['flags'] >> 12 & 1:
        i1 = d['probe'][0]
        p('SMMU ID1 %s: NUMCB %d, NUMS2CB %d, register page %s, NUMPAGE %d; CurrentEL %d (1 = under a hypervisor)' %
          (h(i1), i1 & 0xFF, (i1 >> 16) & 0xFF, '64K' if i1 >> 31 else '4K', 1 << (((i1 >> 28) & 7) + 1), d['flags'] & 3))
    else:
        p('mirror probe: bus0 dev1 %s, bus1 dev1 %s' % (h(d['probe'][0]), h(d['probe'][1])))
    p('iMSI-RX (read only, must stay unused): ADDR_LO %s ADDR_HI %s INTR0_ENABLE %s' % tuple(h(x) for x in d['msi']))
    p('iATU1 MEM 0x60300000+0x3D00000: CTRL1 %s CTRL2 %s LIMIT %s' % tuple(h(x) for x in d['atu_mem']))
    if 's7_info' in d:
        report_s7(d, p)
        if 'bw' in d and 'sw_info' in d:
            report_bw(d, p)
    for i, name in enumerate(['S10 SMMU read', 'S11 SMMU bypass']):
        r = d['result2'][i]
        p('  %-36s %s' % (name, (RES12 if d['version'] in (12, 13, 14) else RES10 if d['version'] in (10, 11) else RES9 if d['version'] == 9 else RES8 if d['version'] >= 8 else RES).get(r, '0x%02x' % r)))
    sc = d['smmu_scr0']
    ns = d['smmu_nsmr']
    valid = (' valid %d,' % (ns >> 16)) if d['version'] >= 4 else ''
    p('SMMU sCR0 %s (CLIENTPD %d, USFCFG %d, EXIDENABLE %d, SMCFCFG %d), ID0 %s, NUMSMRG %d,%s' %
      (h(sc), sc & 1, (sc >> 10) & 1, (sc >> 3) & 1, (sc >> 21) & 1, h(d['smmu_id0']), ns & 0xFF, valid))
    typ = {0: 'TRANS', 1: 'BYPASS', 2: 'FAULT', 3: '?'}
    created = d['version'] >= 4 and d['smmu_match'][3] & (1 << 30)
    if d['version'] in (12, 13, 14) and 's8_info' in d:
        if d['result2'][1] in (0, 2):
            p('  S11 did not run')
        else:
            report_s8(d, p, typ)
        created = False
    elif d['version'] in (12, 13, 14) or d['version'] in (10, 11) and 's6_info' not in d:
        p('  S11: v%d record without its tail (%d bytes expected): use --tail with PipaPcieStatus2; result byte above is valid' %
          (d['version'], d['size']))
        created = False
    elif d['version'] in (10, 11):
        report_s6(d, p, typ)
        created = False
    elif d['version'] == 9 and 's5_info' not in d:
        p('  S11: v9 record without its tail (%d bytes expected): use --tail with PipaPcieStatus2; result byte above is valid' % SIZE9)
        created = created or d['flags'] >> 27 & 1
    elif d['version'] == 9:
        report_s5(d, p, typ)
        created = created or d['flags'] >> 27 & 1
    elif d['version'] >= 8 and 'cb4_old' not in d:
        p('  S11: v8 record without its 64-byte tail (768 of 832 bytes): CB details unavailable')
    if d['version'] == 8 and created and 'cb4_old' in d:
        report_cb4(d, p, typ)
    elif created and d['version'] < 8:
        m = d['smmu_match'][3]
        s2a = d['smmu_s2cr_after'][3]
        p('  S11 v2 create: SMR[%d] %s -> %s (want 0x80011c00 = id 0x1C00 mask 0x1), S2CR %s -> %s %s' %
          (m & 0xFF, h(d['smmu_smr'][2]), h(d['smmu_smr'][3]), h(d['smmu_s2cr'][3]), h(s2a), typ[(s2a >> 16) & 3]))
        if d['version'] >= 5:
            f = d['flags']
            cb = d['smmu_s2cr'][0]
            if cb & (1 << 31):
                cbar = d['smmu_s2cr_after'][2]
                p('  S11 v3 CB[%d]%s: SCTLR %s -> %s (M=%d), CBAR %s -> %s (TYPE %d; 1 = S1_TRANS_S2_BYPASS), S2CR -> %s (%s cb %d)' %
                  (cb & 0xFF, ' written' if cb & (1 << 30) else ' chosen, not written', h(d['smmu_s2cr'][1]),
                   h(d['smmu_s2cr_after'][1]), d['smmu_s2cr_after'][1] & 1, h(d['smmu_s2cr'][2]), h(cbar),
                   (cbar >> 16) & 3, h(d['smmu_s2cr_after'][0]), typ[(d['smmu_s2cr_after'][0] >> 16) & 3],
                   d['smmu_s2cr_after'][0] & 0xFF))
            if f >> 25 & 1:
                v = 'CREATED-CB (QHEE turned BYPASS into FAULT; bypass emulated by a context bank with M=0)'
            elif f >> 23 & 1:
                v = 'CREATED (S2CR BYPASS kept)'
            elif not f >> 24 & 1:
                v = 'nothing written'
            elif f >> 26 & 1:
                v = 'SMR write IGNORED by hyp (read back = old) -> ROLLED BACK'
            elif d['smmu_smr'][3] != 0x80011C00:
                v = 'SMR changed differently -> ROLLED BACK'
            elif (s2a >> 16) & 3 != 2:
                v = 'QUIRK: S2CR changed differently (neither BYPASS nor FAULT) -> ROLLED BACK'
            else:
                v = 'QUIRK: BYPASS read back as FAULT; ' + {0x1E: 'no free CB', 0x1F: 'CB fallback rejected'}.get(
                    d['result2'][1], 'no CB fallback in this build') + ' -> ROLLED BACK'
            p('  S11 RESULT: ' + v)
            if f >> 24 & 1:
                p('  S11 after rollback: SMR %s (old %s), S2CR %s (old %s)' %
                  (h(d['smmu_smr'][1]), h(d['smmu_smr'][2]), h(d['smmu_smr'][0]), h(d['smmu_s2cr'][3])))
                if d['version'] >= 6 and f >> 27 & 1:
                    p('  S11 after rollback: CB[%d] CBAR %s (old %s), SCTLR %s (old %s)%s' %
                      (d['smmu_s2cr'][0] & 0xFF, h(d['smmu_match'][1]), h(d['smmu_s2cr'][2]), h(d['smmu_match'][2]),
                       h(d['smmu_s2cr'][1]), '' if (d['smmu_match'][1], d['smmu_match'][2]) ==
                       (d['smmu_s2cr'][2], d['smmu_s2cr'][1]) else '  <- NOT RESTORED'))
    for k in range(4):
        m = d['smmu_match'][k]
        if not m or (created and (k >= 2 or d['version'] >= 5)):
            continue
        smr, s2 = d['smmu_smr'][k], d['smmu_s2cr'][k]
        tag = ''
        if d['version'] >= 2:
            tag = ' [%s%s]' % ('guard OK' if d['smmu_guard'] >> k & 1 else 'WIDE: S11 skips',
                               ', PRIORITY 0x1C00' if d['smmu_prio'] == (0x80 | k) else '')
        p('  SMR[%d] %s id 0x%04x mask 0x%04x -> S2CR %s %s cb %d; after S11 %s%s' %
          (m & 0xFF, h(smr), smr & 0xFFFF, (smr >> 16) & 0x7FFF, h(s2), typ[(s2 >> 16) & 3], s2 & 0xFF,
           h(d['smmu_s2cr_after'][k]), tag))
    if d['version'] >= 9:
        pass                                # the snapshot above says it, before and after S11
    elif d['version'] >= 2:
        p('  priority SID 0x1C00 (no config_sid_1_9_0: endpoint DMA is emitted as 0x1C00): %s' %
          ('SMR[%d]' % (d['smmu_match'][d['smmu_prio'] & 3] & 0xFF) if d['smmu_prio'] else 'no SMR'))
    if d['version'] < 9 and (created or not any(d['smmu_match'])):
        p('  no SMR matches SID 0x1C00/0x1C01 (unmatched streams follow sCR0.USFCFG: 0 bypass, 1 fault)')
    if d['version'] >= 6:
        rc = d['run']
        r, hdr, c0, c1 = rc & 0xFF, (rc >> 8) & 0xFF, (rc >> 16) & 0xFF, rc >> 24
        f = d['flags']
        p('  %-36s %s' % ('S12 D3f ACPI', RES.get(r, '0x%02x' % r)))
        if f >> 5 & 1 or f >> 28 & 1:
            p('  D3f build: SSDT %d OEMID %d; RP header type 0x%02x (want 0x01)' % (f >> 5 & 1, f >> 28 & 1, hdr))
            e = d['ep_id_blk']
            if r == 0x21:
                p('  D3f: PARF_LTSSM %s at the gate (want 0x111)' % h(e))
            elif r == 0x29:
                ep2 = d['ep'][2]
                p('  D3f: EP 01:00.0 cfg 0x0C %s, header type 0x%02x (bit7 multi-function) - nothing done' % (h(ep2), (ep2 >> 16) & 0xFF))
            elif r == 0x28 and f >> 5 & 1:
                p('  D3f SSDT PIPAPCI0 was ALREADY present: XSDT[%d], %d bytes (%s) - not installed twice; FADT %s' %
                  ((e >> 16) & 0x3FFF, e & 0xFFFF, SSDT_VER.get(e & 0xFFFF, '?'), 'NXPMX6' if f >> 30 & 1 else 'NOT patched'))
            elif f >> 5 & 1 and r not in (0x02, 0x03, 0x04, 0x20, 0x22) and (r == 0x23 or d['probe'][1] or e):
                # r7 (reviewer r6 Z6): nothing for 0x25/0x26 decided before the install (key 0, readback 0)
                key = d['probe'][1]
                if r == 0x23:
                    p('  D3f SSDT PIPAPCI0: InstallAcpiTable error 0x%02x - not installed, FADT untouched' % (key & 0xFF))
                    return 0
                if e >> 30 & 1:
                    state = 'UNINSTALLED again (rollback)'
                elif e >> 31:
                    state = 'byte-identical'
                else:
                    state = 'NOT identical / not found'
                p('  D3f SSDT PIPAPCI0: %s; XSDT[%d], %d bytes (%s), %s' %
                  ('install error 0x%02x' % (key & 0xFF) if r == 0x23 else 'TableKey 0x%x' % key,
                   (e >> 16) & 0x3FFF, e & 0xFFFF, SSDT_VER.get(e & 0xFFFF, '?'), state))
            if f >> 28 & 1 and r in (0x01, 0x26, 0x27, 0x28) and d['rp_id_blk']:
                oem = d['rp_id_blk'].to_bytes(4, 'little').decode('ascii', 'replace')
                if r == 0x26:
                    p('  D3f FADT: OemId[0..3] "%s", checksum 0x%02x - unknown firmware, untouched, no SSDT' % (oem, c0))
                    return 0
                p('  D3f FADT: OemId[0..3] "%s", checksum 0x%02x -> 0x%02x%s' %
                  (oem, c0, c1, ('  (was already NXPMX6)' if c0 == c1 else '  (QCOM -> NXPMX6 OK)') if f >> 30 & 1 else
                   ('  (readback failed: old header written back)' if r == 0x27 else '')))
    return 0


def main():
    a = sys.argv[1:]
    if not a:
        print(__doc__)
        return 1
    if a[0] == '--hex':
        import re
        # any number of args joined into one string; offsets like "0c0:" / "0x0c0:" / "0000:" are cut anywhere
        txt = ' '.join(x for x in a[1:] if not x.startswith('--'))
        txt = re.sub(r'(?<![0-9a-fA-F])(0x)?[0-9a-fA-F]{1,4}:', ' ', txt)
        digits = re.sub(r'[^0-9a-fA-F]', '', txt)
        skip = 4 if '--efivar' in a else 0
        want = rec_size(bytes.fromhex(digits[skip * 2:skip * 2 + 16]) if len(digits) >= skip * 2 + 16 else b'') + skip
        if len(digits) != want * 2:
            print('--hex: need exactly %d bytes (%d hex digits), got %.1f bytes (%d hex digits)'
                  % (want, want * 2, len(digits) / 2, len(digits)))
            return 2
        raw = bytes.fromhex(digits)
    else:
        raw = open(a[0], 'rb').read()
    if '--efivar' in a:
        raw = raw[4:]
    if '--tail' in a:
        t = open(a[a.index('--tail') + 1], 'rb').read()
        raw = raw[:SIZE8] + (t[4:] if '--efivar' in a else t)
    if len(raw) < SIZE:
        print('short record: %d < %d' % (len(raw), SIZE))
        return 2
    d = decode(raw)
    if '--json' in a:
        print(json.dumps(d))
        return 0
    return report(d)


if __name__ == '__main__':
    sys.exit(main())
