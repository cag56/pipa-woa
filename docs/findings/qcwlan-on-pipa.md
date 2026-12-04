# Wi-Fi (QCA6390) in Windows on pipa

Status: **works, not persistent.** First connection in boot 5 (2026-12-03); 62-minute stability run passed in boot 6 (2026-12-04). Every Wi-Fi boot needs the UEFI image r13 loaded with `fastboot boot`.

Claim labels: **[measured]** = Windows logs or hardware readback; **[reported]** = observed by the maintainer on screen, no log; **[inferred]** = reasoning, not measured on `pipa`.

## Summary

| Item | Value |
|---|---|
| Chip | Qualcomm QCA6390 (Wi-Fi 6), `PCI\VEN_17CB&DEV_1101&SUBSYS_010817CB&REV_01` |
| Bus | PCIe0, Gen2 x1, root port `17cb:010b`, link in L0 about 13 ms after PERST# release |
| Windows driver | `qcwlan6800` 1.0.2160 (Qualcomm, WHQL-signed, from the existing Windows-on-ARM driver ecosystem for SC8180X). **Not included in this repository**, and not modified: its INF already matches `pipa`'s SUBSYS/REV. |
| Firmware/BDF | from the same driver package (the default board file of a laptop platform); a `pipa` board file taken from linux-firmware `board-2.bin` (board id 0xff) is prepared but not used yet |
| Interrupts | 16 MSI through a GIC MSI Frame, see [msi-gic-frame.md](msi-gic-frame.md) |
| DMA | identity routing through the apps SMMU, see [smmu-under-qhee.md](smmu-under-qhee.md) and [bdf-sid-table.md](bdf-sid-table.md) |
| Power rails | RPMh votes from our UEFI DXE drivers: `ldoa5`, `ldoa9` (PCIe PHY), `smpa4/5/6`, `smpc8` (QCA6390) in `PipaPcieDxe` step S1; `ldoa16` (L16A, 3.024 V, QCA6390 `vddasd`) in `PipaVregDxe` |
| WLAN_EN | GPIO 20 driven high, then at least 160 ms before PERST# (GPIO 79) is released, as in Linux |

## What the stock firmware lacks

The vendor UEFI that Mu-Silicium-based images inherit leaves PCIe0 completely off. Windows also has no SMMU driver, no IORT and no PCIe power/PHY driver for this SoC in our setup. Everything below is therefore done in UEFI before ExitBootServices by `PipaPcieDxe`, following Linux v7.1 (`pcie-qcom.c`, `phy-qcom-qmp-pcie.c`, `pcie-designware-host.c`, `pwrseq-qcom-wcn.c`):

| Step | Action |
|---|---|
| S0 | map MMIO, read-only snapshot |
| S1 | one RPMh ACTIVE command set for the PHY and QCA6390 rails |
| S2 | TLMM: PERST# low, CLKREQ#, WAKE# |
| S3 | PCIe0 GDSC on, aux 19.2 MHz / refgen 100 MHz, branch clocks |
| S4-S5 | controller and PHY reset, PARF init, QMP PHY table, wait for PHYSTATUS (measured ready after 801 us on 2026-12-01) |
| S6-S8 | WLAN_EN high + 60 ms, then >= 100 ms, PERST# release, DBI root-port setup, LTSSM, wait for data link up |
| S9 | iATU for bus 1, read the endpoint ID; S9b writes the BDF->SID table (r13) |
| S10-S11 | SMMU audit, then SMR/S2CR routing for SIDs 0x1C00/0x1C01 |
| S12 | install SSDT `PIPAPCI0` (PCI0 host bridge for Windows, `_CCA = 0`) and patch FADT OemId so Windows' PCI driver accepts the bridge; only if S9 and S11 succeeded |

Each step prints to the UEFI console before and after it runs and updates a volatile UEFI variable; nothing is written to any disk or to the ESP.

## The install gate (why the service stays disabled on disk)

The Wi-Fi driver does not know whether the current boot has a valid SMMU route and BDF table. If it starts on a boot from any other image, its DMA faults (and the fault can stall the display context bank, see the SMMU finding). So:

