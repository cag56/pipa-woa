# pipa-sensors 1.0.3.2 (sensors behind the SLPI, ROOT\PIPA0009)

## Summary

| | |
|---|---|
| **What it does** | Starts the sensor processor of the SoC (SLPI), serves its file requests over FastRPC, subscribes to the sensors over QMI and passes them to Windows as HID sensors (through VHF). |
| **Status** | Accelerometer and gyroscope work on the tablet since 2026-12-17, the light sensor since 2026-12-26; 1.0.3.2 installed 2026-12-25. Auto rotation works only while our GPU driver runs (owner's check, 2026-12-28), because the basic display driver cannot rotate. The code is what ran except `src/elish_smc.asm`, which was written anew for this repository and has not run on the tablet. |
| **Hardware ID** | `ROOT\PIPA0009`, a software device made with [../../tools/pipa-rootdev](../../tools/pipa-rootdev) |
| **License** | BSD-2-Clause-Patent, see [LICENSE](LICENSE) |

## Risks

The driver starts a signed DSP image and writes to shared SoC state (SMMU, SMEM, AOSS QMP). A fault there can hang or restart the
tablet. It therefore does nothing until `pipa-audio` of the same boot says that it uses the same lock (`../pipa-common/pipa_soclock.h`),
so `pipa-audio` has to be installed and running.

## You must supply yourself

No firmware and no sensor registry is in this repository. The driver reads these files of **your own** tablet from
`System32\drivers\pipa-sensors`:

- the SLPI image, `slpi.mdt` and `slpi.b00`, `slpi.b01`, ...;
- `persist_sensors\`: `sns_reg.conf` and the `registry\` folder with the calibration of your tablet. The sensor processor also writes there.

Read these files, never write to the `persist` partition of the tablet.

## Install and uninstall

Build it ([../../docs/BUILDING.md](../../docs/BUILDING.md)), test-sign it, put the files in place, then from an elevated prompt:
`pipa-rootdev create ROOT\PIPA0009` and `pnputil /add-driver pipa-sensors.inf /install`. Uninstall:
`pnputil /delete-driver <oemNN.inf> /uninstall` and `pipa-rootdev remove ROOT\PIPA0009`.

## Registry parameters

`Services\PipaSensors\Parameters`: `SensorsEnable` (exactly 1 = run), `Disable`, `RotateEnable` (1 = accelerometer data goes to Windows;
0 is the default), `OffPollMs` (pause of the worker while the display is off, 0 = always 10 ms), `AxisFlags`, `StartDelayMs`.
The log is `%SystemRoot%\Temp\pipa-sensors.log`.

## Rollback

`SensorsEnable` 0, or an empty file `System32\drivers\pipa-sensors\disable`, or `Services\PipaSensors\Start` 4 (all work offline).

## Tests

`bash tests/run.sh` (Linux, any C11 compiler), `bash tests/mutate.sh` (every mutant must be killed) and `tests/sensors_host_test.c`.

## Origin

Based on lgs3137's `elish-sensors` 1.0.0.14 for the Xiaomi Pad 5 Pro,
[windows_oem_xiaomi_elish](https://github.com/lgs3137/windows_oem_xiaomi_elish) (`Sources/elish-sensors`, commit `f3f69b642665`), whose
files carry the SPDX line BSD-2-Clause-Patent. Files that start with `pipa_`, `src/elish_smc.asm` and everything in `tests/` are ours.
