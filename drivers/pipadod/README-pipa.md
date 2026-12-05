# pipadod 0.1 - display-only WDDM driver for pipa (Xiaomi Pad 6, SM8250), Windows 11 ARM64

## Summary

| | |
|---|---|
| **What it does** | Display-only WDDM driver (fork of the Microsoft KMDOD sample) on the UEFI framebuffer; stages for EDID, 60/120 Hz modes and scaling. |
| **Status** | ⏳ experimental, not in daily use; no hardware evidence published |
| **Hardware ID** | `ACPI\PIPA0D0D` (`\_SB.PDOD`, SSDT `PIPADOD0`) |
| **License** | MS-PL (see `LICENSE` and `NOTICE`) |

## Install and uninstall

`pipadod.cmd install [b]` and `pipadod.cmd disable`; see below.

## Registry parameters

`HKLM\SYSTEM\CurrentControlSet\Services\pipadod\Parameters`: stage, `PreferHz`, `VSyncTimer`, `SyncPresent`, `StatsSec`, `ManualFb`; see below.

## Rollback

`pipadod.cmd rollback` (see below).

## Evidence

None published yet.

---

## Details

A fork of `microsoft/Windows-driver-samples` `video/KMDOD` (commit d49bb7d). **License: MS-PL** (see `LICENSE`), not MIT.
See `NOTICE`. The stock import is the baseline; all pipa-specific changes are on top of it.

- Device: `ACPI\PIPA0D0D` = `\_SB.PDOD`, defined by the SSDT `PIPADOD0` (UEFI `PipaDodSsdtDxe`, ACPI v31, `acpi/`).
- Framebuffer: UEFI GOP at 0x9C000000, 1800x2880 BGRA, portrait; taken over with `DxgkCbAcquirePostDisplayOwnership`.
- Settings and journal: `HKLM\SYSTEM\CurrentControlSet\Services\pipadod\Parameters` (REG_DWORD).

| Stage | What it enables |
|---|---|
| 1 (default) | D1: stock KMDOD behaviour plus a journal (`Post*`, `StartStep`, `Res*`, `FbMapType`) |
| 2 | EDID (DTD 60 Hz, 364.90 MHz, 148x237 mm), target mode 60/1, VSync timer, synchronous present, rotations 0/90/180/270 |
| 3 | + 120/1 mode (switch in Settings) |
| 4 | + source modes 1200x1920 (x1.5) and 900x1440 (x2), NEON scaling in PresentDisplayOnly |

Other parameters: `PreferHz` 60/120, `VSyncTimer` 0/1, `SyncPresent` 0/1, `StatsSec` 1..600 (default 10; every flush writes
the SYSTEM hive), `ManualFb` 0/1 (D2), `MdssIrq` (ignored in 0.1). Counters: `PresentCount`, `PresentSkipped`,
`PresentOverrun`, `FpsX10`, `PresentUsAvg/Max`, `VsyncCount/Late/Missed/Toggles`, `VsyncHz`, `Commit*`.

Build: CI builds an ARM64 artifact (`pipadod.sys/.inf`, `pipadod.cmd`, `tools/membench.exe`, `*.asl`); signing is done offline.
No binaries are included in this repository. Offline checks: `tools/mkedid.py --check`, `tools/scaletest/run.sh`
(NEON equals the reference, 4 rotations, dirty rects).
Control from Windows: `pipadod.cmd install [b]|status|stage N|hz 60|hz 120|manualfb 0|1|disable|enable|rollback`.
`install` stops if `System32\acpitabl.dat` already contains PIPA0D0D (variant b): together with the DOD image (variant a)
PDOD would be defined twice. `manualfb 1` is refused in that case as well: variant (b) has no DXE gate that checks the GOP layout.
