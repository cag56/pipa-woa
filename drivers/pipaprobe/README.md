# pipaprobe 1.0.0.54 (NT36532 touch + pen, ACPI\PIPA0001)

## Summary

| | |
|---|---|
| **What it does** | KMDF HID minidriver for the Novatek NT36532 touch controller (SPI, GENI FIFO mode): firmware load, multi-touch, watchdog and reload on resume; optional Smart Pen 2 support. |
| **Status** | Works on the tablet: touch in daily use, Smart Pen since 2026-12-16; this version (1.0.0.54, slower polling with the display off, palm rejection) installed 2026-12-25. The code is what ran, with comments translated and a few names changed; this exact text was built but not run on the tablet. |
| **Hardware ID** | `ACPI\PIPA0001` (`probe.asl`; `spi4.asl` is the SPI4 node) |
| **License** | MIT |

## Install and uninstall

Test-signed builds only (this repository ships no binaries): build it ([../../docs/BUILDING.md](../../docs/BUILDING.md)), test-sign, then from an elevated prompt `pnputil /add-driver pipaprobe.inf /install`. Uninstall: `pnputil /delete-driver <oemNN.inf> /uninstall` (find the name with `pnputil /enum-drivers`).

## Registry parameters

`Parameters\PenEnable` (main switch of the pen, 1 = on), `PenMode` (0 touch only, 1 pen, 2 statistics), `PenDock`, `PenBtn2`, `PenTilt`, `PenHall`,
`OffPollMs` (poll step in ms while the display is off, 0 = always 1 ms), `PalmReject` (1 = contacts the firmware calls a palm are sent without confidence); see `pipaprobe.inf`.

## Rollback

`PenEnable` 0 is touch only (restart the device afterwards); `OffPollMs` 0 and `PalmReject` 0 give the behaviour of 1.0.0.53; uninstall the driver to remove touch support.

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
- Pen (Xiaomi Smart Pen 2): `Parameters\PenEnable` 1 and `PenMode` 1 (both set by the INF) = HID pen collection
  + `HOST_CMD 0x7B 0x01` after each firmware load; `PenMode` 2 = statistics only (`Pen_*` values, no pen reports, no extra
  SPI write); 0 in either value = touch only. `PenDock`, `PenBtn2`, `PenTilt`, `PenHall` are read only when the pen is on;
  all default to 0. See `pipaprobe.inf`.
- Diagnostics are written as `Th_*`, `Fw_*`, `Wd_*`, `Pen_*`, `Hall_*` values under the device's `Device Parameters` key.
- Pen packet parsing is in `pen.h`, the touch decisions in `touch.h` (no WDK dependencies), shared with the host tests.

Host tests (Linux, any C11 compiler): `bash tests/run.sh` (pen parser, pen command state machine, pen frame
accounting, touch frames and polling, source invariants), `bash tests/mutate.sh` (every mutant must be killed).

Register names (`SE_GENI_*`, `SE_SPI_*`) and Novatek event codes follow the public Linux `qcom-geni-se`/`spi-geni-qcom`
and `nt36xxx` sources; no code was taken from them.

The shape of the driver (a HID minidriver under `hidclass` and `mshidkmdf`, power policy left to `hidclass`, a contact
reported once more with `TipSwitch` 0 when it is lifted) follows [map220v/nt36523_win](https://github.com/map220v/nt36523_win)
(MIT, Copyright (c) 2020 Gustave Monce). See [THIRD_PARTY.md](../../THIRD_PARTY.md).
