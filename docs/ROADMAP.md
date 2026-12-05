# Roadmap

Ordered by what unblocks the most. Each item lists the next concrete step and what would count as done. Estimates are
the team's judgement, not measurements. The rule from [SAFETY.md](SAFETY.md) applies: one risky change per boot.

## Order of the next items

RTC refresh automation (3), audio (7), sleep (4), pen (6), GPU (9). Items 1 and 2 are done or waiting for a last check.

## 1. Wi-Fi and Bluetooth start on their own (partly done)

Wi-Fi needs the `win-r13` image; the SMMU route and the BDF→SID table are lost at power-off
([qcwlan-on-pipa](findings/qcwlan-on-pipa.md)).

- Done in boot 7: a single script (`wifi-on`) enables Wi-Fi after verifying both gates; PASS by maintainer decision,
  see [boot7](boot-reports/boot7.md).
- Done: a scheduled task (`radio-auto`, scripts in [tools/windows/autostart](../tools/windows/autostart/)) starts
  Bluetooth after the PEP is ready and Wi-Fi behind the gates, with a failure counter and a one-file off switch.
  3 of 3 cold starts PASS (Wi-Fi: 2 of 2 armed) ([radio-autostart](boot-reports/radio-autostart.md)).
- Open: HFP/SCO does not work yet (the Audio Gateway service is disabled by the autostart); the `win-r13` image is
  still needed on every boot.
- Done when: an analyser run shows 60 minutes of Wi-Fi and Bluetooth at once on an autostarted boot.

## 2. Charging (done at 5 V, soak pending)

Windows charged at about 1 to 2 W because the battery manager applies a 900 mA USB limit
([charging-900ma](findings/charging-900ma.md)).

- Done: the `pipachg` filter ([drivers/pipachg](../drivers/pipachg/)). Filter 1.0.0.6 gives an input limit of 2800 mA
  (about 14 W from the charger) and about 9.8 W measured into the battery over 10 minutes at 31 °C, with
  Android-like temperature steps ([boot-reports/a3](boot-reports/a3.md)).
- Pending: a long soak from low charge and passive logging of the constant-voltage phase.
- Not planned: 9 V PD/QC fast charging (would need a Type-C stack).

## 3. RTC: offline clock

Status: partial (2026-12-05): Correct offline on boot (verified: NTP correction +0 s); automation pending. Without the offset file the Windows clock was behind by about 5 h 43 min. With the RTC offset file
(`RTCInfo.bin`, GPS-epoch offset) written to the ESP from Linux, the Windows time read from the RTC matched NTP exactly
(the first NTP sync changed the clock by 0 s).

- Approach: after an NTP sync, Linux writes the clock offset into a file on the ESP; the UEFI module reads that file
  and fills the `RTCInfo` structure (GPS-epoch offset format) so the PM8150 counter plus the offset gives the right time.
- Open: the offset file must be refreshed if the PMIC counter resets (full discharge); the Linux side that writes it
  is not automated yet, and a counter restart is not detected.
- Done when: the Linux refresh is automated and a counter restart is detected.

## 4. Sleep with Wi-Fi

- Next: first Modern Standby cycles with Wi-Fi active (1, 5, 15 minutes), PCIe link kept up by the PCIe0 SSDT
  rules (no D3cold).
- Then: a 30–60 minute sleep without the charger to get a real power number.
- Risk: PCIe power collapse may lose the BDF→SID table, which would mean DMA without a route and a possible hang.
  Options: keep Wi-Fi in D0 during sleep, or restore the BDF table on resume (`pipasmmu`/`bdf_core` or the autostart
  service).
- Done when: Wi-Fi survives repeated sleep/resume and sleep power is measured, not estimated.

## 5. PEP modules

`pipapep` .25 (RPMh / cmd-db read) and .27 (EPSS and TSENS-cap modules, present but off) are installed and started
on the daily image with all new modules off ([install-25](boot-reports/install-25.md), [d2b](boot-reports/d2b.md),
[p27a](boot-reports/p27a.md), [epss-a](boot-reports/epss-a.md); [pep](findings/pep.md)).

- Next: enable one module per boot.
- Done when: each module has a PASS boot report with its switch on.

## 6. Pen

The pen exists on the test device. Pen mode in the touch driver builds and passes host tests.

- Next: observation mode (pen packets logged, no HID input), then HID pen input with pressure and tilt.
- Pen charging stays in Linux/Android for now.

## 7. Audio through the ADSP

Four AW88261 smart amplifiers sit behind the ADSP, which does not start in Windows yet.

- Next: read-only amplifier ID probe (`pipaaw`), then the ADSP loader skeleton (`pipadsp`) in its SCM probe mode
  only.
- Estimate for first sound: 15–25 %. Needs the shared ADSP/SLPI stack.

## 8. Sensors

Accelerometer and other sensors are behind the SLPI. Depends on the same loader work as audio. Offline checks of the
sensor firmware configuration exist; no hardware run yet.

## 9. GPU

Basic Display only. Milestones: M0 read-only GPU power/clock probe; M1 GPU core start with the Linux order of
operations for the zap shader (microcode taken from linux-firmware at build time, never committed). Estimate for M1
is low; a full display driver is not realistic short-term.

## 10. Boot menu

A UEFI menu to choose between the daily image's behaviour and the Wi-Fi path without a computer, so that a single
`fastboot boot` image covers both. Depends on item 1.

## Housekeeping

- Translate the remaining non-English source comments.
- Add screenshots without personal data.
