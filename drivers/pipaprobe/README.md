# pipaprobe 1.0.0.52 (NT36532 touch + pen, ACPI\PIPA0001)

## Summary

| | |
|---|---|
| **What it does** | KMDF HID minidriver for the Novatek NT36532 touch controller (SPI, GENI FIFO mode): firmware load, multi-touch, watchdog and reload on resume; optional Smart Pen 2 support. |
| **Status** | ✅ touch in daily use (1.0.0.52 source; 1.0.0.30 tested on device); ⏳ pen not run on hardware |
| **Hardware ID** | `ACPI\PIPA0001` (`probe.asl`; `spi4.asl` is the SPI4 node) |
| **License** | MIT |

## Install and uninstall

Test-signed builds only (this repository ships no binaries): build it ([../../docs/BUILDING.md](../../docs/BUILDING.md)), test-sign, then from an elevated prompt `pnputil /add-driver pipaprobe.inf /install`. Uninstall: `pnputil /delete-driver <oemNN.inf> /uninstall` (find the name with `pnputil /enum-drivers`).

## Registry parameters

`Parameters\PenMode` (0 touch only, 1 pen, 2 statistics), `PenDock`, `PenBtn2`, `PenTilt`, `PenHall`; see `pipaprobe.inf`.

## Rollback

`PenMode` 0 (default) is touch only; uninstall the driver to remove touch support.

## Evidence

[docs/STATUS_LOG.md](../../docs/STATUS_LOG.md) (touch bring-up, 2026-11-08 and later); host tests in `tests/`.

---

## Details

KMDF HID minidriver (under `hidclass` + `mshidkmdf`) for the Novatek NT36532 touch controller of the Xiaomi Pad 6,
on QUP wrap0 SE4 (SPI, `0x990000`). The driver enables the SE4 clocks and pins itself (GCC/TLMM via MMIO described in
`probe.asl`), drives the GENI SPI engine directly in FIFO mode, loads the touch firmware into the chip, and reports
touch (and, optionally, pen) through a HID report descriptor.

- Touch firmware is **not** included. The driver loads it from `C:\pipa\fw\nt36532_tianma.bin`; take it from the
  device's own firmware.
- `probe.asl` (PRB0) and `spi4.asl` (SPI4 node for the inbox Qualcomm SPI driver, `_DEP` on PRB0) are SSDT fragments
  merged into the DSDT.
- Pen (Xiaomi Smart Pen 2): `Parameters\PenMode` — 0 (default) = touch only, exactly as before; 1 = HID pen collection
  + `HOST_CMD 0x7B 0x01` after each firmware load; 2 = statistics only (`Pen_*` values, no pen reports, no extra SPI write).
  `PenDock`, `PenBtn2`, `PenTilt`, `PenHall` are read only when `PenMode` is 1 or 2; all default to 0. See `pipaprobe.inf`.
- Diagnostics are written as `Th_*`, `Fw_*`, `Wd_*`, `Pen_*`, `Hall_*` values under the device's `Device Parameters` key.
- Pen packet parsing is in `pen.h` (no WDK dependencies), shared with the host tests.

Host tests (Linux, any C11 compiler): `bash tests/run.sh` (pen parser, pen command state machine, pen frame
accounting, source invariants), `bash tests/mutate.sh` (every mutant must be killed).

Register names (`SE_GENI_*`, `SE_SPI_*`) and Novatek event codes follow the public Linux `qcom-geni-se`/`spi-geni-qcom`
and `nt36xxx` sources; no code was taken from them.
