# Journey: from the first touch to the GPU

The story of this port by date, from an empty driver project on 7 November 2026 to Windows drawing its desktop with the
GPU on 28 December. This page is the short version. The full record is the [status log](STATUS_LOG.md); the evidence
for the larger steps is in the [boot reports](boot-reports/README.md).

Failures are part of the story: most steps below worked only after something else had not.

| Date (2026) | Milestone |
|---|---|
| 7 to 9 November | First driver, first touch, multi-touch |
| 10 to 12 November | USB host: hub, keyboard, phone tethering |
| 30 November | Processor speed control, backlight |
| 1 December | Bluetooth headphones |
| 3 December | First Wi-Fi |
| 4 December | One hour of stable Wi-Fi; charging raised from about 1.5 W to 9.8 W into the battery |
| 16 December | Pen; first sound (with crackle) |
| 17 December | Clean sound; accelerometer and gyroscope |
| 19 December | Clean shutdown without a blue screen |
| 20 December | Microphone, one short test; faster memory |
| 22 December | First programs and first desktop on the GPU |
| 25 December | 30 minutes of desktop on the GPU, all four orientations |
| 28 December | 73 minutes on the GPU with Edge, up to 670 MHz; automatic rotation with the GPU driver |

## November: touch, USB, and a pause

**7 to 9 November.** The project began with a Windows driver for the touch controller, a Novatek NT36532. Within two days
the driver could power the bus, load the firmware into the chip and report fingers. The hard part was small and
mechanical: the chip had to be reflashed at every start, because Linux could leave it asleep, and lifted fingers had to be
reported explicitly, or a double tap never registered.

**10 to 12 November.** A minimal power plugin (`pipapep`) let the USB-C port act as a host. A hub, a keyboard and
tethering through a phone worked, mostly by telling the drivers built into Windows which devices to use.

**13 to 28 November.** The Windows partitions were removed and the project was paused.

**29 and 30 November.** Back at work: phone tethering for internet, a watchdog for touch, and the full processor power
chain. All three processor clusters reached their top speed. The backlight driver `pipabl` ran for the first time. The same
days brought two blue screens with lasting lessons: a battery query through WMI crashes Windows, and so does a GPIO
resource on a hardware block that does not exist.

## Early December: radio and charging

**1 December.** Bluetooth headphones played music. Sound stuttered at the default speed and was clean at 3 Mbaud.

**2 December.** An independent review of the whole project produced 40 findings. Some earlier claims, mostly about sleep,
could not be proven and were withdrawn. Since then every claim says how it is known.

**3 December.** First Wi-Fi in Windows. The hypervisor owns the part of the chip that routes the card's memory access, and
Windows cannot program it. Our UEFI module does it before Windows starts, in a form the hypervisor accepts. Finding that
form took several test images that stopped before Windows on purpose.

**4 and 5 December.** Wi-Fi ran for over an hour without a lost probe and then learned to start by itself. The charging
filter `pipachg` raised the power into the battery to about 9.8 W. The clock became correct at start without a network.

## 5 to 14 December: the long way to sound

Speakers on this tablet need the audio DSP, and the DSP needs a precise conversation with the secure world. We wrote our
own loader, `pipadsp`, one read-only step at a time. On 11 December it wrote its first item into shared memory. On
12 December the attempt to start the DSP stopped at the driver's own gate, because a registry write had failed early in
the start.

On 14 December the direction changed. Instead of finishing our own loader,
we took the audio driver of `woa-pipa-v2` and adapted it.

## 16 to 19 December: pen, sound, sensors

**16 December.** The pen, silent in the first start of the day and probably discharged, drew in the second. A few hours later came the first sound: the right
side was clean, the left side crackled.

**17 December.** The crackle got worse before it got better. Changing the data delay made both sides crackle. Comparing the
Linux and Windows configuration of the audio link showed one attribute with the value 1 instead of 4; with 4, the
speakers were clean at every level. The same day the accelerometer and the gyroscope delivered data, and the microphone
passed its hardware check. But now every shutdown ended in a blue screen.

**19 December.** The blue screen (0xA0) was gone. The cause was a boot-time patch in the UEFI image that did not find its
place in this Windows build; changing the search offset fixed it. The
maintainer confirmed eight clean shutdowns with this image by the next evening.

## 20 December: microphone and memory

The microphone made one normal 10-second recording and was switched off again. The memory was raised to its fast level by a
vote from `pipapep`: writes became about 1.6 times faster, with screen, touch and sound unaffected.

The GPU driver failed to load that evening.

## 21 to 28 December: the GPU

**21 December.** A start value in the registry had stopped the driver. With that fixed, the GPU's power controller ran
under Windows for the first time that night, and then the GPU core had power.

**22 December.** The hardest step, leaving the GPU's secure mode, worked with the signed shader from the
tablet's own firmware. By noon the first Vulkan and Direct3D 11 programs had run on the GPU, with correct results. In
the evening the GPU drew the Windows desktop for about a minute, until the picture was turned and froze. A watchdog gave
the screen back to the old driver without a restart.

**23 and 24 December.** Fifteen minutes of desktop, many stops by our own limits, and then a full pass with the GPU also
copying the frames. The panel turned out to run at 120 Hz already.

**24 December, afternoon.** Another change of direction. We moved to the GPU driver published by nishant713 and
JopangJovan, which is based on SharkyWoA's, and adapted it to this tablet. Our earlier driver stayed as a reserve.

**25 December.** The new driver passed its first tests, then 30 minutes of desktop with all four orientations. The
Windows brightness slider changed the real backlight for the first time.

**26 and 27 December.** 525 MHz for 30 minutes, a clean shutdown with the GPU still on screen, and the GPU together with
fast memory.

**28 December.** The first try stopped after a few minutes on a fault in our Direct3D library. The second ran for
73 minutes: 20,501 frames, no hang, the Start menu, touch keyboard, Explorer and Edge all drawn by the GPU, clocks up to 670 MHz, and
memory at 2736 MHz for the last 26 minutes. While the GPU driver ran, the picture also followed the tablet when it was
turned.

In the evening a newer build with the repaired library ran for 41 minutes. x86, Vulkan and Direct3D 9 test programs passed,
and for the last minutes every program was allowed to use the GPU: nothing crashed. On the same day a first probe read the
registers of the video decoder, without decoding anything yet.

## Where this leaves us

Windows on this tablet has touch, pen, sound, Wi-Fi, charging and sensors. The GPU works for one session at a time, started
by hand. Making it start with Windows, survive sleep and recover from a hang is the next part of the journey: see the
[roadmap](ROADMAP.md).

The largest steps, sound, sensors and the GPU, stand on work that others published. They are named in the
[README](../README.md#thanks).
