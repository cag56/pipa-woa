# Roadmap

Ordered by what unblocks the most. Each item lists the next concrete step and what would count as done. Estimates are
the team's judgement, not measurements. The rule from [SAFETY.md](SAFETY.md) applies: one risky change per boot.

## 1. Wi-Fi and Bluetooth start on their own

Today Wi-Fi needs the `win-r13` image and a manual per-session enable; the SMMU route and the BDF→SID table are lost
at power-off ([qcwlan-on-pipa](findings/qcwlan-on-pipa.md)).

- Done in boot 7: a single script (`wifi-on`) enables Wi-Fi after verifying both gates (SMMU route present, BDF
  table `BDF_OK` for this boot); PASS by maintainer decision, see [boot7](boot-reports/boot7.md).
- Then: make the gate check automatic at logon, with the safe fallback (driver stays disabled if a gate fails).
- Bluetooth: remove the cold-boot race with the PEP so that BT comes up without the workaround on three cold boots in
  a row ([bt-cold-boot-race](findings/bt-cold-boot-race.md)). Wi-Fi + BT A2DP together already ran 60+ minutes on boot 6.
- Done when: Wi-Fi and BT come up on every boot of the Wi-Fi image without manual steps, and an analyser run shows
  60 minutes of both at once.

## 2. Charging at ~10 W

Windows charges at ~1–2.2 W because the battery manager applies a 900 mA USB limit
([charging-900ma](findings/charging-900ma.md)).

- Next: finish the static analysis of the battery manager's input-current path; design a small filter driver that
  sets the input limit to ≤ 2 A at 5 V, keeps the float voltage ceiling at ≤ 4.35 V and reads every register back.
- Later (optional): USB PD at 9 V through a Type-C stack, following the approach of UsbNabu on the same PMIC.
- Status: done for the 5 V path. Filter 1.0.0.6 gives an input limit of 2800 mA (~14 W from the charger) and ~9.8 W measured into the battery over 10 minutes at 31 °C, with Android-like temperature steps ([boot-reports/a3](boot-reports/a3.md)). 9 V PD/QC is not supported.
- Pending: a long soak from low charge and passive logging of the constant-voltage phase.
- Done when: ≥ 5 W measured at the battery in Windows for 30 minutes with temperatures in range (10-minute result so far).

## 3. Sleep with Wi-Fi

- Next: first Modern Standby cycles with Wi-Fi active (1, 5, 15 minutes), PCIe link kept up by the PCIe0 SSDT
  rules (no D3cold).
- Then: a 30–60 minute sleep without the charger to get a real power number.
- Risk: PCIe power collapse may lose the BDF→SID table, which would mean DMA without a route and a possible hang.
  Options: keep Wi-Fi in D0 during sleep, or restore the BDF table on resume (`pipasmmu`/`bdf_core` or the autostart
  service).
- Done when: Wi-Fi survives repeated sleep/resume and sleep power is measured, not estimated.

## 4. PEP modules

`pipapep` .25 (RPMh / cmd-db read), .26 (TSENS cap) and .27 (EPSS) are built and reviewed but not installed
([pep](findings/pep.md)).

- Next: install .25 on the daily image (modes 0), then enable one module per boot.
- Done when: each module has a PASS boot report with its switch on.

## 5. Pen

The pen exists on the test device. Pen mode in the touch driver builds and passes host tests.

- Next: observation mode (pen packets logged, no HID input), then HID pen input with pressure and tilt.
- Pen charging stays in Linux/Android for now.

## 6. Audio through the ADSP

Four AW88261 smart amplifiers sit behind the ADSP, which does not start in Windows yet.

- Next: read-only amplifier ID probe (`pipaaw`), then the ADSP loader skeleton (`pipadsp`) in its SCM probe mode
  only.
- Estimate for first sound: 15–25 %. Needs the shared ADSP/SLPI stack.

## 7. Sensors

Accelerometer and other sensors are behind the SLPI. Depends on the same loader work as audio. Offline checks of the
sensor firmware configuration exist; no hardware run yet.

## 8. GPU

Basic Display only. Milestones: M0 read-only GPU power/clock probe; M1 GPU core start with the Linux order of
operations for the zap shader (microcode taken from linux-firmware at build time, never committed). Estimate for M1
is low; a full display driver is not realistic short-term.

## 9. Boot menu

A UEFI menu to choose between the daily image's behaviour and the Wi-Fi path without a computer, so that a single
`fastboot boot` image covers both. Depends on item 1.

## Housekeeping

- **RTC offset.** The PM8150 RTC counter runs continuously but restarts from zero when the battery is fully drained, and the offset built into `PipaRtcInfoDxe` is out of date, so Windows starts with the time of its previous shutdown and fixes it from the network. Plan: refresh the offset from Linux after a network time sync and detect a counter restart in the DXE module.

- Translate the remaining non-English source comments.
- Add screenshots without personal data.
