# Sensors and automatic rotation (2026-12-17 to 2026-12-28)

**Status: partly.** Accelerometer, gyroscope and light sensor deliver data. Magnetometer and proximity gave none.
Automatic rotation works **only while our GPU driver runs**; with the ordinary display driver it does not.

Every line says how it is known: **[log]** a machine log, **[maintainer]** seen by the maintainer.

## The sensors

The sensors are behind a second DSP (SLPI). The driver `pipa-sensors` starts it and passes the readings to the Windows
sensor stack. It derives from the sensor driver of
[lgs3137/windows_oem_xiaomi_elish](https://github.com/lgs3137/windows_oem_xiaomi_elish). The firmware and the calibration
data come from the tablet itself and are not in this repository.

| Date | Result |
|---|---|
| 2026-12-17, boot 8 | Installed, switched off |
| 2026-12-17, boot 9 | Switched on: accelerometer and gyroscope give live data. Magnetometer and proximity give none **[log]** |
| 2026-12-19, boot 10 | Check passed again **[log]** |
| 2026-12-25 | Version 1.0.3.2 installed and checked. It polls less while the display is off (not measured on the tablet) **[log]** |
| 2026-12-26 | Light sensor: 0 to 4361 lux in 135 readings **[log]** |

Automatic brightness has not been tried.

## Automatic rotation

- With the ordinary display driver (Microsoft Basic Display) Windows does not rotate. Windows reports the screen as
  type "other" there, not as a built-in panel **[log, 2026-12-17]**, and automatic rotation is only offered for built-in
  panels.
- On 2026-12-28 the maintainer turned the tablet while our GPU driver was running, and the picture followed on all four
  sides **[maintainer]**. The log of that start shows only the first turn **[log]**, so the four sides rest on the
  maintainer's observation.
- What turns the picture is **not proven**. Most likely it is Windows itself, because the GPU driver presents the panel
  as built in.
- Turning the picture by hand in the Windows settings worked on all four sides on 2026-12-25, also with the GPU driver
  **[maintainer]**.

The GPU driver is started by hand and is not for daily use yet, so neither is automatic rotation. See [gpu.md](gpu.md).