- On disk, service `qcwlan` is always `Start = 4` (disabled).
- In a Wi-Fi boot, a script first checks the gates from Windows with our read-only driver `pipasmmu`: `readmin` (SMR/S2CR present, bank `M = 0`) and `bdfread` (`BDF_OK`), and writes a per-boot marker.
- Only then: `pnputil /disable-device` on the card -> `Start = 3` -> `pnputil /enable-device`; the driver starts; within about 2 minutes the script writes `Start = 4` back to the registry while the driver keeps running.
- Before shutdown, a final check that `Start = 4` is on disk (twice), then `shutdown /s /t 0`. A 30-minute safety shutdown timer is armed at start and cancelled by hand only if the screen is alive.
- After a forced power-off or a bugcheck, the next boot uses the plain D2 image and a script that re-asserts `Start = 4` first.

## Evidence

| Date | Boot / image | Result | Label |
|---|---|---|---|
| 2026-12-01 | D3a/D3b/D3c ladder (halt images) | rails, clocks, PHY, link Gen2 x1 L0, root port `17cb:010b` | measured |
| 2026-12-02 | U1 (r7, halt) | endpoint `17cb:1101`, SUBSYS `010817CB`, REV 01, class `0x028000`, BAR0 present, MSI 32 vectors 32-bit, no MSI-X; SMMU route rejected | measured |
| 2026-12-03 | boots 1-4 (r11, r12, win-r12, win-r13) | SMMU route created, survives into Windows; BDF table written and survives (details in the linked findings) | measured |
| 2026-12-03 | **boot 5**, win-r13 + driver install | Windows lists networks, connects to an access point, gets DHCP, browser works [reported]. Logs: driver running 7 min 20 s, connected 4 min 27 s, device started in 1.7 s, Problem 0, **16 MSI**, WHEA 0, bugcheck 0, no new dumps, no Wi-Fi driver errors in the event logs, heartbeat 265 lines with largest gap 2.18 s, clean shutdown with `Start = 4` [measured]. NCSI recorded internet access; an early "no internet" symptom was not confirmed by the logs. | measured / reported |
| 2026-12-04 | **boot 6**, win-r13, stability run | **PASS on all 11 criteria** (below). | measured |

### Boot 6 criteria and results

| Criterion | Result |
|---|---|
| Duration >= 60 min (from driver start to final script) | 1 h 02 min 17 s |
| Heartbeat without gaps > 5 s | 1933 lines, largest gap 2.27 s |
| Network probe (HTTP request every 30 s) >= 95 % OK | 127 of 127 OK (100 %), covering 1 h 03 min |
| No WHEA records | 0 |
| No new crash dumps | none (same list at start and end) |
| Driver RUNNING in all periodic checks | 4 of 4 rounds RUNNING |
| Charger connected, battery within limits | cable present throughout, 32-33 % |
| No STOP from the guard scripts | none |
| Wi-Fi connected and gates OK | WLAN-AutoConfig event 8001 (connected); `smmu-ok` and `bdf-last` both OK for this boot |
| `Start = 4` confirmed twice before shutdown | yes, also verified in the offline SYSTEM hive afterwards |
| Clean shutdown | event 1074 then 6006; no 41/6008 |

The test included idle, browsing and video, a large download, and one manual disconnect/reconnect. The ETW trace (kernel PnP, NDIS, PCI providers) covering the run lost no events or buffers.

## Why it is not persistent

The SMMU routing and the BDF->SID table live in volatile hardware state that is lost on power-off, and the image that writes them is loaded into RAM only (`fastboot boot`, nothing is flashed). A normal boot from the stock firmware path would not have PCIe0 at all. Making Wi-Fi persistent needs either a boot-start Windows driver that performs the same writes before the Wi-Fi driver loads, or permanent firmware, which this project does not flash. See `docs/ROADMAP.md`.

## Not verified yet

- Sleep (Modern Standby) with Wi-Fi active, and resume.
- Re-enabling the driver after `Start = 4` in a later boot without a fresh image (by design it must not start without gates).
- DMA above 4 GiB (bank VA64 unknown, see the SMMU finding).
- Range and throughput with the laptop board file versus the `pipa` board file; 2.4 and 5 GHz separately.
- The driver's own WPP trace (no decoder available).

## References

- [smmu-under-qhee.md](smmu-under-qhee.md), [bdf-sid-table.md](bdf-sid-table.md), [msi-gic-frame.md](msi-gic-frame.md).
- Boot reports: `docs/boot-reports/`.
- Linux: `drivers/net/wireless/ath/ath11k/pci.c` (QCA6390 can run with a single MSI; DMA mask 36 bit streaming, 32 bit coherent).
- Source: `uefi/` (`PipaPcieDxe`, `PipaVregDxe`) and the `pipasmmu` diagnostic driver in this repository.
