# drivers

Windows 11 ARM64 kernel drivers written for the Xiaomi Pad 6. All are KMDF (except `pipasmmu`, a legacy service),
talk to the hardware directly through MMIO described in ACPI, and keep every new behaviour behind a registry switch
that defaults to off. Every driver README has the same layout (Summary, Install and uninstall, Registry parameters, Rollback, Evidence, Details); where a fact is unknown it says `TBD`. Build: [../docs/BUILDING.md](../docs/BUILDING.md). License: MIT (except `pipadod`: MS-PL).

| Driver | Hardware | What it does | State |
|---|---|---|---|
| [pipabl](pipabl/) 1.0.0.2 | KTZ8866 backlight on QUP1 SE3 (I2C), ACPI `PIPA0005` | Brightness control through a GENI engine driven directly in FIFO mode; level cap, boot level, display on/off handling; `scripts/brightness.ps1` for the user side | ✅ in daily use |
| [pipachg](pipachg/) 1.0.0.6 | PMIC extension device `ACPI\QCOM25CE` | Upper filter that raises the input current limit behind safety gates (about 14 W), with temperature steps | ✅ charging 14 W step |
| [pipasmmu](pipasmmu/) 1.0.0.5 | apps SMMU (MMU-500), PCIe0 wrapper | Read-only check of the SMMU route and BDF→SID table that the UEFI created; writes only with explicit switches and automatic rollback; produces the gate files used before the Wi-Fi driver is enabled (`smmu-run.cmd`) | ✅ read mode used in boots 3-6 |
| [pipaaw](pipaaw/) 0.1.0.1 | 4× Awinic AW88261 amplifiers on QUP0 SE1/SE3, ACPI `PIPA0007` | Read-only probe: chip IDs and status registers. Never writes an amplifier register | ⏳ built, not run |
| [pipadsp](pipadsp/) 0.1.0.5 | ADSP / SLPI (TrustZone PAS) | Skeleton of the DSP loader; in this build read-only SMEM/TCSR reads and a whitelisted, value-only SCM probe (mode 2); the binary contains exactly one `smc` instruction | 🔧 read-only stages run (S1-A, A2, B, D PASS); ADSP not started, no sound |
| [pipaprobe](pipaprobe/) 1.0.0.52 | Novatek NT36532 touch controller on QUP0 SE4 (SPI), ACPI `PIPA0001` | Enables SE4 clocks/pins, drives GENI SPI in FIFO mode, loads the touch firmware (not included) and reports multi-touch through `hidclass`+`mshidkmdf`; watchdog and reload on resume; Smart Pen 2 as a HID pen behind `PenMode` (default off) | ✅ touch in daily use, pen opt-in |
| [pipapep](pipapep/) 3.0.0.27 | SM8250 power management (PoFx PEP), ACPI `PIPA0002` | Boot-start Power Engine Plugin: device PEP whitelist (USB-C connector), read-only EPSS/TSENS, CPU P-states through the EPSS LUT index with fail-safe and a stepped thermal limiter; BT UART (SE6), Wi-Fi PEP interfaces, TSENS cap and direct EPSS modules all behind switches that default to off | ✅ V2 in daily use; CPU stages opt-in |
| [inf-only](inf-only/) | USB host side | `pipaxhci`, `pipausb`, `pipahid`, `pipanet`: bind inbox Windows drivers (xHCI without the Qualcomm filter, hubs, storage, HID, RNDIS/NCM tethering) to the device IDs the image does not index. No code | ✅ in daily use |

Also here: [pipadod](pipadod/) (display-only WDDM driver, MS-PL, see its `LICENSE`). Qualcomm platform drivers are third-party and are not redistributed.

Some source comments may still be terse; the authoritative explanations are in [../docs/findings/](../docs/findings/).
