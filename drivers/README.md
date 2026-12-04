# drivers

Windows 11 ARM64 kernel drivers written for the Xiaomi Pad 6. All are KMDF (except `pipasmmu`, a legacy service),
talk to the hardware directly through MMIO described in ACPI, and keep every new behaviour behind a registry switch
that defaults to off. Build: [../docs/BUILDING.md](../docs/BUILDING.md). License: MIT.

| Driver | Hardware | What it does | State |
|---|---|---|---|
| [pipabl](pipabl/) 1.0.0.2 | KTZ8866 backlight on QUP1 SE3 (I2C), ACPI `PIPA0005` | Brightness control through a GENI engine driven directly in FIFO mode; level cap, boot level, display on/off handling; `scripts/brightness.ps1` for the user side | ✅ in daily use |
| [pipasmmu](pipasmmu/) 1.0.0.5 | apps SMMU (MMU-500), PCIe0 wrapper | Read-only check of the SMMU route and BDF→SID table that the UEFI created; writes only with explicit switches and automatic rollback; produces the gate files used before the Wi-Fi driver is enabled (`smmu-run.cmd`) | ✅ read mode used in boots 3-6 |
| [pipaaw](pipaaw/) 0.1.0.1 | 4× Awinic AW88261 amplifiers on QUP0 SE1/SE3, ACPI `PIPA0007` | Read-only probe: chip IDs and status registers. Never writes an amplifier register | ⏳ built, not run |
| [pipadsp](pipadsp/) 0.1.0.2 | ADSP / SLPI (TrustZone PAS) | Skeleton of the DSP loader; in this build only a whitelisted, value-only SCM probe (mode 2); the binary contains exactly one `smc` instruction | ⏳ built, not run |
| [inf-only](inf-only/) | USB host side | `pipaxhci`, `pipausb`, `pipahid`, `pipanet`: bind inbox Windows drivers (xHCI without the Qualcomm filter, hubs, storage, HID, RNDIS/NCM tethering) to the device IDs the image does not index. No code | ✅ in daily use |

Not here: `pipapep` (PEP) and `pipaprobe` (touch and pen) are working drivers whose sources are not published yet
(see the README); Qualcomm platform drivers are third-party and are not redistributed.

Some source comments may still be terse; the authoritative explanations are in [../docs/findings/](../docs/findings/).
