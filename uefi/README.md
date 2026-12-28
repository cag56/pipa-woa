# uefi: DXE modules and image tools for pipa

Our additions to a community [Mu-Silicium](https://github.com/Project-Silicium/Mu-Silicium) UEFI build for the Xiaomi
Pad 6. The base image is patched in binary form (`tools/w2patch.py`); the firmware itself is not rebuilt and not
distributed here. Build steps: [../docs/BUILDING.md](../docs/BUILDING.md).

| Image | Adds | State |
|---|---|---|
| A | MCFG (segment 0, ECAM 0x60000000, buses 0-1) as a new RAW section of the `AcpiTables` FFS; no IORT | superseded |
| B | A + `PipaRtcInfoDxe` | superseded |
| C | B + `PipaRtcTimeDxe` | superseded |
| D1 | C + GIC MSI frame in the MADT (`tools/madt_msi.py`): base 0x17A10000, SPI base 0x320, count 0x60 | superseded |
| **D2** | D1 + `PipaVregDxe` | **daily image** |
| **win-r13** | D2 + `PipaPcieDxe` r13 (PCIe0, SMMU route, BDF→SID table, SSDT `PIPAPCI0`) | **Wi-Fi image** (boots 4-6) |

## Modules (`PipaRtcPkg/`)

- **PipaRtcInfoDxe** sets the Qualcomm `RTCInfo` variable (GUID 882f8c2b-9646-435f-8de5-f208ff80c1bd, 12 bytes,
  NV|BS|RT) that the Windows PMIC driver uses for the ACPI time device. Source: `\EFI\pipa\RTCInfo.bin` on a FAT
  volume (12 bytes, or 12 + CRC32), else an optional baked default. It never touches the PMIC. Diagnostics: volatile
  variable `PipaRtcInfoStatus`.
- **PipaRtcTimeDxe** (runtime): `gRT->GetTime` from the PM8150 RTC (SPMI arbiter v5, observer channel, read once)
  plus the `RTCInfo` offset, UTC, advanced with the generic timer; falls back to the original `GetTime`.
- **PipaVregDxe**: at ReadyToBoot one RPMh ACTIVE vote from APPS DRV2 for cmd-db `ldoa16` (3024 mV, HPM, enable),
  through the image's own RpmhDxe/CmdDbDxe protocols (`PipaQcomRpmh.h` describes only the interop layout). This rail
  feeds the QCA6390; with it Bluetooth range went from about 1 m to more than 5 m. Kill switch: file
  `\EFI\pipa\vreg-off`. `-D PIPA_VREG_DRY=1` builds a twin that only reports and never votes.
- **PipaPcieDxe**: PCIe0 bring-up following the Linux sequence (GDSC, rails, clocks, PHY init, link training Gen2 x1),
  then, in steps S9-S12, the SMMU stream routing for SIDs 0x1C00/0x1C01, the BDF→SID table of the PCIe wrapper, and
  the SSDT `PIPAPCI0`. Each step prints to the screen and stops cleanly on an unexpected value. Findings:
  [smmu-under-qhee](../docs/findings/smmu-under-qhee.md), [bdf-sid-table](../docs/findings/bdf-sid-table.md),
  [msi-gic-frame](../docs/findings/msi-gic-frame.md).
  `PipaPciePhyTbl.h` (PHY init values from Linux, GPL-2.0) is generated with `tools/genphy.py` and not shipped.

## Tools

| Tool | Purpose |
|---|---|
| `tools/w2patch.py` | insert DXE FFS files / ACPI tables into the base image, rebuild the boot header |
| `tools/madt_msi.py` | add a GIC MSI frame structure to an APIC table |
| `tools/acpicheck.py` | extract and compare ACPI tables of images |
| `tools/fvparse.py` | list firmware volumes and files |
| `tools/check_vote.py` | check that the dry `PipaVregDxe` contains no vote call |
| `tools/genphy.py` | generate `PipaPciePhyTbl.h` from a Linux tree |
| `tools/pciestatus.py`, `pciestatus.ps1`, `vregstatus.py` | decode the modules' status variables |

Tests: `tests/timeconv-test.sh` (date conversion), `tests/qemu-*.sh` (the RTC modules in QEMU/AAVMF), `tools/tests/test_fvparse.py`, `test_madt_msi.py`, `test_check_vote.py`, `test_vregstatus.py` (stdlib `unittest`, no image needed).

Images are started with `fastboot boot` only. Never flash them.
