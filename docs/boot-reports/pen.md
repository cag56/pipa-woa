# Pen: Xiaomi Smart Pen 2 (2026-12-16 to 2026-12-20)

**Status: writing works; charging the pen from Windows does not.**

Every line says how it is known: **[log]** a machine log, **[maintainer]** seen by the maintainer.

## Writing

The pen uses the same controller as touch (Novatek NT36532). Pen support is a mode of the touch driver `pipaprobe`; the
code was finished and tested on a PC in early December and first ran on the tablet on 2026-12-16.

| Date | Driver | Result |
|---|---|---|
| 2026-12-16, boot 1 | 1.0.0.53 | Installed, but no pen data at all. The pen was probably discharged **[log]** |
| 2026-12-16, boot 2 | 1.0.0.53 | **The pen draws; pressure and buttons work** **[maintainer]**. The counters were not saved in this start |
| 2026-12-16, boot 3 | 1.0.0.53 | Driver counters show 9522 pen reports **[log]** |
| 2026-12-25 | 1.0.0.54 | New driver installed: fewer wake-ups while the display is off (not measured on the tablet), palm counters. Touch confirmed **[maintainer]**; the pen was not tested again in that start |

## Palm rejection

The driver can reject palms, but the switch is **off**. A two-day counter ended on 2026-12-28 with four palms reported
by the touch chip in 199 minutes of use **[log]**. Rejection itself has not been tried on the tablet.

## Charging the pen

The pen charges wirelessly on the edge of the tablet through a separate chip (NU1665).

| Date | Step | Result |
|---|---|---|
| 2026-12-17 | Read-only probe and hall sensor | Pass: 21 attach and detach events **[log]** |
| 2026-12-19 | Power the chip, read its firmware version | Fail: the chip answers, but the version reads 0 **[log]** |
| 2026-12-20 | The same with the check command Linux sends first | Pass: checksum 0x66, version 0x11 after 325 ms **[log]** |
| - | Switch the charging coil on | **Never attempted** |

In Linux on this tablet the pen charges: from 3 % to 92 % on 2026-12-16 **[log]**. Charge it there or in Android.

Related: [status log](../STATUS_LOG.md), [drivers/pipaprobe](../../drivers/pipaprobe/).
