# Routing PCIe0 (QCA6390) through the apps SMMU under the Qualcomm hypervisor

Status: working since 2026-12-03 (image r12, then r13). Applies to Xiaomi Pad 6 (`pipa`, SM8250-AC), retail TrustZone/hypervisor, Windows booted from a RAM-loaded UEFI image (`fastboot boot`).

Claim labels used below:
- **[measured]**: read back from hardware and shown on the UEFI console or in a Windows log.
- **[inferred]**: our reasoning from code, disassembly or other projects; not measured on `pipa`.

## Summary

Windows has no SMMU driver and no IORT on this platform, so nothing in the OS programs the apps SMMU for the Wi-Fi card. The card's DMA therefore has to be routed by firmware before Windows starts. Our UEFI DXE driver `PipaPcieDxe` does this at ReadyToBoot:

| Item | Value that works |
|---|---|
| Stream IDs | exactly `0x1C00` (root port) and `0x1C01` (endpoint 01:00.0), one SMR each |
| SMR mask | `0` (exact match only) |
| SMR index | the **lowest** index whose VALID bit is 0, never the last index (`NUMSMRG-1`) |
| S2CR | `TYPE = TRANS`, `CBNDX` = the context bank the firmware already uses for the display (SID `0x820`); on `pipa` this is **CB4** |
| Context bank | not written by us; read only, must have `SCTLR.M = 0` (translation disabled). Measured `SCTLR = 0xE0` |
| Write order | per SID: S2CR first, then SMR, each followed by `dsb sy`, then read both back |
| Result | `SMR[10] = 0x80001C00`, `SMR[11] = 0x80001C01`, `S2CR[10/11] = 0x00000004` [measured] |

A plain S2CR BYPASS does **not** work: the hypervisor turns it into FAULT. A SMR in the last index with a mask was silently dropped (see U1 below).

## Background

- SM8250 runs Qualcomm's hypervisor (QHEE) at EL2. HLOS (UEFI DXE, then Windows) runs at EL1 and its accesses to the apps SMMU (`0x15000000`, ARM SMMUv2) are trapped and filtered by the hypervisor. Writes that the hypervisor does not accept are dropped or rewritten without an error. [inferred from behaviour; consistent with Linux `arm-smmu-qcom.c`]
- Measured identity of the SMMU on `pipa` [measured, 2026-12-02 and 2026-12-03]: `sCR0 = 0x002F0406` (USFCFG = 1: unmatched streams fault), `ID0 = 0x4C017E57` (NUMSMRG = 87), `ID1 = 0x6000004A`, 10 valid SMRs present at ReadyToBoot, `CurrentEL = 1`.
- Register layout (non-EXIDS): `SMR[i]` at `0x15000800 + 4*i` (ID 15:0, MASK 30:16, VALID 31), `S2CR[i]` at `0x15000C00 + 4*i` (CBNDX 7:0, TYPE 17:16: 0 TRANS, 1 BYPASS, 2 FAULT).
- Linux on the same tablet routes these SIDs without trouble: it never writes S2CR BYPASS on Qualcomm parts (`qcom_smmu_cfg_probe()` detects that BYPASS reads back as FAULT and emulates bypass through a context bank with `M = 0`), and it allocates SMRs from the lowest free index with mask 0 for PCIe. [inferred from Linux v7.1 source]
- The vendor UEFI IOMMU driver in the same firmware (HALIOMMU, disassembled) also picks the lowest free SMR and its search loop stops at `NUMSMRG-1`, i.e. it never uses the last index. [inferred from disassembly]

## Evidence, in order

| Date | Image | What happened | Label |
|---|---|---|---|
| 2026-12-02 | D3f-halt **r7** (run "U1") | S11 tried `SMR[86] = 0x80011C00` (SID 0x1C00, mask 1, i.e. both SIDs) after first writing `S2CR[86]` = BYPASS/CB0. Readback: `SMR[86] = 0x00000000` (write ignored), `S2CR[86]` `0x000200FF -> 0x00020000` (BYPASS became FAULT, CBNDX field cleared). Code verdict `SMR REJECTED (0x1D)`, everything rolled back; S12 (ACPI) still OK. Link L0 after 13 ms, endpoint `17cb:1101` present. | measured (console photos, transcribed by hand) |
| 2026-12-03 | **r11**-halt (boot 1) | S0 to S10 OK, then the console stopped at `S11 SMMU bypass: start`. The first SMMU write is printed later in the code and never appeared, so no write was made: this was a **hang on a diagnostic read**, not a rejection. Which read hung is not proven. Suspects (new reads compared with r7): SCTLR/CBAR of other context banks (~60 %), registers of the display bank such as CBA2R, FSR, TCR, TTBR0 (~20 %), GICD_TYPER or the full S2CR scan (~15 %). | measured (hang point), inferred (cause) |
| 2026-12-03 | **r12**-halt (boot 2) | S11 reduced to the minimum: ID0, ID1, all SMR/S2CR, SCTLR of the display bank only, every access printed with a pause *before* it happens. Result `S11 CREATED`: `SMR[10] = 0x80001C00`, `SMR[11] = 0x80001C01`, `S2CR 0x000200FF -> 0x00000004` (TRANS, CB4), readback matches, `SCTLR(CB4) = 0xE0` (M = 0). 358 reads, 4 writes. S0 to S12 OK. | measured |
| 2026-12-03 | win-**r12** (boot 3) | Same S11 without HALT, Windows booted with no bugcheck. In Windows our read-only driver `pipasmmu` (`readmin`) read `SMR[10]/[11]` unchanged, `S2CR = 4`, `SCTLR = 0xE0`: **the mapping survives ExitBootServices**. | measured |
| 2026-12-03 | win-**r13** (boots 4, 5) | Same S11 plus the BDF->SID table write (see [bdf-sid-table.md](bdf-sid-table.md)). `CREATED`, final scan (`SCAN 3`) OK. Boot 5: first working Wi-Fi in Windows. | measured |
| 2026-12-04 | win-r13 (boot 6) | 62-minute stability run passed; gate file `smmu-ok` = OK for that boot. | measured |

