# GPU: Adreno 650 (2026-12-20 to 2026-12-28)

**Status: partly.** The GPU draws the Windows desktop, the Start menu, the touch keyboard, Explorer and Edge. The longest
run so far is 73 minutes without a hang. It is **started by hand for one session and not ready for daily use**: after a
normal start Windows still runs on Microsoft Basic Display.

Every line says how it is known: **[log]** a machine log, **[maintainer]** seen by the maintainer.

## The best run: 2026-12-28

| | |
|---|---|
| Package | 1.0.108.1 |
| Length | 73 minutes on the GPU, ended by the maintainer **[log]** |
| Frames | 20,501 **[log]** |
| Hangs | 0 **[log]** |
| GPU clock | 305, 525, 587 and 670 MHz, each confirmed by reading the clock back **[log]** |
| Memory | 2736 MHz for the last 26 minutes (1558 s) **[log]** |
| Highest temperature | 70.5 °C for the whole chip **[log]** |
| Battery | 64 % to 51 %, no cable **[log]** |
| Programs drawn by the GPU | desktop, Start menu, touch keyboard, Explorer and Edge, about 5 minutes each before the next one was added; one x64 test program **[log]** |
| Impression | Explorer "fine, but not very smooth" at 525 MHz with slow memory; "smoother" once memory ran at 2736 MHz; music clean at 670 MHz **[maintainer]** |

| Clock | Memory | Time per test drawing | Time per frame copy | Highest GPU temperature |
|---|---|---|---|---|
| 305 MHz | slow | 5.1 ms | not measured | 33.5 °C |
| 525 MHz | slow | 3.9 ms | 3.97 ms | 48.7 °C |
| 525 MHz | 2736 MHz | 4.2 ms | 2.59 ms | 45.1 °C |
| 587 MHz | 2736 MHz | 3.8 ms | 2.80 ms | 38.9 °C |
| 670 MHz | 2736 MHz | 3.7 ms | 2.73 ms | 54.9 °C |

All values are from the log of this one start. 670 MHz ran for under 6 minutes and was hardly faster than 587 MHz in
this test. The first try on the same day stopped after about 3 minutes at 305 MHz: a shared-surface test failed because
of a fault in our Direct3D 11 library. The screen went back to the old driver cleanly.

## The newer build: evening of 2026-12-28

| | |
|---|---|
| Package | 1.0.118.1 |
| Length | 41 minutes on the GPU, ended by the maintainer **[log]** |
| Frames, hangs | 17,331 frames, 0 hangs **[log]** |
| GPU clock | 305, then 525 MHz **[log]** |
| Highest temperature | 74.8 °C **[log]** |
| Battery | 71 % to 64 % **[log]** |
| Programs added one by one | Start menu, the taskbar's flyout host, Explorer, Edge **[log, maintainer]** |
| Test programs | x64, x86, Vulkan (ARM64, x64, x86), Direct3D 9 (ARM64, x64, x86): all pass **[log]** |
| Every program allowed, last minutes | Store, Settings, Clock, Edge, Notepad and others on the GPU, 0 crashes **[log]**; "all fine" **[maintainer]** |
| Video in Edge | looked smooth, decoded by the processor **[maintainer]** |

The shared-surface test that stopped the first try of the day now passes (20 shared pictures). The taskbar's flyout host
restarted by itself once, without a crash record; the cause is not known. The steps for the brightness slider and for
switching the display off were skipped.

## How it works

