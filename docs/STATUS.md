# Status, line by line

[Back to the README](../README.md)

In Windows, on one tablet. The date in each line is the day of the test that shows it.

## Works

| Part | Date | What was seen |
|---|---|---|
| **Pen** (Xiaomi Smart Pen 2) | 2026-12-16 | Draws, with pressure and buttons. Palm rejection is off. [Report](boot-reports/pen.md) |
| **Speakers** | 2026-12-17 | All four, clean up to 100 % by ear, with test tone and music. Still clean on 2026-12-28. [Report](boot-reports/sound.md) |
| **Microphone** | 2026-12-20 | One short test: a 10-second recording was audible and normal. Off by default. [Report](boot-reports/microphone.md) |
| Touch | 2026-12-28 | Multi-touch; the touch keyboard opens on a tap |
| Wi-Fi | 2026-12-29 | Wi-Fi client and mobile hotspot: works (checked by the owner on 2026-12-28). Since 2026-12-29 the Wi-Fi driver is set to start together with Windows: the first of five planned checks passed, SSH answered about 70 s after the start instead of about 114 s. Needs our UEFI image and a Qualcomm driver that is not included |
| Bluetooth headphones (A2DP) | 2026-12-04 | More than 60 minutes together with Wi-Fi. The radio starts by itself, last checked on 2026-12-26 |
| Automatic rotation | 2026-12-28 | **Only while the GPU driver runs**; without it, no. [Report](boot-reports/sensors.md) |
| Light sensor | 2026-12-26 | One test: 135 readings from 0 to 4361 lux |
| Accelerometer, gyroscope | 2026-12-25 | Live data |
| Windows brightness slider | 2026-12-25 | **Only with the GPU driver**, tried in one session. Otherwise a script sets the brightness |
| Charging | 2026-12-05 | 5 V, input limit about 14 W; 9.8 W measured into the battery for 10 minutes. [Report](boot-reports/a3.md) |
| Battery readings | 2026-12-28 | Level and temperature; voltage and current were checked on 2026-12-05 |
| Clock without a network | 2026-12-17 | Correct at start. If the clock chip loses its count, a file must be rewritten by hand (last needed after 2026-12-06) |
| Power and volume buttons | 2026-12-03 | Checked by the maintainer |
| USB host | 2026-12-17 | Keyboard (2026-12-17), phone tethering (2026-11-29), hub (November) |
| GPU: desktop, Explorer, Edge, Store, Settings, Notepad | 2026-12-28 | **Started by hand for one session, not for daily use.** x64 and x86 only with test programs. [Report](boot-reports/gpu.md) |
| Processor speed | 2026-12-04 | All cores reach their maximum, with a temperature limiter |
| Shutdown and restart | 2026-12-28 | Without a blue screen since 2026-12-19. Every start needs a computer and `fastboot boot` |

## Partly

| Part | Date | What is missing |
|---|---|---|
| Pen charging | 2026-12-20 | Works in Linux on this tablet (2026-12-16). In Windows the charger chip answers; charging itself is not tested yet |
| Sleep | 2026-12-11 | Goes to sleep and wakes up; deep idle is not reached. Sleep with Wi-Fi is not tested |
| Fast memory (2736 MHz) | 2026-12-28 | Switched on by hand, ends with the session. 26 minutes together with the GPU |

## Not yet

- Video decoding in hardware: no video is decoded yet. On 2026-12-29 the video block (Venus) answered in Windows for the first time: its version register read `6010000A`, and after the read everything was put back as it was. Video in Edge plays, decoded by the processor
- Cameras and flashlight: drivers built, not shown to work
- Automatic brightness
- Bluetooth headset microphone
- Fast charging (9 V)
- The GPU starting by itself
- Direct3D 12, OpenGL and games on the GPU: not tried on the tablet. Direct3D 9 and Vulkan: only small test programs
- Magnetometer and proximity sensor: no data
- Keyboard cover
- External display: no output yet
- USB storage (sticks, drives): the driver is there, not tested
- Starting without a computer

**Last checked: 2026-12-28.** On this day the table was compared with the test log.

## The GPU in one paragraph

On 2026-12-28 the GPU drew the Windows desktop, the Start menu, the touch keyboard, Explorer, Edge and one x64 test program
for 73 minutes: 20,501 frames, no hang, up to 670 MHz, with memory at 2736 MHz for the last 26 minutes. Only programs on a
list may use it. In the evening a newer build ran for 41 minutes, also without a hang, with x86, Vulkan and Direct3D 9 test
programs as well; for its last minutes every program was allowed on the GPU. After a restart Windows is back on the ordinary, unaccelerated display.
The source in [gpu/](../gpu/) is the source of the 73-minute run: our patches and a script that fetches the public base. The base is not copied
here because it carries files marked as ports of Linux code (GPL-2.0-only), and their licence is a question for the authors
of the base. The newer build is not published yet.
