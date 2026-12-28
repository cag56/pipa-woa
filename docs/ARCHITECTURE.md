# Architecture

[Back to the README](../README.md)

```mermaid
flowchart TD
    FB["fastboot boot (image in RAM, nothing flashed)"] --> UEFI
    subgraph UEFI["UEFI: community base image + our DXE modules"]
        RTC["PipaRtcInfoDxe / PipaRtcTimeDxe<br/>RTC time"]
        VREG["PipaVregDxe<br/>RPMh vote for the Wi-Fi/BT rail"]
        PCIE["PipaPcieDxe (r13)<br/>PCIe0 link, SMMU routing,<br/>BDF→SID table, SSDT PIPAPCI0"]
        MADT["MADT: GIC MSI frame"]
    end
    UEFI --> ACPI["ACPI: DSDT + SSDT PIPAPCI0 + MCFG"]
    ACPI --> PEP["pipapep (PEP)<br/>CPU perf, thermal, BT UART clock"]
    ACPI --> TOUCH["pipaprobe<br/>touch / pen (NT36532)"]
    ACPI --> BL["pipabl<br/>backlight KTZ8866"]
    ACPI --> USB["INF-only USB packages<br/>hub, HID, tethering; storage not tested"]
    ACPI --> PMICEXT["PMIC extension device<br/>qcpmicext8250"]
    PMICEXT --> CHG["pipachg<br/>upper filter on the PMIC extension<br/>device: FA0/FD0 input-limit path"]
    CHG --> BATT["qcbattmngr<br/>battery manager, charge path"]
    PCIE --> WLAN["qcwlan6800 (Qualcomm, not included)<br/>Wi-Fi QCA6390"]
    PEP --> BT["Qualcomm BT UART stack (not included)<br/>Bluetooth QCA6390"]
    PEP -.modules, off by default.-> MOD[".25 RPMh read · .26 TSENS cap · .27 EPSS"]
    ACPI --> AUDIO["pipa-audio<br/>starts the ADSP, speakers (4x AW88261), microphone"]
    ACPI --> SENS["pipa-sensors<br/>starts the SLPI: motion and light sensors"]
    PEP -.vote by hand.-> DDR["fast memory, 2736 MHz"]
    GPU["GPU driver Adreno650, started by hand<br/>+ DXVK (Direct3D 11) + Turnip (Vulkan)"] -.replaces Basic Display for one session.-> SCREEN["screen"]
    UEFI --> BASIC["Microsoft Basic Display"] --> SCREEN
    RAUTO["radio-auto (scheduled task)<br/>gates, then BT, then Wi-Fi"] -.starts.-> BT
    RAUTO -.starts, behind gates.-> WLAN
    WINTOOLS["pipasmmu (Windows)<br/>SMMU / BDF read-back gate"] -.checks.-> PCIE
```

## How the main parts work

Each point below is backed by a log or report from this project; where something is not proven yet, it says so.

- **Wi-Fi brought up from UEFI, under the Qualcomm hypervisor.** On SM8250 the apps SMMU is owned by the hypervisor
  (QHEE), and Windows has no driver that routes the PCIe stream IDs. Our `PipaPcieDxe` does it before Windows starts:
  exact stream IDs 0x1C00/0x1C01 with mask 0 in the lowest free SMR entries, S2CR pointing to the existing display
  context bank with translation off. A plain bypass entry is rejected by the hypervisor (measured: the write is rolled
  back and the entry turns into FAULT). It also writes the PCIe wrapper's BDF→SID table, which holds random data after
  every cold boot, and adds a GIC MSI frame to the MADT so that Windows gives the card 16 MSI vectors. Result: boot 6,
  60+ minutes of Wi-Fi with zero WHEA errors.
  [smmu-under-qhee](findings/smmu-under-qhee.md) · [bdf-sid-table](findings/bdf-sid-table.md) ·
  [msi-gic-frame](findings/msi-gic-frame.md)
- **Clean shutdown and restart.** Windows' kernel reset path clashed with the hypervisor and ended every shutdown in a
  blue screen (0xA0). A changed boot-time patch in our UEFI image fixed it (2026-12-19).
- **Own PEP with switchable modules.** A small PEP of our own; every new module (RPMh read, TSENS cap, EPSS) ships disabled and is turned on by its own switch for a test boot.
  [pep](findings/pep.md)
- **Modern Standby** works on the daily image: the tablet enters and resumes from it. Deep platform idle (DRIPS) has
  not been reached, and sleep with Wi-Fi is not tested.
- **Bluetooth A2DP** at 3 Mbaud on the shared QCA6390, **together with Wi-Fi**: boot 6 ran 60+ minutes of Wi-Fi with A2DP headphones connected (maintainer observation); boot 5 played YouTube over Wi-Fi with Bluetooth A2DP audio.
- **A safety process built for a device without a recovery console.** One risky change per boot; every Windows
  payload is staged with a dry run, a review and checksums; every test boot has written PASS criteria and an analyser
  that turns the collected logs into PASS / FAIL / INCOMPLETE ([tools/analysers](../tools/analysers/),
  [docs/SAFETY.md](SAFETY.md)).

## Repository layout

