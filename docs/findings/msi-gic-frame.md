# MSI for PCIe0 through a GIC MSI Frame in the MADT

Status: working. Added in UEFI image D1 (2026-12-01); Windows assigned 16 MSI messages to the Wi-Fi card in boots 5 and 6 (2026-12-03, 2026-12-04).

Claim labels: **[measured]** = hardware readback or Windows log; **[inferred]** = reasoning, not measured on `pipa`.

## Summary

SM8250 has a GICv3 without an ITS, and the stock `pipa` MADT has only GICC (8), GICD and GICR entries. Windows therefore had no way to deliver PCIe MSIs. We append one **Generic MSI Frame** structure (MADT type `0x0D`) to the firmware's static MADT:

| Field | Value |
|---|---|
| Base address | `0x17A10000` |
| Doorbell (base + 0x40, SETSPI_NSR) | `0x17A10040`, below 4 GiB |
| Flags | `1` (SPI Count/Base select) |
| SPI Base | `0x320` |
| SPI Count | `0x60` (INTID `0x320..0x37F`) |

The DesignWare controller's internal MSI receiver (iMSI-RX, DBI `0x820..0x828`) is never programmed, so endpoint MSI writes pass through to the GIC frame.

## Background and choice of values

- The downstream device tree embedded in the vendor UEFI image describes `qcom,pcie{0,1,2}_msi@17a10040` (`compatible = "qcom,pci-msi"`, `msi-controller`). The GIC distributor occupies `0x17A00000..0x17A0FFFF`, so `0x17A10040` is a separate page with the doorbell at +0x40. Most likely this is the GIC-600 alias page where +0x40 = `GICD_SETSPI_NSR`. [measured address from DT; inferred meaning]
- A Surface Pro X (SC8180X) MADT uses the same frame base `0x17A10000`, Flags 1, SPI Base `0x340`, Count `0x80`. [measured from that public table]
- We did not copy the Surface range: `0x340..0x3BF` does not cover the downstream pcie0 MSI range and overlaps SMMU context interrupts listed in the Kona IORT. On `pipa`, the live Linux DT's highest SPI is 727 (INTID `0x2F7`), nothing uses SPIs `0x300..0x39F`, and the downstream DT reserves INTID up to `0x37F` for pcie0..2 MSIs, which also proves the GICD has at least `0x380` lines. Hence base `0x320`, count `0x60`. [measured from DT; choice is ours]
- `Flags = 1` is required: the alias page has no valid MSI_TYPER at +0x8, so the SPI range must come from the table. [inferred]

## What we did

- `tools/madt_msi.py` appends the 24-byte structure `0D 18 0000 | id 0 | base 0x17A10000 | flags 1 | count 0x60 | base 0x320`, updates the MADT length (724 -> 748 bytes) and checksum.
- `tools/w2patch.py --acpi-replace` replaces the RAW `APIC` section in the firmware volume; `tools/acpicheck.py --expect-changed APIC` verifies that only APIC changed (all other FFS files, DTB, SEC and `uefiplat.cfg` byte-identical).
- `iasl -d` of the result shows `Generic MSI Frame ... Select SPI: 1, SPI Count 0060, SPI Base 0320`.
- Image lineage: C (RTC) -> **D1 (+ MSI Frame)** -> D2 (+ L16A vote) -> D3 series (PCIe0 bring-up) -> r13.

## Evidence

| Date | Source | Observation | Label |
|---|---|---|---|
| 2026-12-02 | D3f-halt r7 console | Endpoint MSI capability at `0x50`, MsgCtl `0x010A`: Multiple Message Capable = 5 (**32 vectors**), 64-bit address **not** supported, per-vector masking supported. No MSI-X. | measured |
| 2026-12-03 | r12-halt console | Same MSI capability: 32 vectors, 64-bit = 0, no MSI-X. A 32-bit-only MSI is fine because the doorbell is below 4 GiB. | measured |
| 2026-12-03 | boot 5, Windows logs | The Wi-Fi card got **16 MSI messages** (`MessageCount 0x10`, flags LATCHED + MESSAGE), not INTx. The Wi-Fi driver's INF caps the request at 16 (`MessageNumberLimit = 16`). Driver ran 7 min 20 s with no WHEA record and no bugcheck. | measured |
| 2026-12-04 | boot 6, resource map | Device `NTPNP_PCI0001`: MSI, 16 messages, flags `0x3`; 62-minute Wi-Fi run with traffic, WHEA 0. | measured |

Traffic over 62 minutes without driver errors means interrupts are being delivered. Whether all 16 vectors fire, and which GSIVs Windows chose, are not visible in the logs we collect. [inferred: delivery works; unknown: per-vector use]

## What failed or is not done

- Nothing failed in this part. A frame at the wrong address would only have shown up when a device first sent an MSI; D1 was booted daily before PCIe0 existed, so the frame itself was harmless.
- An earlier plan proposed the Surface range (`0x340`, count 128); rejected for the overlap reasons above before any boot.
- No custom MSI diagnostic driver was built; the decision was to rely on built-in Windows information only.

## Open questions

1. Which INTIDs inside `0x320..0x37F` Windows assigned, and whether all 16 vectors are used by the driver.
2. Behaviour across Modern Standby with Wi-Fi on.
3. Whether other PCIe controllers (none are wired to devices on `pipa` as far as we know) would need separate frames.

## References

- [qcwlan-on-pipa.md](qcwlan-on-pipa.md): the device that uses these MSIs.
- [smmu-under-qhee.md](smmu-under-qhee.md): MSI writes are upstream transactions of SID `0x1C01` too.
- ACPI 6.x, MADT "GIC MSI Frame Structure" (type 0x0D).
- Source: `uefi/tools/madt_msi.py`, `uefi/acpi/` in this repository.
