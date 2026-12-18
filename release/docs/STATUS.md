# pipa-woa v0.1 DRAFT - status

Dates and line pointers refer to the maintainer's private `notes/log.md` (not in this repo). "Proven" = seen on the tablet, not only built.
Hardware: Xiaomi Pad 6 (pipa, SM8250). Windows 11 ARM64, test signing, our UEFI images (see INSTALL).

## Components in the package

| Component | Driver / build | Signed | Proven where (log.md) | Verdict |
|---|---|---|---|---|
| Audio (speakers, 4x AW88261) | pipa-audio **1.0.6.6** (audio-1066 854755d, CI 50007738997), sys bebfdac4, cat 6e316e16, inf 2160d7f3 | 2CE3B264 | 17.12 boot 6: owner confirms clean sound at all levels up to 100 %, tone and music, both sides; fix = AFE TDM bit-clock attribute `TdmClkAttr` 1 -> 4 (Linux `q6afe-dai.c:472-476`). Opus review 17.12 GO | WORKS. The AmpPoll-log confirmation (SYSINT 0x0310 gone) is still pending (boot-6 log not pulled yet) |
| Touch + pen | pipaprobe **1.0.0.53** (pen-sprint f9e8a96, CI 49366253692), sys 81875355, cat 8ca28e14, inf bc2da62d | 2CE3B264 | Pen: 16.12 boot 2 "pen WORKS (draws, pressure, buttons)" (owner, visual; boot 5 driver store still holds this version). Touch: working since 1.0.0.29 (log 14.12 inventory 1.4, 01.12) | WORKS. Partial: pen registry counters (`Pen_*`) were not captured in that boot; pen charging is not in v0.1 |
| Brightness (KTZ8866) | pipabl **1.0.0.2** (fe15055, CI 46437439163), sys cfc5ee28, cat dc8a4086, inf 75fd71ff | 2CE3B264 | 30.11 "B09 GO": chip ID 0x21 read, levels 508/817/663/Off-On/1022 read back, Errs 0, level survived reboot; still in the driver store at boot 5 (16.12) | WORKS. Default cap MaxLevel=1228 |
| Charging (limit filter) | pipachg **1.0.0.6** (d3799e9, CI 47453955081), sys 6ad9a89a, cat 3c900584, inf 65becbaa | 2CE3B264 | 05.12 A3 PASS: input limit 2.8 A, about 9.8 W into the battery (10 min, 31 C); owner decision 05.12 (log): 2000 mA default, switch kept; in the driver store at boot 5 | WORKS. Default 2000 mA (INF `IclMa=2000`, FV unchanged, 9 V NO-GO); 2800 mA (`IclMa=3000`) is opt-in only. It changes the PMIC input limit, so it is NOT in the installer defaults: explicit `-Components charging` plus its own Y/N. Uninstall only disables it (`UserOff=1`) |

## Not packaged, state known

| Item | State | Evidence |
|---|---|---|
| RTC (clock) | WORKS, but it is UEFI-side (PipaRtcInfoDxe + `RTCInfo.bin`), not a Windows driver | 05.12 "RTC verdict PASS" (log 1200): boot 0x5c, NTP step 0 s |
| Wi-Fi | WORKS (partial for this release) via Qualcomm `qcwlan` + our `radio-auto` scripts; scripts and blobs are NOT in v0.1 | 16.12 boot 3 "Wi-Fi UP by radio-auto"; 05.12 autostart PASS 3/3 |
| Bluetooth | WORKS (partial): autostart + A2DP/HFP tests; not packaged | 05.12 autostart PASS 3/3, HFP test |
| pipapep (PEP, `ACPI\PIPA0002`) | UNCLEAR - see below | - |

## Update 18.12.2026 (from notes, boots 7-9 on the tablet)
- pipapep **3.0.0.35** (key-free, signed): boot 7 audio plays clean on r13a (blocker "PEP key" closed); the draft package still ships no PEP.
- Audio **1.0.7.6** (mic code with `MicEnable` default 0): boot 8 speakers PASS (oem56); boot 9 speakers PASS and the microphone hardware self-check PASS on both channels (peak > 0, no clipping). The Windows capture endpoint (MicStage 4) and sleep are **not done**. The draft package still contains 1.0.6.6; it must be rebuilt with 1.0.7.6 (and re-verified by `MANIFEST.sha256`) before any release.
- UEFI image `kep-ge80-p1` (fix for the shutdown BSOD 0xA0): built by `uefi/patcher/`, **EXPERIMENTAL, not booted yet**.

## Open items / unclear
- **PEP version for the package is unclear.** The tablet that produced all the "works" rows above ran pipapep 3.0.0.30 (oem55) at boot 5, which is the "boot E" signed build with an ADSP service key compiled into the .sys (BUILD-INFO) - it must NOT be shipped. Key-free candidates: 3.0.0.27 (daily, no audio), 3.0.0.35 (newest, sleep/SlpStats, never booted). Audio is verified only with pipapep 3.0.0.30 + r13a; .27/.35 are untested. v0.1 does not ship a PEP and requires an installed one (the package alone does not work: it also needs the UEFI image r13a).
- Audio INF defaults: `pipa-audio.inf` carries no `TdmClkAttr`/`TdmDataDelay` keys; the defaults are compiled in (TdmClkAttr 4, TdmDataDelay 0 per log 17.12 and the opus review "GO with defaults"). The shipped installer writes no override.
- `flag_adsponly` (ADSP up, no TDM/amps = no sound) is deliberately not shipped, and the installer deletes it if present; `flag_norails` is kept (as in the working bundle).
- Audio needs the firmware blobs from the device itself (Qualcomm/Xiaomi). They are only in the local package, never in git.
- The UEFI images (D2, r13a) are required and not part of this package.
- AmpPoll boot-6 confirmation, and the diagnostics (AmpDump/AmpPoll/PbStat) are still ON by default in 1.0.6.6 (diagnostic only).

## Not in v0.1 (not working or not proven)
- Sensors (pipa-sensors 1.0.3.x + audio 1.0.7.5): built and reviewed, no boot yet.
- Pen charging (pipanu, nu1665): built, not booted (a grafted `acpitabl.dat` is still pending).
- Microphone: plan only (mic-plan 17.12), no code.
- Sleep / deep idle (pipapep 3.0.0.34/35 SlpStats/SlpQuiet): built, not booted.
- Battery calibration (pipabattcal, report-only), Type-C 15 W: built, not booted.
- GPU, camera, torch/flashlight, keyboard, OTG: not working / out of the sprint.
- Auto-rotate: disabled on purpose.