## What r12/r13 do (verified in `PipaPcieDxe.c`, mode `PIPA_PCIE_SMMU_BYPASS=8`)

Per SID, first `0x1C00`, then `0x1C01` (`Route8()`):

1. Read `ID0`, `ID1`; they must equal what step S10 read earlier.
2. Scan all `SMR[i]` and `S2CR[i]`, `i = 0..N-1`. For the second SID, compare this scan with the first one: the entry written for 0x1C00 must still be exactly ours and no other valid entry may have changed (`R_SMMU_MOVED` otherwise).
3. If the SID is already covered by exactly one valid SMR whose S2CR is not FAULT, write nothing for it.
4. Find the display route: exactly one valid SMR covering SID `0x820` with S2CR TYPE TRANS. Its CBNDX is the bank to reuse. The bank must be a stage-1 bank inside the mapped window.
5. Read that bank's `SCTLR`; refuse if `M = 1`.
6. Pick the lowest free SMR index; refuse if it is `N-1`.
7. Write `S2CR[i] = CBNDX` (TRANS, all other bits 0), `dsb sy`, then `SMR[i] = 0x80000000 | SID` (mask 0), `dsb sy`.
8. Read both back. SMR must be exact, `S2CR & 0x300FF` must equal the bank. Any mismatch after a write rolls back both SIDs (second SID first: old SMR, then old S2CR, with readback).

With `PIPA_PCIE_SMMU8_WIN=1` (r12w/r13) a third full SMR/S2CR scan runs after both pairs (`FinalScan8()`), and the ACPI step S12 (PCI0 SSDT) only runs if both SIDs were created and that scan is clean. No context-bank register, no GR1 register and no GICD register is touched in this mode.

Why reuse the display bank instead of programming our own: it already exists, is already trusted by the hypervisor, and has `M = 0`, so transactions routed to it are not translated. The card then DMAs with physical addresses, which is what the Windows driver expects because Windows itself does no DMA remapping here. [inferred; the result is measured, the hypervisor's internal reasoning is not]

## What failed and why

- **S2CR BYPASS** is converted to FAULT by the hypervisor [measured, U1]. This matches the known Qualcomm quirk handled in Linux `arm-smmu-qcom.c`. Bypass has to be emulated by `TRANS` to a context bank with `M = 0`.
- **SMR[86] with mask 1** was dropped [measured, U1]. r7 differed from the working r12 in three ways at once: last index (86 = `NUMSMRG-1`), mask 1 instead of two exact entries, and the order "S2CR BYPASS, then SMR". r12 changed all three, so which one caused the rejection is **not isolated**. Main hypothesis: the hypervisor reserves the last index (the vendor IOMMU driver never uses it) [inferred]. Linux shows that non-zero masks are accepted in general (other clients use masks such as 0x400), but only for SID sets the hypervisor expects [inferred].
- **r11 hang**: too many diagnostic reads of registers we do not own. Lesson applied in r12: read only what the routing needs, and print each access before making it.
- **r8/r9/r10 variants** (own context bank, CB first, then SMR, then S2CR) were built and reviewed but never booted after r12 worked; they are not evidence either way.

## Known side effects and risks

- The reused bank has `SCTLR = 0xE0`: `CFRE | CFIE | CFCFG`. With `CFCFG = 1` (stall on fault) and `HUPCF = 0`, a fault caused by the card would stall the whole bank, which is shared with the display. The expected symptom is a frozen screen without a bugcheck. Not observed so far. [inferred]
- `CBA2R.VA64` of that bank is not read (the r11 lesson). If the bank were 32-bit only, DMA above 4 GiB would fault; about 6 of 8 GiB of RAM lie above 4 GiB. Windows' `readmin` reports this as code `0x30` (`VA64_UNKNOWN`). Boots 5 and 6 ran without any fault, but DMA above 4 GiB is not proven. [measured: no fault seen; unknown: VA64]
- The mapping lives only in SMMU registers. A power-off loses it, so the UEFI image must be `fastboot boot`-ed on every Wi-Fi boot.

## Open questions

1. Which of index `N-1`, mask 1 or write order caused the U1 rejection.
2. `CBA2R.VA64` and FSR of CB4 during Wi-Fi traffic (reading them is what hung r11; needs a safer method).
3. Whether the routing survives Modern Standby with Wi-Fi active (sleep with Wi-Fi has not been tested).
4. Whether the routing could be done from a Windows driver instead of UEFI (same EL1 path, so it should be accepted; it would have to run before the Wi-Fi driver starts). [inferred]

## References

- [bdf-sid-table.md](bdf-sid-table.md): which SID the endpoint actually carries.
- [msi-gic-frame.md](msi-gic-frame.md): interrupt delivery for the same card.
- [qcwlan-on-pipa.md](qcwlan-on-pipa.md): the Windows side and the boot 5/6 results.
- Linux v7.1: `drivers/iommu/arm/arm-smmu/arm-smmu.c`, `arm-smmu-qcom.c` (`qcom_smmu_cfg_probe`).
- Source: `uefi/` in this repository, `PipaPcieDxe.c`, functions `Route8()`, `FinalScan8()`, `StepS11SmmuPair()`.
