# Roadmap

What comes next, in order, and what would count as done. There are no dates: this is spare-time research on one tablet.
What already works is in the [status table](STATUS.md); how it got there is in the [journey](JOURNEY.md).

## Next

### 1. The GPU for daily use

The driver runs for one session, started by hand (best run 73 minutes, 2026-12-28). In this order:

- longer sessions with every program allowed on the GPU: tried for a few minutes on 2026-12-28, without a crash;
- recovery after a GPU hang: written, never run on the tablet;
- the display switched off and on, and sleep;
- starting together with Windows, with a safe way back.

**Done when:** Windows starts with the GPU driver by itself, survives a day of normal use including sleep, and falls back
to the ordinary display after a failure.

### 2. More of the GPU

Direct3D 12, Direct3D 9, OpenGL and Vulkan for ordinary programs, x64 and x86 programs, smoother scrolling, page flipping
instead of copying each frame. Direct3D 9, Vulkan, x64 and x86 have passed with small test programs on the tablet; Direct3D 12
and OpenGL have only been tested on a PC.

**Done when:** each has run a real program on the tablet, with a report.

### 3. Sleep

Windows sleeps and wakes up but does not reach a deep state: the processor wakes again within microseconds. Sleep with
Wi-Fi active has never been tested.

**Done when:** a night on battery costs a few percent, measured, with Wi-Fi back in the morning.

### 4. The microphone

One short recording worked. Still to test: a long recording, repeated opening and closing, music at the same time.

**Done when:** those tests pass and the microphone is on by default.

## Later

- **Video decoding in hardware.** The first step, a read-only probe, passed on 2026-12-28. Nothing has been decoded yet.
- **Fast memory without a manual step.** It needs a rule that weighs heat and battery.
- **Automatic brightness.** The light sensor delivers values; nothing uses them yet.
- A control app for refresh rate and per-game settings.
- **Palm rejection for the pen.** In the driver, switched off.
- **Cameras and flashlight.** Drivers are built. They touch the power chip, so each needs a separate review first.
- **Pen charging.** The charging chip answers. The coil has never been switched on.
- **Clock after a full discharge.** The offset file has to be rewritten from Linux by hand.
- **A release that others can install.** It needs a base image that may be distributed, signed drivers, and a second person
  who follows the guide on another tablet.

## Safety limits today

- Charging stays at 5 V. Fast charging at 9 V does not work yet, and nobody should try it without a separate review.
- The start image is not flashed and the boot slot is not changed.

## Replaced

- Our own audio DSP loader (`pipadsp`): replaced by `pipa-audio` on 2026-12-14. The source stays as a record.

## Done

| Item | Date | Record |
|---|---|---|
| Automatic rotation, only with the GPU driver | 2026-12-28 | [sensors](boot-reports/sensors.md) |
| Windows brightness slider, with the GPU driver | 2026-12-25 | [status log](STATUS_LOG.md) |
| First programs and first desktop on the GPU | 2026-12-22 | [gpu](boot-reports/gpu.md) |
| Shutdown without a blue screen | 2026-12-19 | [status log](STATUS_LOG.md) |
| Accelerometer and gyroscope | 2026-12-17 | [sensors](boot-reports/sensors.md) |
| Clean sound | 2026-12-17 | [sound](boot-reports/sound.md) |
| Pen | 2026-12-16 | [pen](boot-reports/pen.md) |
| Correct clock at start | 2026-12-05 | [uefi/README.md](../uefi/README.md) |
| Wi-Fi and Bluetooth start by themselves | 2026-12-05 | [radio-autostart](boot-reports/radio-autostart.md) |
| Charging at about 14 W from the charger | 2026-12-05 | [a3](boot-reports/a3.md) |
