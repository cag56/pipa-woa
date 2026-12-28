# pipaaw 0.1.0.1 — AW88261 probe (ACPI\PIPA0007), stage S1 of the pipa audio plan

## Summary

| | |
|---|---|
| **What it does** | Read-only probe of the four Awinic AW88261 audio amplifiers (chip ID and status registers). Never writes an amplifier register. |
| **Status** | Replaced by [pipa-audio](../pipa-audio/), which drives the amplifiers since 2026-12-17. Kept as a small read-only example; it was built, never run on the tablet (0.1.0.1) |
| **Hardware ID** | `ACPI\PIPA0007` (SSDT `acpi/amps.asl`) |
| **License** | MIT |

## Install and uninstall

Test-signed builds only (this repository ships no binaries): build it ([../../docs/BUILDING.md](../../docs/BUILDING.md)), test-sign, then from an elevated prompt `pnputil /add-driver pipaaw.inf /install`. Uninstall: `pnputil /delete-driver <oemNN.inf> /uninstall` (find the name with `pnputil /enum-drivers`).

## Registry parameters

`Enum\ACPI\PIPA0007\0\Device Parameters`: `AwMode` (0), `ResetCtl` (0), `BusKHz` (400), `PinMux` (1), `BusMask` (3); table below.

## Rollback

Uninstall the driver or leave `AwMode` at 0 (snapshot only, no I2C).

## Evidence

None yet (not run). Host checks only.

---

## Details

What it does: maps QUP0 SE1 (0x984000) and SE3 (0x98C000) from `_CRS`, votes their GCC clocks (OR only),
initialises the GENI engines in FIFO/polling mode (code = pipabl.c, which works on this tablet), and reads
chip ID 0x2113 plus SYSST/SYSCTRL/SYSCTRL2/I2SCTRL1-3/VBAT/TEMP/PVDD of the four amps
(0x36/0x37 on SE1, 0x34/0x35 on SE3). Results go to `Enum\ACPI\PIPA0007\0\Device Parameters` as `Aw_*`.

What it never does: write any amplifier register, read SYSINT (0x02, read clears), soft reset, load the
ACF table, unmute, touch the volume, enable an interrupt, register with PoFx/PEP, clear a GCC vote bit,
touch the TDM pins 133-137 (read only).

| Value | Default | Meaning |
|---|---|---|
| AwMode | 0 | 0 = snapshot (GCC, TLMM, SE regs only if already clocked; no I2C). 1 = + clocks, pin mux, SE init, I2C reads. ≥2 = refused (Aw_Err2=0xD2), acts as 1 |
| ResetCtl | 0 | 0 = reset GPIOs 144/62/6/78 only read. 1 (B3) = only for an amp that NACKed/timed out AND whose pin reads physically low (io bit0 = 0): OUT=0, OE, 1 ms, OUT=1, 2 ms, re-read ID as `AwNN_Id2` |
| BusKHz | 400 | 400 (DTS) or 100 |
| PinMux | 1 | mux GPIO 4/5 (qup1), 119/120 (qup3) to f1 if not already; only after the SE reports I2C firmware and FIFO on |
| BusMask | 3 | bit0 SE1, bit1 SE3 |

Key outputs: `Aw_Err` (0xFFFF = died midway), `Aw_State` (bit 0x100<<i = amp i answered 0x2113),
`Aw_Vote_before`/`Aw_Vote` (GCC 0x152008), `Aw_Se1_*`/`Aw_Se3_*` (FwRev, IfDis, Err; Err 13 = SE not I2C
firmware, 14 = FIFO disabled -> GPI DMA needed, 15 = no 19.2 MHz source), `Aw36_Id` … `Aw35_Id`
(0xE000x = error x: 3 address NACK, 2 timeout), `AwNN_01`…`AwNN_23`, `AwNN_RstCtl/RstIo/IntCtl/IntIo`,
`Aw_G133`…`Aw_G137` (TDM pins: ctl | io<<16).

Files:
- `pipaaw.c`, `pipaaw.inf`, `pipaaw.vcxproj` — CI: `.github/workflows/pipaaw.yml` (same as pipabl.yml).
- `acpi/amps.asl` — SSDT-PIPAAUD0-01, `\_SB.AMPS`; `iasl -tc` 0 errors.
- `tools/aw_acf2h.py` — ACF -> C table for the later power-down init stage (S3). The output
  `aw_acf_gen.h` is Xiaomi/Awinic-derived: `.gitignore`d, never committed. It forces PWDN|AMPPD|HMUTE and
  max attenuation and drops reg 0x00. Not used by 0.1.

PEP: nothing needed for S1 (no PoFx, own clock vote, like pipabl). The ADSP stage is described in the project roadmap (docs/ROADMAP.md)
(pipapep `Pep_QcIfaces` must publish {55beca03} before any consumer's AddDevice; qcfakepep is not usable as is).
