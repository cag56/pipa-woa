# pipa-woa: Windows 11 ARM64 on the Xiaomi Pad 6

Windows 11 for ARM on the Xiaomi Pad 6 (`pipa`, Snapdragon 870 / SM8250), with our own UEFI modules, ACPI tables and
drivers. Windows is started from a computer with `fastboot boot`: the start image lives in memory and is never flashed.

Pen, speakers, touch, Wi-Fi, Bluetooth headphones and charging work, and the microphone has passed a short test. The GPU
draws the Windows desktop too, but it has to be started by hand and is not ready for daily use. There are
no ready-made drivers and no installer yet: this is code and documents, [at your own risk](#risks).

## Status

In Windows, on one tablet. The date in each line is the day of the test that shows it.

### Works

| Part | Date | What was seen |
|---|---|---|
| **Pen** (Xiaomi Smart Pen 2) | 2026-12-16 | Draws, with pressure and buttons. Palm rejection is off. [Report](docs/boot-reports/pen.md) |
| **Speakers** | 2026-12-17 | All four, clean up to 100 % by ear, with test tone and music. Still clean on 2026-12-28. [Report](docs/boot-reports/sound.md) |
| **Microphone** | 2026-12-20 | One short test: a 10-second recording was audible and normal. Off by default. [Report](docs/boot-reports/microphone.md) |
| Touch | 2026-12-28 | Multi-touch; the touch keyboard opens on a tap |
| Wi-Fi | 2026-12-28 | Wi-Fi client and mobile hotspot: works (checked by the owner). The client starts by itself. Needs our UEFI image and a Qualcomm driver that is not included |
| Bluetooth headphones (A2DP) | 2026-12-04 | More than 60 minutes together with Wi-Fi. The radio starts by itself, last checked on 2026-12-26 |
| Automatic rotation | 2026-12-28 | **Only while the GPU driver runs**; without it, no. [Report](docs/boot-reports/sensors.md) |
| Light sensor | 2026-12-26 | One test: 135 readings from 0 to 4361 lux |
| Accelerometer, gyroscope | 2026-12-25 | Live data |
| Windows brightness slider | 2026-12-25 | **Only with the GPU driver**, tried in one session. Otherwise a script sets the brightness |
| Charging | 2026-12-05 | 5 V, input limit about 14 W; 9.8 W measured into the battery for 10 minutes. [Report](docs/boot-reports/a3.md) |
| Battery readings | 2026-12-28 | Level and temperature; voltage and current were checked on 2026-12-05 |
| Clock without a network | 2026-12-17 | Correct at start. If the clock chip loses its count, a file must be rewritten by hand (last needed after 2026-12-06) |
| Power and volume buttons | 2026-12-03 | Checked by the maintainer |
| USB host | 2026-12-17 | Keyboard (2026-12-17), phone tethering (2026-11-29), hub (November) |
| GPU: desktop, Explorer, Edge, Store, Settings, Notepad | 2026-12-28 | **Started by hand for one session, not for daily use.** x64 and x86 only with test programs. [Report](docs/boot-reports/gpu.md) |
| Processor speed | 2026-12-04 | All cores reach their maximum, with a temperature limiter |
| Shutdown and restart | 2026-12-28 | Without a blue screen since 2026-12-19. Every start needs a computer and `fastboot boot` |

### Partly

| Part | Date | What is missing |
|---|---|---|
| Pen charging | 2026-12-20 | Works in Linux on this tablet (2026-12-16). In Windows the charger chip answers; charging itself is not tested yet |
| Sleep | 2026-12-11 | Goes to sleep and wakes up; deep idle is not reached. Sleep with Wi-Fi is not tested |
| Fast memory (2736 MHz) | 2026-12-28 | Switched on by hand, ends with the session. 26 minutes together with the GPU |

### Not yet

- Video decoding in hardware: only a first read-only probe has run (2026-12-28). Video in Edge plays, decoded by the processor
- Cameras and flashlight: drivers built, not shown to work
- Automatic brightness
- Bluetooth headset microphone
- Fast charging (9 V)
- The GPU starting by itself
- Direct3D 12, OpenGL and games on the GPU: not tried on the tablet. Direct3D 9 and Vulkan: only small test programs
- Magnetometer and proximity sensor: no data
- Keyboard cover
- USB storage (sticks, drives): the driver is there, not tested
- Starting without a computer

**Last checked: 2026-12-28.** On this day the table was compared with the test log.

### The GPU in one paragraph

On 2026-12-28 the GPU drew the Windows desktop, the Start menu, the touch keyboard, Explorer, Edge and one x64 test program
for 73 minutes: 20,501 frames, no hang, up to 670 MHz, with memory at 2736 MHz for the last 26 minutes. Only programs on a
list may use it. In the evening a newer build ran for 41 minutes, also without a hang, with x86, Vulkan and Direct3D 9 test
programs as well; for its last minutes every program was allowed on the GPU. After a restart Windows is back on the ordinary, unaccelerated display.
The source in [gpu/](gpu/) is the one of the 73-minute run: our patches and a script that fetches the public base. The base is not copied
here because it carries files marked as ports of Linux code (GPL-2.0-only), and their licence is a question for the authors
of the base. The newer build is not published yet.

## Before you read on

> **This is a first version: code and documents only.** There are no ready-made drivers, no start image and no installer
> yet. It is experimental work on a single tablet, without any promise of support. It can make your tablet unusable or
> destroy your data. Read [the risks](#risks) first.

**Read on:** [Status](#status) · [Not yet](#not-yet) · [Build](#how-to-build) · [Risks](#risks) ·
[Journey](docs/JOURNEY.md) · [Roadmap](docs/ROADMAP.md) · [FAQ](#faq) · [Thanks](#thanks) · [All documents](docs/README.md)

## How to build

You can build our drivers and UEFI modules from this repository, and the GPU driver from our patches and a public base.
[docs/BUILDING.md](docs/BUILDING.md) has the steps and versions. You will **not** get a working Windows tablet from that alone. You would also need:

- Windows 11 ARM64 in test-signing mode, and a test certificate that you make yourself (this repository offers none);
- a UEFI base image for this tablet, which is not included;
- Qualcomm's platform and Wi-Fi drivers, and the firmware from your own tablet, which are not included.

## Risks

- **Use `fastboot boot` only.** Never flash an image, never change the boot slot, never write to other partitions.
- A faulty driver can crash Windows and damage its files. There is no recovery console on this tablet.
- The charging driver changes the current that goes into a lithium battery. A mistake there can damage the battery or
  worse. The limits are in [docs/SAFETY.md](docs/SAFETY.md#8-battery-and-charging).
- The GPU driver switches clocks and power of the chip. It has stopped the screen several times during the tests.
- Everything was tested on one tablet. Yours may behave differently.
- You act at your own risk. Nobody can promise to help if something breaks.

---

## How the main parts work

Each point below is backed by a log or report from this project; where something is not proven yet, it says so.

- **Wi-Fi brought up from UEFI, under the Qualcomm hypervisor.** On SM8250 the apps SMMU is owned by the hypervisor
  (QHEE), and Windows has no driver that routes the PCIe stream IDs. Our `PipaPcieDxe` does it before Windows starts:
  exact stream IDs 0x1C00/0x1C01 with mask 0 in the lowest free SMR entries, S2CR pointing to the existing display
  context bank with translation off. A plain bypass entry is rejected by the hypervisor (measured: the write is rolled
  back and the entry turns into FAULT). It also writes the PCIe wrapper's BDF→SID table, which holds random data after
  every cold boot, and adds a GIC MSI frame to the MADT so that Windows gives the card 16 MSI vectors. Result: boot 6,
  60+ minutes of Wi-Fi with zero WHEA errors.
  [smmu-under-qhee](docs/findings/smmu-under-qhee.md) · [bdf-sid-table](docs/findings/bdf-sid-table.md) ·
  [msi-gic-frame](docs/findings/msi-gic-frame.md)
- **Clean shutdown and restart.** Windows' kernel reset path clashed with the hypervisor and ended every shutdown in a
  blue screen (0xA0). A changed boot-time patch in our UEFI image fixed it (2026-12-19).
- **Own PEP with switchable modules.** A small PEP of our own; every new module (RPMh read, TSENS cap, EPSS) ships disabled and is turned on one switch per boot.
  [pep](docs/findings/pep.md)
- **Modern Standby** enters and resumes on the daily image. Deep platform idle (DRIPS) has not
  been reached, and sleep with Wi-Fi is not tested.
- **Bluetooth A2DP** at 3 Mbaud on the shared QCA6390, **together with Wi-Fi**: boot 6 ran 60+ minutes of Wi-Fi with A2DP headphones connected (maintainer observation); boot 5 played YouTube over Wi-Fi with Bluetooth A2DP audio.
- **A safety process built for a device without a recovery console.** One risky change per boot; every Windows
  payload is staged with a dry run, a review and checksums; every test boot has written PASS criteria and an analyser
  that turns the collected logs into PASS / FAIL / INCOMPLETE ([tools/analysers](tools/analysers/),
  [docs/SAFETY.md](docs/SAFETY.md)).

---

## FAQ

### Can I install this?

Not yet. There are no ready-made drivers, no start image and no installer. The texts under `release/` are drafts for a later
version and cannot be followed today.

### Which devices does it support?

Only the Xiaomi Pad 6 (`pipa`, 8 GB RAM), and only the one unit it was developed on. Other devices with the same chip,
for example the Mi 10, have different power rails, pins and tables. Nothing here has been tried on them.

### Is it safe?

Safer than flashing, but not safe. The start image is gone at the next power cycle and the Android slot is not touched.
A bad driver can still crash Windows, damage the Windows partition or stress the battery. Do not try it on a tablet you
cannot afford to lose. Read [docs/SAFETY.md](docs/SAFETY.md).

### Does the GPU work?

For one session, after it is started by hand. See [the status](#status) and [the report](docs/boot-reports/gpu.md). It is
not a driver to install and forget: it does not start by itself, has not been tested through sleep, and only listed programs
may use it.

### Can I play games on it?

Nobody has tried a game. Only small x64 and x86 test programs have run on the GPU.

### Does the screen turn by itself?

Yes, while the GPU driver runs. With the ordinary display it does not.

### Why does it need a computer at every start?

The start image is loaded into memory with `fastboot boot` and is never written to the tablet. That is a safety rule of this
project, not a technical limit.

### Where are the Qualcomm drivers and the firmware?

Not here, on purpose. This repository contains no Qualcomm, Xiaomi or Microsoft binaries. [docs/BUILDING.md](docs/BUILDING.md)
says where each piece comes from; firmware comes from your own tablet.

### When is the next version?

There are no dates. The [roadmap](docs/ROADMAP.md) shows the order of the work.

---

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
scripts). They are explained in [docs/README.md](docs/README.md#jargon).

---

## Architecture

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

---

## Repository layout

| Path | Contents | License |
|---|---|---|
| [docs/](docs/) | [index](docs/README.md), status log, findings, roadmap, safety rules, building notes, boot reports | CC BY 4.0 |
| [.github/](.github/) | CI workflows, issue and pull request templates | MIT |
| [CHANGELOG.md](CHANGELOG.md), [CONTRIBUTING.md](CONTRIBUTING.md), [SECURITY.md](SECURITY.md) | release history, how to contribute, what never to post | MIT |
| [drivers/](drivers/) | Our Windows drivers: `pipaprobe` (touch, pen), `pipapep` (power), `pipabl` (backlight), `pipachg` (charging), `pipasmmu`, INF-only USB packages, and the replaced `pipaaw` and `pipadsp` | MIT |
| [drivers/pipa-audio](drivers/pipa-audio/), [drivers/pipa-sensors](drivers/pipa-sensors/), [drivers/pipa-common](drivers/pipa-common/) | Sound and sensors; origin in [THIRD_PARTY.md](THIRD_PARTY.md) | BSD-2-Clause-Patent |
| [gpu/](gpu/) | GPU: patches, our files, build scripts, and a script that fetches the public base | AGPL-3.0-or-later |
| [drivers/pipadod](drivers/pipadod/) | display-only WDDM driver, fork of the Microsoft KMDOD sample | MS-PL |
| [uefi/](uefi/) | our DXE modules (`PipaRtcPkg`), image patch tools, tests | MIT |
| [acpi/](acpi/) | our SSDT sources (PCIe0) | MIT |
| [tools/](tools/) | Windows-side helpers (battery via IOCTL, BT HCI test, CPU temperature, Wi-Fi/BT autostart in [tools/windows/autostart](tools/windows/autostart/)) and Linux-side analysers | MIT |
| [release/](release/) | Drafts for a later installable version, **not usable today** | see [THIRD_PARTY.md](THIRD_PARTY.md) |
| [THIRD_PARTY.md](THIRD_PARTY.md) | Where every part comes from, and its licence | |
| [tools/gpuprobe](tools/gpuprobe/) | GPU (Adreno 650) bring-up probe with vendored UniXNU sources | BSD-2-Clause-Patent |

Not in this repository, on purpose: any Qualcomm, Xiaomi or Microsoft binary (firmware, drivers, UEFI images), our own
built or signed drivers, signing certificates, the tablet's DSDT, and code from others whose licence is unclear.

---

## Thanks

This port stands on work that other people published. Where their code is in this repository, their licence and
notices stay with it; the exact list is in [THIRD_PARTY.md](THIRD_PARTY.md).

**Sound, sensors and the GPU would not exist here without:**

| Project | What we owe to it |
|---|---|
| [nishant713/woa-pipa-v2](https://github.com/nishant713/woa-pipa-v2) | Public Windows work on this tablet, the audio driver we adapted, and the Adreno 650 work our GPU driver builds on |
| [lgs3137/windows_oem_xiaomi_elish](https://github.com/lgs3137/windows_oem_xiaomi_elish) | Audio and sensor drivers for the Xiaomi Pad 5 Pro, the origin of ours, and the base of our first GPU driver |
| [SharkyWoA](https://github.com/SharkyWoA) | The Adreno 740 driver for Windows (kernel driver, Mesa, DXVK and VKD3D parts), from which our GPU driver descends |
| [JopangJovan/windows_oem_xiaomi_umi](https://github.com/JopangJovan/windows_oem_xiaomi_umi) | The Adreno 650 version for the Xiaomi Mi 10, and a reference for audio and sensors |
| [sjkxciuciu/WOA-AT-ELISH](https://github.com/sjkxciuciu/WOA-AT-ELISH) | Mesa's Turnip driver on Windows for the Adreno 650 |
| [Mesa](https://www.mesa3d.org/) | Turnip (Vulkan) and Zink, the open drivers for Adreno |
| [DXVK](https://github.com/doitsujin/dxvk), [anonymix007/dxvk](https://github.com/anonymix007/dxvk) | Direct3D on top of Vulkan, and the version that works as a Windows display driver library |
| [xVanTuring/UniXNU-pipa](https://github.com/xVanTuring/UniXNU-pipa) and [UniXNU](https://github.com/UniXNU) | Adreno 650 power and firmware code; it is part of [tools/gpuprobe](tools/gpuprobe/) |
| [vkd3d-proton](https://github.com/HansKristian-Work/vkd3d-proton) | Direct3D 12 on top of Vulkan (not yet used on the tablet) |
| [NikkaGames/QualcommPEP](https://github.com/NikkaGames/QualcommPEP) | An open power plugin for Qualcomm chips, our reference for the Windows power interfaces |

**Starting Windows at all:**

| Project | What we owe to it |
|---|---|
| [Project Silicium / Mu-Silicium](https://github.com/Project-Silicium/Mu-Silicium) | UEFI for Snapdragon devices, the family our base image belongs to |
| [RandomUx69/Port-Windows-11-Xiaomi-Pad-6](https://github.com/RandomUx69/Port-Windows-11-Xiaomi-Pad-6) | The community UEFI image for this tablet that our images are patched from |
| [Project Mu](https://microsoft.github.io/mu/), [EDK II](https://github.com/tianocore/edk2) | The build system of the UEFI modules |
| [WOA-Project](https://github.com/WOA-Project) | Windows on Snapdragon in general, and guides to the platform packages |
| [Project Aloha](https://github.com/Project-Aloha/windows_xiaomi_platforms) | The Windows port for the Xiaomi Pad 5, our reference for device layout |
| [map220v/nt36523_win](https://github.com/map220v/nt36523_win) and Gustave Monce | The model for a Windows touch driver on this family of controllers |
| [microsoft/Windows-driver-samples](https://github.com/microsoft/Windows-driver-samples) | The samples behind `pipadod` and other drivers |

**Knowledge about the hardware:** [pipa-mainline/linux](https://github.com/pipa-mainline/linux),
[sm8250-mainline](https://gitlab.com/sm8250-mainline/linux), the Linux kernel,
[LineageOS](https://github.com/LineageOS/android_device_xiaomi_pipa),
[linux-msm/hexagonrpc](https://github.com/linux-msm/hexagonrpc),
[libssc](https://codeberg.org/DylanVanAssche/libssc).

**Projects we read and learned from:** [DevEslam1/woa-pipa](https://github.com/DevEslam1/woa-pipa),
[SILENT-KERNEL404/windows_oem_xiaomi_pipa](https://github.com/SILENT-KERNEL404/windows_oem_xiaomi_pipa),
[inciAli/UsbNabu](https://github.com/inciAli/UsbNabu),
[map220v/MiPad5-Drivers](https://github.com/map220v/MiPad5-Drivers),
[FerrisMind/nabu-charger](https://github.com/FerrisMind/nabu-charger),
[Minedows/NabuPen-Windows](https://github.com/Minedows/NabuPen-Windows),
[CLF184/NabuPrimeCore](https://github.com/CLF184/NabuPrimeCore),
[jungdesign/alioth-woa-drivers](https://github.com/jungdesign/alioth-woa-drivers),
[hhdy/matepad11-dby-w09-woa-drivers](https://github.com/hhdy/matepad11-dby-w09-woa-drivers),
[aTechGeekDev/renegade-apollo](https://github.com/aTechGeekDev/renegade-apollo),
[qcom-toolbox/ios-umi](https://github.com/qcom-toolbox/ios-umi),
[scx110a/xiaomi-elish-driver-pack](https://github.com/scx110a/xiaomi-elish-driver-pack),
woa-alioth by bubblegg and instantnoodle-woa by Evsio0n.

If you are missing here, or would like to be named differently, please open an issue.

## How to follow

- Progress lands in the [status log](docs/STATUS_LOG.md) and the [roadmap](docs/ROADMAP.md); larger steps get a
  [report](docs/boot-reports/README.md).
- Issues are welcome for hardware facts, corrections and reproducible results. Read [SECURITY.md](SECURITY.md) first and
  never post network names, addresses, serial numbers or other personal data.

## License

The full list, part by part, is in [THIRD_PARTY.md](THIRD_PARTY.md).

| Part | License |
|---|---|
| Code (drivers/, uefi/, acpi/, tools/), except the rows below | MIT, Copyright (c) 2026 cag56. See [LICENSE](LICENSE) |
| [drivers/pipa-audio](drivers/pipa-audio/), [drivers/pipa-sensors](drivers/pipa-sensors/), [drivers/pipa-common](drivers/pipa-common/) | BSD-2-Clause-Patent (derived work, origin in [THIRD_PARTY.md](THIRD_PARTY.md)) |
| [gpu/](gpu/) | AGPL-3.0-or-later |
| Documentation (docs/) | CC BY 4.0. See [docs/LICENSE](docs/LICENSE) |
| [drivers/pipadod](drivers/pipadod/) | MS-PL (derived from the Microsoft KMDOD sample). See [drivers/pipadod/LICENSE](drivers/pipadod/LICENSE) and `NOTICE` |
| [tools/gpuprobe](tools/gpuprobe/) | BSD-2-Clause-Patent, plus vendored third-party sources in `vendor/unixnu/` that keep their own `LICENSE` and authorship (UniXNU contributors). See [tools/gpuprobe/LICENSE](tools/gpuprobe/LICENSE) and `NOTICE` |
| Qualcomm, Xiaomi and Microsoft binaries (firmware, BSP drivers, UEFI images) | **Not included** and not covered by these licenses |

- Third-party code that we only link to is not covered by these licenses and is not distributed here. Files you generate
  from GPL sources (for example `uefi/tools/genphy.py` output) keep the license of their source.
- "Xiaomi", "Snapdragon", "Qualcomm" and "Windows" are trademarks of their owners; this project is not affiliated
  with any of them.
