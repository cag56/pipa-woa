# The PCIe0 BDF->SID table (PARF + 0x2000) must be written by firmware

Status: solved in UEFI image r13 (2026-12-03). The table is written on every boot by `PipaPcieDxe` step S9b and survives into Windows.

Claim labels: **[measured]** = read back from hardware (UEFI console or Windows log); **[inferred]** = reasoning, not measured on `pipa`.

## Summary

On SM8250 the PCIe controller translates the requester ID (bus/device/function, BDF) of each upstream transaction into an SMMU stream ID through a 256-entry hash table in the PARF block, at `PARF + 0x2000 .. PARF + 0x23FC`. Linux programs it in `qcom_pcie_config_sid_1_9_0()`. The stock `pipa` UEFI does not. On `pipa` the table holds **different non-zero garbage on every cold boot** [measured], so the endpoint's DMA would carry an unpredictable SID that matches none of the SMRs we create ([smmu-under-qhee.md](smmu-under-qhee.md)).

Image r13 writes the table the way Linux does: all 256 entries to 0, then entry `[0x15] = 0x01000100` (endpoint 01:00.0 -> SID `0x1C01`), with full readback.

## Background

- Entry format (Linux `pcie-qcom.c`, `qcom_pcie_config_sid_1_9_0()`): `BDF << 16 | (SID - 0x1C00) << 8 | next`, index = CRC8 of the big-endian BDF.
  - Root port BDF 00:00.0 -> index `0x00`, entry `0` (SID `0x1C00`).
  - Endpoint BDF 01:00.0 -> index `0x15`, entry `0x01000100` (SID `0x1C01`).
- `PARF_BDF_TO_SID_CFG` (`PARF + 0x2C00`) bit 0 = BYPASS. On `pipa` it reads 0, so the table is live [measured].
- **Reading PARF without its clocks hangs the SoC.** Every access is preceded by a GCC-only check that the PCIe0 GDSC is on and the four controller clocks (CFG_AHB, AUX, SLV_AXI, MSTR_AXI) are really enabled; hardware-controlled or FSM states do not count as "on". [design rule from earlier bring-up work; enforced in the code, not re-tested on purpose]

## Evidence

| Date | Image / tool | Table state | Label |
|---|---|---|---|
| 2026-12-03, boot 1 | r11-halt, S9b read only | CFG = 0, **256/256 entries non-zero**, `[0x00] = 0xAFC6D703`, `[0x15] = 0x0E12A005` (expected `0x01000100`). Verdict `BDF_OTHER`. | measured (read from the console by hand) |
| 2026-12-03, boot 2 | r12-halt, S9b read only | `[0x15] = 0x07022E04`: different from boot 1, so this is uninitialised SRAM, not a vendor table. | measured |
| 2026-12-03, boot 3 | win-r12, then Windows `pipasmmu bdfread` x3 | Three reads in one boot byte-identical: `BDF_OTHER`, 256 non-zero, `[0x00] = 0xBBC6D7CB`, `[0x15] = 0x0F16A805`, CFG 0, LTSSM `0x111`. Stable within a boot, random across boots. | measured |
| 2026-12-03, boot 4 | **win-r13**, S9b write | 257 writes, readback pass 1 and 2 OK, 0 mismatches. `[0x00] 0xAE67D703 -> 0`, `[0x15] 0x0232AA25 -> 0x01000100`. Then `S11 CREATED`, `SCAN 3 OK`. In Windows: `bdfread` x3 `BDF_OK`, the only non-zero entry is `[0x15] = 0x01000100`. **The table written by UEFI survives the start of Windows.** | measured |
| 2026-12-03, boot 5 | win-r13 + Wi-Fi driver | `[0x15] 0x0E06A805 -> 0x01000100`, `BDF_OK` in Windows; Wi-Fi works. | measured |
| 2026-12-04, boot 6 | win-r13 | gate file `bdf-last` = `BDF_OK` for the test boot; 62-minute Wi-Fi run passed. | measured |

## What r13 does (`PIPA_PCIE_BDF_WRITE=1`, `BdfWrite9b()`)

1. Runs only after S9 succeeded (GDSC, clocks, PHY and link brought up by our own steps), before the SMMU steps S10/S11.
2. Gates: clocks checked via GCC only (`BdfClocks()`), link checked via `PARF_LTSSM` (`(v & 0x13F) == 0x111`), endpoint Bus Master Enable still 0, so no device can issue DMA while the table changes.
3. Saves all 256 old values to RAM, writes 256 zeros, then `[0x15] = 0x01000100`, with `dsb sy` after every write.
4. Reads back all 256 entries and CFG. Any difference: the old values are written back, with their own readback, and the later steps (S10, S11, S12) refuse to run without `BDF_OK`.
5. CFG is never written. No root-port MSI register (DBI `0x820..0x828`) is touched.

The same logic, with a host-side model and tests, exists in the Windows driver `pipasmmu` (`bdf_core.c`); in practice only its read-only `bdfread` command was used on hardware.

## What fails without it

- With image win-r12 (routing created, table not written) the Wi-Fi driver was deliberately kept disabled. With garbage in the table the endpoint's DMA carries a SID that no SMR matches; with `sCR0.USFCFG = 1` that is a fault, and if the stray SID happened to hit another client's SMR it would be translated through a foreign context bank. [inferred; never provoked on purpose]
- Rule derived from this: on any boot without a `BDF_OK` table, the Wi-Fi service stays at `Start = 4`.

## Why Wi-Fi is not persistent

The table lives in PARF SRAM and is lost on power-off; the SMR/S2CR routing is lost too. Until both are written by something that runs on every boot from storage (flashed firmware, which this project deliberately does not do, or a Windows boot-start driver that runs before the Wi-Fi driver), the r13 image has to be loaded with `fastboot boot` on every Wi-Fi boot.

## Open questions

1. Whether a Windows boot-start driver could write the table early enough and safely (same registers, same clock gates). Code exists (`pipasmmu`), not tested on hardware.
2. Whether the table survives Modern Standby cycles with the PCIe link in low-power states (sleep with Wi-Fi not tested yet).

## References

- [smmu-under-qhee.md](smmu-under-qhee.md): the SMRs this table must match.
- [qcwlan-on-pipa.md](qcwlan-on-pipa.md): Windows-side procedure and results.
- Linux v7.1 `drivers/pci/controller/dwc/pcie-qcom.c`, `qcom_pcie_config_sid_1_9_0()`.
- Source: `uefi/` in this repository, `PipaPcieDxe.c`, `StepS9bBdfSid()`, `BdfWrite9b()`.
