# pipaprobe 1.0.0.52 (NT36532 touch + pen, ACPI\PIPA0001)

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
