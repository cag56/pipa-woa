# Wi-Fi and Bluetooth autostart on the `win-r13` image (2026-12)

**Status: PASS.** Three of three cold starts passed (2026-12-05; Wi-Fi: 2 of 2 armed). Open: sleep with Wi-Fi is not tested, and the `win-r13` image is needed on every boot.

## What it does

A scheduled task brings up Bluetooth and Wi-Fi automatically at boot on the r13 UEFI image.

- **Wi-Fi** starts only when THIS boot has the PCIe BDF-to-SID marker (`BDF_OK`) and the SMMU readback says `RESULT=OK`. Otherwise Wi-Fi stays off.
- **Failure counter (by design; not yet exercised in tests):** after an unclean boot (crash, unexpected power loss, no clean shutdown event) the autostart is disabled and the Wi-Fi off-switch is put back.
- **Off switch without Linux:** one file.
- **Service start type:** the Wi-Fi service stays `Disabled` on disk; the task enables it only for the current session.
- **Safety timer:** on the first runs a 30-minute safety shutdown timer is armed until the run is confirmed.
- **Bluetooth** starts after the power-engine plugin (PEP) of this boot is ready (the cold-boot fix, see [bt-cold-boot-race](../findings/bt-cold-boot-race.md)).

## Results so far

| Cold start | Result |
|---|---|
| 1 | PASS. Bluetooth only, up after about 52 s; Wi-Fi off on purpose (Wi-Fi off-switch set). |
| 2 | PASS. Wi-Fi up by the autostart; Bluetooth up about 22 s after the task started (the task uses a boot trigger, system start + 20 s, not logon). |
| 3 | PASS. Bluetooth and Wi-Fi up by the autostart. |

No crash and no WHEA events in the three starts.

## Headphones: the one-minute wait

Windows waited about a minute for the Hands-Free profile (HFP/SCO, which does not work on this device yet) before the audio endpoint and the volume slider appeared.

- The autostart disables the Bluetooth Audio Gateway service. A2DP music stays; HFP is off for all devices. One command turns it back on.
- Test with HFP enabled on the headset: the audio endpoint appeared in 11 s and the volume slider immediately (maintainer observation; previously about 1 minute).

## Known issues
- The install script stopped once because the old Bluetooth cold-boot task was still running; worked around by hand, fixed in the script.
- The Windows clock needs the RTC offset file on the ESP; with it the offline clock was correct on 2026-12-05 (see [ROADMAP](../ROADMAP.md#3-rtc-offline-clock)).
- HFP/SCO does not work yet.