- The **kernel driver** is a port of the Adreno 740 driver from
  [SharkyWoA](https://github.com/SharkyWoA), through the Adreno 650 work of
  [nishant713](https://github.com/nishant713/woa-pipa-v2) and
  [JopangJovan](https://github.com/JopangJovan/windows_oem_xiaomi_umi), with our changes for this tablet and this
  Windows build. Licence: AGPL-3.0-or-later.
- **Direct3D 11** is handled by a library based on [DXVK](https://github.com/doitsujin/dxvk) (through
  [anonymix007/dxvk](https://github.com/anonymix007/dxvk)), which translates to Vulkan;
  **Vulkan** is handled by Turnip from [Mesa](https://www.mesa3d.org/).
- The GPU copies each finished frame into the screen memory. The panel runs at 120 Hz.
- Only programs on a list use the GPU. All others are refused and stay on the software path. Allowing every program was
  tried once, for a few minutes.

Origins and licences of every part: [THIRD_PARTY.md](../../THIRD_PARTY.md).

## The way there

### First driver: based on elish-rgpu (20 to 24 December)

This driver came from [lgs3137/windows_oem_xiaomi_elish](https://github.com/lgs3137/windows_oem_xiaomi_elish) and
[sjkxciuciu/WOA-AT-ELISH](https://github.com/sjkxciuciu/WOA-AT-ELISH).

| Date | Result |
|---|---|
| 2026-12-20 | Read-only probe passes. The driver itself fails to load (device code 31); the GPU is not touched **[log]** |
| 2026-12-21 | The driver loads. In the evening the GPU's power controller (GMU) runs under Windows for the first time, and the start sequence passes up to stage 9 of 12 **[log]** |
| 2026-12-22, morning | All 12 stages pass, the GPU leaves secure mode, and a 64 x 64 test picture is correct **[log]** |
| 2026-12-22, 11:35 | **First programs on the GPU**: Vulkan fill, copy and triangle, then Direct3D 11. All 12 test programs pass; Direct3D 11 matches the Microsoft software renderer on 164 test lines **[log]** |
| 2026-12-22, evening | First desktop through our display path, drawn by the CPU, 234 frames. Then the **first desktop drawn by the GPU**, for about a minute; it froze when the picture was turned. The screen went back to the old driver by itself **[log, maintainer]** |
| 2026-12-23 | 15 minutes of desktop on the GPU. First frame copied by the GPU instead of the CPU. Several stops by our own temperature and time limits **[log]** |
| 2026-12-24 | Desktop with GPU copies and four orientations passes. The panel is measured at 119.999 Hz **[log]** |

A later test of page flipping counts as passed only by the maintainer's decision: the registers showed the switch, but the
test squares were not seen on the screen.

### Second driver: Adreno650 (since 25 December)

| Date | Clock | Result |
|---|---|---|
| 2026-12-25 | 305 MHz | Four short tries, the last one 5 minutes: pass **[log]** |
| 2026-12-25 | 305 MHz | 30 minutes and all four orientations, 0 hangs: pass. The Windows brightness slider changes the real backlight (range 600 to 1500, floor 200) **[log, maintainer]** |
| 2026-12-26 | 305 MHz | 32 minutes. The frame is now copied by the GPU: 3.7 ms instead of 11 ms. Highest temperature 84.1 °C, from the processor while Settings opened: pass **[log]** |
| 2026-12-26 | 525 MHz | 30 minutes, 8043 frames, 0 hangs, highest 79.0 °C: pass. Our test window ran at 119.7 frames per second at rest; 118.6 while scrolling, with 6 % of frames missed **[log]** |
| 2026-12-27 | 525 MHz | 10 minutes, then Windows shut down by itself with our driver still on screen: pass **[log, maintainer]** |
| 2026-12-27 | 525 MHz | 32 minutes, of which 11 minutes with memory at 2736 MHz, for the first time together: pass **[log]** |
| 2026-12-28 | up to 670 MHz | First try stopped by our own test; the second is the best run above |
| 2026-12-28, evening | 305, 525 MHz | 41 minutes with the newer package 1.0.118.1, 0 hangs: pass |

## What does not work yet

- Starting by itself with Windows, and surviving sleep or the display being switched off.
- Recovery after a GPU hang: written, never run on the tablet. The way out is a full power-off.
- Direct3D 12 and OpenGL: tested on a PC only.
- Direct3D 9 and Vulkan: small test programs pass, no ordinary program has been tried with them.
- x64 and x86 programs in general: only test programs ran. No game has been tried.
- Hardware video decoding: a read-only probe passed, nothing has been decoded.
- Charging while the GPU and fast memory are in use: not tried.

[gpu/](../../gpu/) holds our patches for 1.0.108.1, the package of the 73-minute run, and a script that fetches the public
base they apply to. The newer package is not published yet.
