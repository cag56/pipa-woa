# drivers

Windows 11 ARM64 kernel drivers written for the Xiaomi Pad 6. Most are KMDF,
talk to the hardware directly through MMIO described in ACPI, and keep every new behaviour behind a registry switch
that defaults to off. Every driver README has the same layout (Summary, Install and uninstall, Registry parameters, Rollback, Evidence, Details); where a fact is unknown it says `TBD`. Build: [../docs/BUILDING.md](../docs/BUILDING.md). License: MIT, except `pipadod` (MS-PL) and `pipa-audio`, `pipa-sensors`, `pipa-common` (BSD-2-Clause-Patent); see [../THIRD_PARTY.md](../THIRD_PARTY.md). The GPU driver is in [../gpu/](../gpu/).

| Driver | Hardware | What it does | State |
|---|---|---|---|
| [pipabl](pipabl/) 1.0.0.5 | KTZ8866 backlight on QUP1 SE3 (I2C), ACPI `PIPA0005` | Brightness through a GENI engine driven directly in FIFO mode; level cap, boot level, display on/off; the Windows slider works while the GPU driver runs | ✅ in daily use |
| [pipachg](pipachg/) 1.0.0.6 | PMIC extension device `ACPI\QCOM25CE` | Upper filter that raises the input current limit behind safety gates (about 14 W), with temperature steps | ✅ charging 14 W step |
| [pipasmmu](pipasmmu/) 1.0.0.5 | apps SMMU (MMU-500), PCIe0 wrapper | Read-only check of the SMMU route and BDF→SID table that the UEFI created; writes only with explicit switches and automatic rollback; produces the gate files used before the Wi-Fi driver is enabled (`smmu-run.cmd`) | ✅ read mode used in boots 3-6 |
| [pipaaw](pipaaw/) 0.1.0.1 | 4× Awinic AW88261 amplifiers, ACPI `PIPA0007` | Read-only probe: chip IDs and status registers | replaced by pipa-audio, never run |
| [pipadsp](pipadsp/) 0.1.0.5 | ADSP / SLPI (TrustZone PAS) | Read-only SMEM/TCSR reads and a whitelisted SCM probe; exactly one `smc` instruction | replaced by pipa-audio and pipa-sensors; its read-only stages ran 2026-12-05 |
| [pipaprobe](pipaprobe/) 1.0.0.54 | Novatek NT36532 touch and pen controller on QUP0 SE4 (SPI), ACPI `PIPA0001` | Loads the touch firmware (not included), reports multi-touch and the Smart Pen (pressure, buttons) through `hidclass`+`mshidkmdf`; watchdog and reload on resume | ✅ touch in daily use, pen works since 2026-12-16 |
| [pipapep](pipapep/) 3.0.0.46 | SM8250 power management (PoFx PEP), ACPI `PIPA0002` | Boot-start Power Engine Plugin: device PEP, CPU clocks through the EPSS with fail-safe and a thermal limiter, Bluetooth UART clock; modules for sleep, memory clock and L3 are off by default | ✅ in daily use; the published text has two rewritten helpers and has not run |
| [pipa-audio](pipa-audio/) 1.0.8.0 | ADSP, 4× AW88261, microphone, ACPI `PIPA0008` | Starts the ADSP and plays through the four speakers; microphone behind `MicEnable` (default off) | ✅ speakers; microphone: one short test |
| [pipa-sensors](pipa-sensors/) 1.0.3.2 | SLPI sensors, `ROOT\PIPA0009` | Accelerometer, gyroscope and light sensor for Windows | ✅; auto rotation only while the GPU driver runs |
| [pipa-common](pipa-common/) | | Code that pipa-audio and pipa-sensors share | |
| [inf-only](inf-only/) | USB host side | `pipaxhci`, `pipausb`, `pipahid`, `pipanet`: bind inbox Windows drivers (xHCI without the Qualcomm filter, hubs, HID, RNDIS/NCM tethering; storage: driver there, not tested) to the device IDs the image does not index. No code | ✅ in daily use |

Also here: [pipadod](pipadod/) (display-only WDDM driver, MS-PL, see its `LICENSE`). Qualcomm platform drivers are third-party and are not redistributed.

Some source comments may still be terse; the authoritative explanations are in [../docs/findings/](../docs/findings/).