| Path | Contents | Licence |
|---|---|---|
| [docs/](./) | [index](README.md), status log, findings, roadmap, safety rules, building notes, boot reports | CC BY 4.0 |
| [.github/](../.github/) | CI workflows, issue and pull request templates | MIT |
| [CHANGELOG.md](../CHANGELOG.md), [CONTRIBUTING.md](../CONTRIBUTING.md), [SECURITY.md](../SECURITY.md) | release history, how to contribute, what never to post | MIT |
| [drivers/](../drivers/) | Our Windows drivers: `pipaprobe` (touch, pen), `pipapep` (power), `pipabl` (backlight), `pipachg` (charging), `pipasmmu`, INF-only USB packages, and the replaced `pipaaw` and `pipadsp` | MIT |
| [drivers/pipa-audio](../drivers/pipa-audio/), [drivers/pipa-sensors](../drivers/pipa-sensors/), [drivers/pipa-common](../drivers/pipa-common/) | Sound and sensors; origin in [THIRD_PARTY.md](../THIRD_PARTY.md) | BSD-2-Clause-Patent |
| [gpu/](../gpu/) | GPU: patches, our files, build scripts, and a script that fetches the public base | AGPL-3.0-or-later |
| [drivers/pipadod](../drivers/pipadod/) | display-only WDDM driver, fork of the Microsoft KMDOD sample | MS-PL |
| [uefi/](../uefi/) | our DXE modules (`PipaRtcPkg`), image patch tools, tests | MIT |
| [acpi/](../acpi/) | our SSDT sources (PCIe0) | MIT |
| [tools/](../tools/) | Windows-side helpers (battery via IOCTL, BT HCI test, CPU temperature, Wi-Fi/BT autostart in [tools/windows/autostart](../tools/windows/autostart/)) and Linux-side analysers | MIT |
| [THIRD_PARTY.md](../THIRD_PARTY.md) | Where every part comes from, and its licence | |
| [tools/gpuprobe](../tools/gpuprobe/) | GPU (Adreno 650) bring-up probe with vendored UniXNU sources | BSD-2-Clause-Patent |

Not in this repository, on purpose: any Qualcomm, Xiaomi or Microsoft binary (firmware, drivers, UEFI images), our own
built or signed drivers, signing certificates, the tablet's DSDT, and code from others whose licence is unclear.

## Glossary

| Term | Meaning |
|---|---|
| **PEP** | Platform Extension Plugin: the Windows component that owns SoC clocks, rails and performance states for the power framework. Ours is `pipapep`. |
| **QHEE** | Qualcomm Hypervisor Execution Environment: the hypervisor that owns the apps SMMU on SM8250, so Windows cannot program stream IDs itself. |
| **SMMU** | System MMU (ARM MMU-500): translates and isolates DMA addresses of devices such as the Wi-Fi card. |
| **BDF→SID** | Mapping of a PCIe Bus/Device/Function to an SMMU Stream ID, held in a table in the PCIe wrapper; it is random after every cold boot until our UEFI writes it. |
| **DRIPS** | Deepest Runtime Idle Platform State: the lowest-power state of Windows Modern Standby; not reached on this device yet. |
| **ADSP, SLPI** | Two signal processors in the chip: the ADSP handles sound, the SLPI handles the sensors. Each needs its own firmware, started through TrustZone. |
| **GMU** | The small processor that switches the GPU's power and clocks. |
| **Zap shader** | A signed piece of GPU code that takes the GPU out of secure mode. |
| **Turnip, DXVK** | Turnip is the open Vulkan driver for Adreno GPUs in Mesa; DXVK translates Direct3D to Vulkan. |
| **ESP** | EFI System Partition: the small FAT partition where UEFI keeps files (here, the RTC offset file). |
| **fastboot boot** | Starts an image directly from RAM over USB without writing it to storage; the image disappears at power-off. |

The maintainer's test logs use short names for helper scripts (for example `k1`..`k4` for numbered Windows-side check
scripts). They are explained in [docs/README.md](README.md#jargon).

## Licences in detail

The full list, part by part, is in [THIRD_PARTY.md](../THIRD_PARTY.md).

| Part | Licence |
|---|---|
| Code (drivers/, uefi/, acpi/, tools/), except the rows below | MIT, Copyright (c) 2026 cag56. See [LICENSE](../LICENSE) |
| [drivers/pipa-audio](../drivers/pipa-audio/), [drivers/pipa-sensors](../drivers/pipa-sensors/), [drivers/pipa-common](../drivers/pipa-common/) | BSD-2-Clause-Patent (derived work, origin in [THIRD_PARTY.md](../THIRD_PARTY.md)) |
| [gpu/](../gpu/) | AGPL-3.0-or-later |
| Documentation (docs/) | CC BY 4.0. See [docs/LICENSE](LICENSE) |
| [drivers/pipadod](../drivers/pipadod/) | MS-PL (derived from the Microsoft KMDOD sample). See [drivers/pipadod/LICENSE](../drivers/pipadod/LICENSE) and `NOTICE` |
| [tools/gpuprobe](../tools/gpuprobe/) | BSD-2-Clause-Patent, plus vendored third-party sources in `vendor/unixnu/` that keep their own `LICENSE` and authorship (UniXNU contributors). See [tools/gpuprobe/LICENSE](../tools/gpuprobe/LICENSE) and `NOTICE` |
| Qualcomm, Xiaomi and Microsoft binaries (firmware, BSP drivers, UEFI images) | **Not included** and not covered by these licences |

- Third-party code that we only link to is not covered by these licences and is not distributed here. Files you generate
  from GPL sources (for example `uefi/tools/genphy.py` output) keep the licence of their source.
- "Xiaomi", "Snapdragon", "Qualcomm" and "Windows" are trademarks of their owners; this project is not affiliated
  with any of them.
