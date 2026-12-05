# pipa-woa: Windows 11 ARM64 on the Xiaomi Pad 6 (pipa, SM8250)

**What this is:** an experimental, research-grade port of Windows 11 ARM64 to the Xiaomi Pad 6 (Snapdragon 870), booted
from RAM with `fastboot boot`: our own UEFI modules, ACPI tables and Windows drivers, with evidence for every claim.

## Highlights

- **Wi-Fi under the QHEE hypervisor, brought up from our UEFI**: stream-ID routing in the SMMU and the PCIe BDF-to-SID
  table are programmed before Windows starts; 60+ minutes of stable Wi-Fi in a timed test, zero WHEA errors.
- **Our own PEP** (platform extension plugin, `pipapep`) with switchable modules: CPU performance states, thermal
  limiter, Bluetooth UART clock.
- **Charging about 14 W** from the charger (about 9.8 W into the battery measured), with Android-like temperature steps
  (`pipachg`).
- **Wi-Fi and Bluetooth autostart** on the Wi-Fi UEFI image: 3 of 3 cold starts passed (Wi-Fi: 2 of 2 armed).
- **RTC** 🔧: Correct offline on boot (verified: NTP correction +0 s); the offset file is written from Linux and must be refreshed after a full battery drain — automation pending.

**Quick links:** Install (coming in v0.2) · [Releases](https://github.com/cag56/pipa-woa/releases) ·
[Docs](docs/README.md) · [Roadmap](docs/ROADMAP.md) · [Safety](docs/SAFETY.md) · [FAQ](#faq) ·
[Changelog](CHANGELOG.md) · [Contributing](CONTRIBUTING.md) · [Glossary](#glossary)

[![build-drivers](https://github.com/cag56/pipa-woa/actions/workflows/drivers.yml/badge.svg)](https://github.com/cag56/pipa-woa/actions/workflows/drivers.yml)
[![docs-lint](https://github.com/cag56/pipa-woa/actions/workflows/docs-lint.yml/badge.svg)](https://github.com/cag56/pipa-woa/actions/workflows/docs-lint.yml)

Windows starts from a [Mu-Silicium](https://github.com/Project-Silicium/Mu-Silicium) UEFI image that is loaded into
RAM with `fastboot boot`; on top of it this project adds its own UEFI DXE modules, ACPI tables and Windows drivers.
The project uses [Semantic Versioning](https://semver.org/) for tagged releases; see [CHANGELOG.md](CHANGELOG.md).

Repository: https://github.com/cag56/pipa-woa · Maintainer: cag56

> **Disclaimer.** This is experimental, unsupported work on a single tablet. It can make your device unbootable,
> corrupt partitions or lose data. Everything here is started with `fastboot boot` only: **nothing is flashed**,
> no partition, slot or boot image is ever written by this project. If you try anything from this repository you do
> so entirely at your own risk. Read [docs/SAFETY.md](docs/SAFETY.md) first.

---

## What works (with evidence)

Hardware runs are checked by scripted PASS/FAIL analysers where one exists (the analyser reports are published with
identifiers removed), otherwise by logs and maintainer observation. Newest first:

| Date | Run | Image | Result | Evidence |
|---|---|---|---|---|
| 2026-12-05 | **RTC (🔧)** | `win-r13` | **PASS (maintainer check):** Correct offline on boot (verified: NTP correction +0 s); the offset file is written from Linux and must be refreshed after a full battery drain — automation pending. Windows time read from the RTC matched NTP exactly (RTCInfo.bin written to the ESP from Linux) | [docs/ROADMAP.md](docs/ROADMAP.md#3-rtc-offline-clock), [uefi/README.md](uefi/README.md) |
| 2026-12-05 | **Wi-Fi and Bluetooth autostart** | `win-r13` | **3 of 3 cold starts PASS (Wi-Fi: 2 of 2 armed).** A scheduled task brings Bluetooth up (about 22-52 s) and, behind the BDF-to-SID and SMMU gates, Wi-Fi; one-file off switch; no crash or WHEA events. Needs the `win-r13` image; sleep with Wi-Fi not tested | [docs/boot-reports/radio-autostart.md](docs/boot-reports/radio-autostart.md), scripts in [tools/windows/autostart](tools/windows/autostart/) |
| 2026-12-05 | **A3: charging 14 W step** (`pipachg` 1.0.0.6) | `D2` | **PASS.** Input limit 2800 mA (about 14 W from the charger), **about 9.8 W into the battery** in a 10-minute test at 31 °C; temperature steps, no trips | [docs/boot-reports/a3.md](docs/boot-reports/a3.md), source in [drivers/pipachg](drivers/pipachg/) |
| 2026-12-04 | **A3: charging about 6 W** (`pipachg` 1.0.0.5) | `D2` | **PASS.** High-current charging on by default: about 5.9 W into the battery at 32 °C, against about 1.5 W on stock | [docs/boot-reports/a3.md](docs/boot-reports/a3.md) |
| 2026-12-04 | **Boot EPSS A: log-only EPSS module** | `D2` | **PASS**, all main criteria: charger snapshot same as D2-a, hardware JEITA on, battery temperature = fuel gauge (31 °C); `EpssMode=1` (no hardware writes) ran under 5+ min load without hangs, tick counter 308 to 772, set back to 0 live; no WHEA / 41 / 1001 / 6008, no dumps; two clean shutdowns | [docs/boot-reports/epss-a.md](docs/boot-reports/epss-a.md) |
| 2026-12-04 | **Boot .27 A: first start of PEP 3.0.0.27** | `D2` | **PASS**, all main criteria: install exit 0, `pnputil` 3010; build `0x3001b`, EPSS and TSENS-cap modules present but off; the Windows-side check scripts (run right after start and again after 705 s) gave the same values as .22; touch, scrolling and BT headphones OK; no WHEA / 41 / 1001 / 6008, no dumps; two clean shutdowns | [docs/boot-reports/p27a.md](docs/boot-reports/p27a.md) |
| 2026-12-04 | **D2-b: first start of PEP 3.0.0.25** | `D2` | **PASS**, all main criteria: build `0x30019` with all new modes 0; the Windows-side check scripts (run right after start and again after 703 s) gave the same values as .22; touch, scrolling and BT headphones OK; no WHEA / 41 / 1001 / 6008, no dumps; clean shutdown | [docs/boot-reports/d2b.md](docs/boot-reports/d2b.md) |
| 2026-12-04 | **Install 25: `pipapep` 3.0.0.25 installed** | `D2` | **PASS**, all main criteria: install script exit 0, `pnputil` 3010 (reboot needed), proven by the install log; no WHEA / 41 / 1001 / 6008, no new dumps; Wi-Fi service at Start=4; clean shutdown | [docs/boot-reports/install-25.md](docs/boot-reports/install-25.md) |
| 2026-12-04 | **Boot 7: Wi-Fi in one step (`wifi-on`)** | `win-r13` | **PASS by maintainer decision.** Both gates OK, one attempt, 11 steps in order, `qcwlan` back at Start=4; heartbeat largest gap **2.22 s**; probes **39/40** (97.5 %) over 19 min; **WHEA 0**, no new dumps, clean shutdown. The analyser said FAIL on duration only (21 min < 30 min): the run was shortened on purpose, 60 min were already proven in boot 6 | [docs/boot-reports/boot7.md](docs/boot-reports/boot7.md) |
| 2026-12-04 | **Boot 6: Wi-Fi stability** | `win-r13` | **PASS, 11/11 criteria.** Wi-Fi driver running for **1:02:17** of timed run; HTTP probes **127/127** OK (100 %); heartbeat **1933** lines, largest gap **2.27 s**; **WHEA 0**, no new crash dumps; clean shutdown with the Wi-Fi service back at Start=4 | [docs/boot-reports/boot6.md](docs/boot-reports/boot6.md) |
| 2026-12-04 | **D2-a: PEP baseline + charger snapshot** | `D2` | **PASS**, all main criteria: PEP 3.0.0.22 values as expected, read-only charger snapshot in 3 cable states, no WHEA / 41 / 1001 / 6008, no new dumps, clean shutdown | [docs/boot-reports/d2a.md](docs/boot-reports/d2a.md) |

---

## Component status

Legend: ✅ works (hardware evidence) · 🔧 works with limitations or a workaround, or partly proven (some stages passed, the function itself is not there yet) · ⏳ in progress / built but not run · ❌ not working.

| Component | Status | How |
|---|---|---|
| UEFI | ✅ | Mu-Silicium build for pipa, binary-patched with our DXE modules ([uefi/](uefi/)). Daily image `D2`; Wi-Fi image `win-r13`. Loaded with `fastboot boot` every time. |
| ACPI | ✅ | Modified DSDT (not published, it is derived from the vendor table) + our SSDT for PCIe0 installed by `PipaPcieDxe` ([acpi/](acpi/)). |
| **Wi-Fi** (QCA6390, PCIe0) | ✅ | Autostart: Wi-Fi came up by autostart in 2 of 2 cold starts where it was armed (3 of 3 cold starts passed overall) (note: needs the `win-r13` UEFI image on every boot; sleep with Wi-Fi is not tested). Boot 6 ran **60+ minutes stable**; boot 7 enabled it in one step (`wifi-on`). Our UEFI brings up PCIe0, programs the SMMU under the hypervisor and writes the BDF→SID table; Windows uses Qualcomm's `qcwlan6800` driver (not included). A scheduled task starts Wi-Fi behind two gates (BDF→SID marker and SMMU readback of this boot), with a failure counter (by design; not exercised in tests) and a one-file off switch ([report](docs/boot-reports/radio-autostart.md)). See [qcwlan-on-pipa](docs/findings/qcwlan-on-pipa.md). |
| Bluetooth (QCA6390, UART) | ✅ | A2DP headphones at 3 Mbaud without dropouts; autostart after the PEP is ready (cold-boot race workaround), 3 of 3 cold starts passed (Bluetooth up in about 22-52 s). Note: HFP/SCO (microphone) does not work yet, so the Audio Gateway service is disabled; the headphone audio endpoint now appears in 11 s instead of about 1 minute ([report](docs/boot-reports/radio-autostart.md)). See [bt-cold-boot-race](docs/findings/bt-cold-boot-race.md). |
| Bluetooth + Wi-Fi at the same time | ✅ | Boot 6: **60+ minutes of Wi-Fi with A2DP headphones connected** (maintainer observation). Boot 5: YouTube over Wi-Fi with Bluetooth A2DP audio. |
| Touch (Novatek NT36532, SPI) | ✅ | Own KMDF HID driver `pipaprobe` (tested on device as 1.0.0.30; source here is 1.0.0.52 with pen support): firmware load, multi-touch, watchdog recovery. After-sleep stability not fully proven. Source: [drivers/pipaprobe](drivers/pipaprobe/) (MIT). |
| Pen | ⏳ | Pen mode in `pipaprobe` (builds, host tests pass), not yet run on hardware. Source: [drivers/pipaprobe](drivers/pipaprobe/) (MIT). |
| Power and volume buttons | ✅ | ACPI button device; checked by the maintainer. |
| Backlight / brightness | ✅ | Own driver `pipabl` for the KTZ8866 over I2C (GENI, direct FIFO); level survives reboot ([drivers/pipabl](drivers/pipabl/)). |
| RTC | 🔧 | Correct offline on boot (verified: NTP correction +0 s); the offset file is written from Linux and must be refreshed after a full battery drain — automation pending. `PipaRtcTimeDxe` reads the PM8150 RTC counter read-only; the offset file is `RTCInfo.bin` (GPS-epoch offset) on the ESP. See [uefi/README.md](uefi/README.md). |
| Power management (PEP) | ✅ | Own platform extension plugin `pipapep` (CPU performance states, thermal sampling, BT clock): 3.0.0.22 was the daily build; 3.0.0.28 dry run PASS (read-only); 3.0.0.29 adds ADSP QMP and voltage votes, off by default (code of .28/.29 is not published); EPSS and TSENS-cap modules stay off; all CPU clusters reach their maximum, the boost on the prime core is capped by LMh at 2841.6 MHz part of the time, see [findings](docs/findings/cpu-frequencies-epss.md). Source: [drivers/pipapep](drivers/pipapep/) (MIT). See [pep](docs/findings/pep.md). |
| USB (OTG host) | ✅ | Hub, keyboard, mass storage, phone tethering via INF-only packages over inbox drivers ([drivers/inf-only](drivers/inf-only/)). USB-C PD controller intentionally disabled. |
| Charging | ✅ | 5 V, input current limit up to 2.8 A (~14 W from the charger), measured ~9.8 W into the battery (10-minute test at 31 °C). Android-like temperature steps (≤40 °C 3 A, 40–43 °C 2 A, 43–45 °C stock, >45 °C emergency). 9 V fast charging (PD/QC) is not supported. A long soak test from low charge is still pending. See [boot-reports/a3](docs/boot-reports/a3.md) and [charging-900ma](docs/findings/charging-900ma.md). |
| Battery | ✅ | Level, voltage, current, temperature. A WMI battery query crashes Windows (0x1000007E) and is avoided; the Battery class IOCTL is used. |
| Sleep (Modern Standby) | 🔧 | Enters and resumes. Hardware DRIPS not reached; sleep power not measured reliably; **sleep with Wi-Fi active has not been tested**. |
| Audio (4× AW88261 via ADSP) | 🔧 | Read-only stages of the ADSP/SLPI loader `pipadsp` have run on the tablet (2026-12-05), all PASS: S1-A (node PIPA0008, firmware read); A2 (SMEM readable from Windows, SocId 356); B (TrustZone answers SCM calls); D (`pipadsp` 0.1.0.5, SMEM TOC read with the host filter: TocBad 0, SkipHost 4, SmemParts 6, SocId 0x164, RdErr 0); C (AOP QMP `load_state adsp` on/off, ack 2 ms; LCX/LMX voltage votes raised and reset to 0). **The ADSP has NOT been started yet, there is no sound.** The amplifier probe `pipaaw` is built, not run. |
| Sensors (SLPI) | ⏳ | Research and offline checks only. Auto-rotation not available. |
| GPU (Adreno 650) | ❌ | Microsoft Basic Display only: no acceleration, no 144 Hz, no rotation. |
| Cameras, keyboard cover | ❌ | Not started. |

The full dated history is in [docs/STATUS_LOG.md](docs/STATUS_LOG.md).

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
- **Own PEP with switchable modules.** Instead of the Qualcomm PEP (not usable on this device), a small PEP of our own;
  every new module (RPMh read, TSENS cap, EPSS) ships disabled and is turned on one switch per boot.
  [pep](docs/findings/pep.md)
- **Modern Standby** enters and resumes on the daily image. Not yet proven: deep platform idle (DRIPS), real sleep
  power, sleep with Wi-Fi.
- **Bluetooth A2DP** at 3 Mbaud on the shared QCA6390, **together with Wi-Fi**: boot 6 ran 60+ minutes of Wi-Fi with A2DP headphones connected (maintainer observation); boot 5 played YouTube over Wi-Fi with Bluetooth A2DP audio.
- **A safety process built for a device without a recovery console.** One risky change per boot; every Windows
  payload is staged with a dry run, a review and checksums; every test boot has written PASS criteria and an analyser
  that turns the collected logs into PASS / FAIL / INCOMPLETE ([tools/analysers](tools/analysers/),
  [docs/SAFETY.md](docs/SAFETY.md)).

---

## FAQ

### Can I install this?

Not yet: there is no ready image and no installer (an install guide is planned for v0.2). To reproduce this today you
would need to build and combine several pieces yourself:

- the community [Mu-Silicium](https://github.com/Project-Silicium/Mu-Silicium) UEFI build for pipa as the base image;
- the Qualcomm `kona` (SM8250) board support package from [WOA-Project](https://github.com/WOA-Project), which is not
  redistributed here;
- our DXE modules, ACPI sources and Windows drivers from this repository, built by you;
- Windows test signing enabled, because our drivers are not signed for production.

Build notes: [docs/BUILDING.md](docs/BUILDING.md). Safety rules: [docs/SAFETY.md](docs/SAFETY.md).

### Which devices does it support?

Only the Xiaomi Pad 6 (`pipa`, SM8250-AC, 8 GB RAM), and only the one unit it was developed on. Other SM8250 devices
(for example the Mi 10) differ in rails, pins and ACPI; nothing here has been tried on them. Reports of other hardware
are welcome as issues, but no support is promised.

### Is it safe?

Safer than flashing, not safe. Nothing is ever flashed: every image is started with `fastboot boot` and is gone at
the next power cycle, and the Android slot is never touched. But a bad driver can still crash Windows, corrupt the
Windows partition, and the charging filter changes the input current limit of a lithium battery. There is no recovery
console. Read [docs/SAFETY.md](docs/SAFETY.md) and do not try it on a device you cannot afford to lose.

### Why no GPU?

There is no working Windows GPU driver for the Adreno 650 on this device. The Qualcomm GPU driver stack appears to
need secure-world cooperation (zap shader, secure-mode exit); another public project reports being blocked there, and
we have not solved it either. The screen runs on Microsoft Basic Display (framebuffer from UEFI): no acceleration, no 144 Hz, no
rotation. Static research is in [tools/gpuprobe](tools/gpuprobe/); see also the [roadmap](docs/ROADMAP.md).

### Where are the Qualcomm drivers and firmware?

Not here, by design. This repository contains no Qualcomm, Xiaomi or Microsoft binary (firmware, BSP drivers, UEFI
images, `.sys`, `.cat`, `.mbn`, `.elf`, `.img`). The Wi-Fi driver `qcwlan6800` and the Bluetooth stack are Qualcomm's
and must come from the Qualcomm/WOA-Project packages and from your own device; touch firmware comes from the device
itself. [docs/BUILDING.md](docs/BUILDING.md) says where each third-party piece comes from.

---

## Glossary

| Term | Meaning |
|---|---|
| **PEP** | Platform Extension Plugin: the Windows component that owns SoC clocks, rails and performance states for the power framework. Ours is `pipapep`. |
| **QHEE** | Qualcomm Hypervisor Execution Environment: the hypervisor that owns the apps SMMU on SM8250, so Windows cannot program stream IDs itself. |
| **SMMU** | System MMU (ARM MMU-500): translates and isolates DMA addresses of devices such as the Wi-Fi card. |
| **BDF→SID** | Mapping of a PCIe Bus/Device/Function to an SMMU Stream ID, held in a table in the PCIe wrapper; it is random after every cold boot until our UEFI writes it. |
| **DRIPS** | Deepest Runtime Idle Platform State: the lowest-power state of Windows Modern Standby; not reached on this device yet. |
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
    ACPI -.not run yet.-> AW["pipaaw<br/>AW88261 amplifiers (read-only probe)"]
    ACPI -.read-only stages run.-> DSP["pipadsp<br/>ADSP/SLPI loader, read-only stages run, ADSP not started"]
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
| [drivers/](drivers/) | our Windows drivers: `pipapep`, `pipaprobe`, `pipabl`, `pipachg`, `pipasmmu`, `pipaaw`, `pipadsp`, INF-only USB packages | MIT |
| [drivers/pipadod](drivers/pipadod/) | display-only WDDM driver, fork of the Microsoft KMDOD sample | MS-PL |
| [uefi/](uefi/) | our DXE modules (`PipaRtcPkg`), image patch tools, tests | MIT |
| [acpi/](acpi/) | our SSDT sources (PCIe0) | MIT |
| [tools/](tools/) | Windows-side helpers (battery via IOCTL, BT HCI test, CPU temperature, Wi-Fi/BT autostart in [tools/windows/autostart](tools/windows/autostart/)) and Linux-side analysers | MIT |
| [tools/gpuprobe](tools/gpuprobe/) | GPU (Adreno 650) bring-up probe with vendored UniXNU sources | BSD-2-Clause-Patent |

Not in this repository (by design): any Qualcomm, Xiaomi or Microsoft binary (firmware, BSP drivers, UEFI images,
`.sys`/`.cat`/`.mbn`/`.elf`/`.img`), our own signed builds, the modified vendor DSDT, and code we did not write.
How to build and where to get each third-party piece: [docs/BUILDING.md](docs/BUILDING.md).

`pipapep` (PEP) and `pipaprobe` (touch and pen) are published under MIT in [drivers/pipapep](drivers/pipapep/) and
[drivers/pipaprobe](drivers/pipaprobe/); their design, versions and evidence are in [docs/findings/](docs/findings/).

---

## Ecosystem / related work

Status of other pipa and SM8250/SM8150 Windows projects, as far as we could check. **[claim]** = stated in the
project's own README or notes, not verified by us. **[code]** = source available, hardware result not shown.
**[shown]** = backed by logs or releases.

| Project | What it is | State (as we understand it) |
|---|---|---|
| [nishant713/woa-pipa-v2](https://github.com/nishant713/woa-pipa-v2) | Windows on pipa: drivers (touch, backlight, battery, BT/Wi-Fi power), PEP based on QualcommPEP, UEFI PCIe init, GPU bring-up notes | [claim] PEP, touch and backlight working; GPU adapter started with a patched Qualcomm KMD, blocked on the zap-shader secure-mode exit. Detailed, valuable engineering notes. No license file yet. |
| [Project Silicium / Mu-Silicium](https://github.com/Project-Silicium/Mu-Silicium) | UEFI for Snapdragon phones and tablets, including pipa | [shown] the base of our images (a community pipa build). |
| [WOA-Project](https://github.com/WOA-Project) | Windows on ARM for Lumia and Surface Duo; Qualcomm platform packages (e.g. `windows_silicon_qcom_kona` for SM8250) and guides | [shown] general reference for Windows-on-Snapdragon bring-up. |
| [Project Aloha](https://github.com/Project-Aloha/windows_xiaomi_platforms) (nabu, Xiaomi Pad 5, SM8150) | the most complete Windows port for a Xiaomi tablet | [claim] stereo speakers, sensors and pen working; our reference for INF/ACPI layout. |
| [DevEslam1/woa-pipa](https://github.com/DevEslam1/woa-pipa) | continuation of woa-pipa-v2 with extra drivers (amplifiers, fuel gauge, Type-C, GPU helper) | [claim]/[code] new drivers without published hardware logs at the time we checked (2026-12-03). |
| [SILENT-KERNEL404/windows_oem_xiaomi_pipa](https://github.com/SILENT-KERNEL404/windows_oem_xiaomi_pipa) | packaging of the woa-pipa-v2 drivers | [code] same drivers as woa-pipa-v2. |
| [JopangJovan/windows_oem_xiaomi_umi](https://github.com/JopangJovan/windows_oem_xiaomi_umi) (Xiaomi Mi 10, SM8250) | Windows on SM8250 with ADSP/SLPI bring-up | [claim]/[code] main reference for our audio/sensor design (BSD-2-Clause-Patent). |
| [inciAli/UsbNabu](https://github.com/inciAli/UsbNabu) | Type-C / PD driver for PM8150B on nabu | [shown] releases; template for our charging plan (GPL-2.0, not copied). |
| [pipa-mainline/linux](https://github.com/pipa-mainline/linux), [sm8250-mainline](https://gitlab.com/sm8250-mainline/linux) | mainline Linux for pipa and SM8250 | [shown] our main hardware reference (device tree, rails, pins). |

Thank you to everyone above: much of what is known about this hardware comes from their published work.

---

## How to follow

- Watch or star this repository; progress lands in [docs/STATUS_LOG.md](docs/STATUS_LOG.md) and
  [docs/ROADMAP.md](docs/ROADMAP.md).
- Each test boot gets a report in [docs/boot-reports/](docs/boot-reports/).
- Issues are welcome for hardware facts, corrections and reproducible results (templates are provided). Please read
  [SECURITY.md](SECURITY.md) first and never post logs that contain network names, MAC addresses, serial numbers or
  other personal data.

## Credits

- [Project Silicium / Mu-Silicium](https://github.com/Project-Silicium/Mu-Silicium) (BSD-2-Clause-Patent and others) and the community pipa UEFI build our images are patched from.
- [Project Mu](https://microsoft.github.io/mu/) and [EDK II](https://github.com/tianocore/edk2) (BSD-2-Clause-Patent): build system for the DXE modules.
- [pipa-mainline/linux](https://github.com/pipa-mainline/linux), [sm8250-mainline](https://gitlab.com/sm8250-mainline/linux) and the Linux kernel (GPL-2.0): hardware reference; the PCIe PHY table is generated from Linux at build time and not shipped.
- [nishant713/woa-pipa-v2](https://github.com/nishant713/woa-pipa-v2): the first public Windows work on pipa and its notes.
- [DevEslam1/woa-pipa](https://github.com/DevEslam1/woa-pipa), [JopangJovan/windows_oem_xiaomi_umi](https://github.com/JopangJovan/windows_oem_xiaomi_umi) (BSD-2-Clause-Patent), [inciAli/UsbNabu](https://github.com/inciAli/UsbNabu) (GPL-2.0), [Project Aloha](https://github.com/Project-Aloha/windows_xiaomi_platforms), [WOA-Project](https://github.com/WOA-Project).
- [NikkaGames/QualcommPEP](https://github.com/NikkaGames/QualcommPEP) (MIT): studied as a reference for PEP interfaces; no code from it is in this repository.

None of the code in this repository is copied from the projects above; they are linked, not included.

## License

| Part | License |
|---|---|
| Code (drivers/, uefi/, acpi/, tools/), except the rows below | MIT, Copyright (c) 2026 cag56. See [LICENSE](LICENSE) |
| Documentation (docs/) | CC BY 4.0. See [docs/LICENSE](docs/LICENSE) |
| [drivers/pipadod](drivers/pipadod/) | MS-PL (derived from the Microsoft KMDOD sample). See [drivers/pipadod/LICENSE](drivers/pipadod/LICENSE) and `NOTICE` |
| [tools/gpuprobe](tools/gpuprobe/) | BSD-2-Clause-Patent, plus vendored third-party sources in `vendor/unixnu/` that keep their own `LICENSE` and authorship (UniXNU contributors). See [tools/gpuprobe/LICENSE](tools/gpuprobe/LICENSE) and `NOTICE` |
| Qualcomm, Xiaomi and Microsoft binaries (firmware, BSP drivers, UEFI images) | **Not included** and not covered by these licenses |

- Third-party code that we only link to is not covered by these licenses and is not distributed here. Files you generate
  from GPL sources (for example `uefi/tools/genphy.py` output) keep the license of their source.
- "Xiaomi", "Snapdragon", "Qualcomm" and "Windows" are trademarks of their owners; this project is not affiliated
  with any of them.
