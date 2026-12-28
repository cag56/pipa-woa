# pipa-woa: Windows 11 ARM64 on the Xiaomi Pad 6

Windows 11 for ARM on the Xiaomi Pad 6 (`pipa`, Snapdragon 870 / SM8250), with our own UEFI modules, ACPI tables and
drivers. Windows is started from a computer with `fastboot boot`: the start image lives in memory and is never flashed.

Touch, pen, sound, Wi-Fi, Bluetooth headphones, charging and the motion sensors work. The GPU draws the Windows desktop
too, but it has to be started by hand and is not ready for daily use.

> **This is a first version: code and documents only.** There are no ready-made drivers, no start image and no installer
> yet. It is experimental work on a single tablet, without any promise of support. It can make your tablet unusable or
> destroy your data. Read [the risks](#risks) first.

**Read on:** [Status](#status) · [What does not work](#what-does-not-work) · [Build](#how-to-build) · [Risks](#risks) ·
[Journey](docs/JOURNEY.md) · [Roadmap](docs/ROADMAP.md) · [FAQ](#faq) · [Thanks](#thanks) · [All documents](docs/README.md)

## Photos

Photos will be added here. Planned:

| Picture | What it will show |
|---|---|
| *Photo 1, to be added* | The whole tablet with the Windows 11 desktop |
| *Photo 2, to be added* | The pen drawing in a Windows program |
| *Photo 3, to be added* | Edge running on the GPU, with the test log beside it |
| *Photo 4, to be added* | The tablet turned upright, with the picture turned as well |

## Status

As of **2026-12-28**, on one tablet. "Works" means it was seen working on the tablet more than once, or checked by a log.
"Partly" means it works with a limit that matters, or was seen only once. The date is the last check or the test behind the
line.

| Part | State | Date | Details |
|---|---|---|---|
| Start and shutdown | **Works** | 2026-12-28 | Every start needs a computer and `fastboot boot`. Shutdown without a blue screen since 2026-12-19 |
| Touch | **Works** | 2026-12-28 | Multi-touch, own driver `pipaprobe`. The touch keyboard opens on a tap |
| Pen (Xiaomi Smart Pen 2) | **Works** | 2026-12-16 | Drawing, pressure, buttons. No pen charging, palm rejection off. [Report](docs/boot-reports/pen.md) |
| Speakers | **Works** | 2026-12-28 | Four speakers, clean at all levels. [Report](docs/boot-reports/sound.md) |
| Wi-Fi | **Works** | 2026-12-28 | Starts by itself. Needs our UEFI image and a Qualcomm driver that is not included. Sleep with Wi-Fi not tested |
| Bluetooth | **Works** | 2026-12-26 | Headphones (A2DP), last heard on 2026-12-05; the radio starts by itself. No headset microphone |
| Charging | **Works** | 2026-12-05 | 5 V only: about 14 W from the charger, 9.8 W measured into the battery. [Report](docs/boot-reports/a3.md) |
| Battery readings | **Works** | 2026-12-28 | Level, voltage, current, temperature |
| Processor speed | **Works** | 2026-12-04 | All cores reach their maximum, with a temperature limiter. Own power plugin `pipapep` |
| USB (host) | **Works** | 2026-11-30 | Hub, keyboard, storage, phone tethering |
| Buttons | **Works** | 2026-12-03 | Power and volume |
| Clock without network | **Works** | 2026-12-17 | Correct at start. After a full discharge the offset must be written again by hand |
| Brightness | **Partly** | 2026-12-25 | Own driver `pipabl`, set by a script. The Windows slider works only with the GPU driver |
| Accelerometer, gyroscope | **Works** | 2026-12-25 | Live data. [Report](docs/boot-reports/sensors.md) |
| Light sensor | **Partly** | 2026-12-26 | Readings in one test. Automatic brightness not tried |
| Automatic rotation | **Partly** | 2026-12-28 | **Only with the GPU driver**, checked by the maintainer. Without the GPU driver: no |
| Microphone | **Partly** | 2026-12-20 | One 10-second recording was normal. Off by default since then. [Report](docs/boot-reports/microphone.md) |
| GPU (Adreno 650) | **Partly** | 2026-12-28 | **Started by hand, not for daily use.** Best run: 73 minutes, 20,501 frames, no hang. [Report](docs/boot-reports/gpu.md) |
| Fast memory (2736 MHz) | **Partly** | 2026-12-28 | Longest runs 47 minutes, and 26 minutes together with the GPU. Switched on by hand, ends with the session |
| Sleep | **Partly** | 2026-12-11 | Goes to sleep and wakes up, but uses far too much power: no real deep sleep |

### The GPU in one paragraph

On 2026-12-28 the GPU drew the Windows desktop, the Start menu, the touch keyboard, Explorer, Edge and one x64 test program
for 73 minutes: 20,501 frames, no hang, up to 670 MHz, with memory at 2736 MHz for the last 26 minutes. Only programs on a
list may use it. After a restart Windows is back on the ordinary, unaccelerated display. The
patches in [gpu/](gpu/) are those of that run. Newer builds exist but have never run on the tablet.

## What does not work

- **Video decoding in hardware**: only prepared; no such driver has run.
- **Cameras and flashlight**: drivers were built, none has been shown to work on the tablet.
- **Magnetometer and proximity sensor**: no data.
- **Direct3D 12, Direct3D 9, OpenGL and games** on the GPU: files exist, but no ordinary program has used them on the tablet.
- **Fast charging at 9 V**: not supported and not planned.
- **Charging the pen, headset microphones, the keyboard cover.**
- **Deep sleep.**
- **Starting without a computer.**

## How to build

You can build our drivers and UEFI modules from this repository, and the GPU driver from our patches and a public base; [docs/BUILDING.md](docs/BUILDING.md) has the steps and
versions. You will **not** get a working Windows tablet from that alone. You would also need:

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

## What makes this port different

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
- **Own PEP with switchable modules.** Instead of the Qualcomm PEP (not usable on this device), a small PEP of our own;
  every new module (RPMh read, TSENS cap, EPSS) ships disabled and is turned on one switch per boot.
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
may use it. Earlier versions of this page said that no GPU driver was possible yet; that changed on 2026-12-22.

### Can I play games on it?

Nobody has tried a game. One x64 test program has run on the GPU.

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
    subgraph UEFI["UEFI: Mu-Silicium base + our DXE modules"]
        RTC["PipaRtcInfoDxe / PipaRtcTimeDxe<br/>RTC time"]
        VREG["PipaVregDxe<br/>RPMh vote for the Wi-Fi/BT rail"]
        PCIE["PipaPcieDxe (r13)<br/>PCIe0 link, SMMU routing,<br/>BDF→SID table, SSDT PIPAPCI0"]
        MADT["MADT: GIC MSI frame"]
    end
    UEFI --> ACPI["ACPI: DSDT + SSDT PIPAPCI0 + MCFG"]
    ACPI --> PEP["pipapep (PEP)<br/>CPU perf, thermal, BT UART clock"]
    ACPI --> TOUCH["pipaprobe<br/>touch / pen (NT36532)"]
    ACPI --> BL["pipabl<br/>backlight KTZ8866"]
    ACPI --> USB["INF-only USB packages<br/>hub, HID, storage, tethering"]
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
| [drivers/](drivers/) | Our Windows drivers: `pipaprobe` (touch, pen), `pipapep` (power), `pipabl` (backlight), `pipachg` (charging), `pipasmmu`, `pipaaw`, `pipadsp`, INF-only USB packages | MIT |
| [drivers/pipa-audio](drivers/pipa-audio/), [drivers/pipa-sensors](drivers/pipa-sensors/), [drivers/pipa-common](drivers/pipa-common/) | Sound and sensors, derived from elish and woa-pipa-v2 | BSD-2-Clause-Patent |
| [gpu/](gpu/) | GPU: our patches, build scripts, and a script that fetches the public base | AGPL-3.0-or-later |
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
| [nishant713/woa-pipa-v2](https://github.com/nishant713/woa-pipa-v2) | The first public Windows work on this tablet, the audio driver we adapted, and the Adreno 650 work our GPU driver builds on |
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

More about these projects: [docs/RELATED.md](docs/RELATED.md). If you are missing here, or would like to be named differently, please open an issue.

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
| [drivers/pipa-audio](drivers/pipa-audio/), [drivers/pipa-sensors](drivers/pipa-sensors/), [drivers/pipa-common](drivers/pipa-common/) | BSD-2-Clause-Patent (derived from windows_oem_xiaomi_elish and woa-pipa-v2) |
| [gpu/](gpu/) | AGPL-3.0-or-later |
| Documentation (docs/) | CC BY 4.0. See [docs/LICENSE](docs/LICENSE) |
| [drivers/pipadod](drivers/pipadod/) | MS-PL (derived from the Microsoft KMDOD sample). See [drivers/pipadod/LICENSE](drivers/pipadod/LICENSE) and `NOTICE` |
| [tools/gpuprobe](tools/gpuprobe/) | BSD-2-Clause-Patent, plus vendored third-party sources in `vendor/unixnu/` that keep their own `LICENSE` and authorship (UniXNU contributors). See [tools/gpuprobe/LICENSE](tools/gpuprobe/LICENSE) and `NOTICE` |
| Qualcomm, Xiaomi and Microsoft binaries (firmware, BSP drivers, UEFI images) | **Not included** and not covered by these licenses |

- Third-party code that we only link to is not covered by these licenses and is not distributed here. Files you generate
  from GPL sources (for example `uefi/tools/genphy.py` output) keep the license of their source.
- "Xiaomi", "Snapdragon", "Qualcomm" and "Windows" are trademarks of their owners; this project is not affiliated
  with any of them.
