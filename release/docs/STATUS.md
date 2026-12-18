# pipa-woa v0.1 DRAFT - status

Dates and line pointers refer to the maintainer's private `notes/log.md` (not in this repo). "Proven" = seen on the tablet, not only built.
Hardware: Xiaomi Pad 6 (pipa, SM8250). Windows 11 ARM64, test signing, our UEFI images (see INSTALL).

## Components in the package

| Component | Driver / build | Signed | Proven where (log.md) | Verdict |
|---|---|---|---|---|
| Audio (speakers, 4x AW88261) | pipa-audio **1.0.7.6** (audio-1076-mic a3c970a, CI 50030413320), sys 6384727a, cat 5cf135d2, inf 6eaee1bb | 2CE3B264 | Speakers: 1.0.7.6 at boot 8 (oem56) and boot 9 (check: audio PASS; mic code off by default, `MicEnable` absent = 1.0.7.5 behaviour); the speaker fix itself (`TdmClkAttr` 1 -> 4) was confirmed at boot 6 (1.0.6.6, owner: clean at all levels). This exact signed build (sys 6384727a) is the one installed on the tablet at boot 8 and used at boot 9 | WORKS (speakers). Microphone: hardware self-check PASS at boot 9 (internal, `MicStage` 1-3); **no Windows capture endpoint yet** (1.0.7.8 not run on hardware: not packaged). Diagnostics (AmpDump/AmpPoll/PbStat) are still ON by default |
| Touch + pen | pipaprobe **1.0.0.53** (pen-sprint f9e8a96, CI 49366253692), sys 81875355, cat 8ca28e14, inf bc2da62d | 2CE3B264 | Pen: 16.12 boot 2 "pen WORKS (draws, pressure, buttons)" (owner, visual; boot 5 driver store still holds this version). Touch: working since 1.0.0.29 (log 14.12 inventory 1.4, 01.12) | WORKS. Partial: pen registry counters (`Pen_*`) were not captured in that boot; pen charging is not in v0.1 |
| Brightness (KTZ8866) | pipabl **1.0.0.2** (fe15055, CI 46437439163), sys cfc5ee28, cat dc8a4086, inf 75fd71ff | 2CE3B264 | 30.11 "B09 GO": chip ID 0x21 read, levels 508/817/663/Off-On/1022 read back, Errs 0, level survived reboot; still in the driver store at boot 5 (16.12) | WORKS. Default cap MaxLevel=1228 |
| Charging (limit filter) | pipachg **1.0.0.6** (d3799e9, CI 47453955081), sys 6ad9a89a, cat 3c900584, inf 65becbaa | 2CE3B264 | 05.12 A3 PASS: input limit 2.8 A, about 9.8 W into the battery (10 min, 31 C); owner decision 05.12 (log): 2000 mA default, switch kept; in the driver store at boot 5 | WORKS. Default 2000 mA (INF `IclMa=2000`, FV unchanged, 9 V NO-GO); 2800 mA (`IclMa=3000`) is opt-in only. It changes the PMIC input limit, so it is NOT in the installer defaults: explicit `-Components charging` plus its own Y/N. Uninstall only disables it (`UserOff=1`) |
| PEP (power plugin, `ACPI\PIPA0002`) | pipapep **3.0.0.35** (`sleep-m1-sprint` 5f86459, CI 50012098329, source in `drivers/pipapep`), sys c5646cc7, cat dc77433a, inf d5b3714b; default build: ADSP_SVC_KEY 0, no key | 2CE3B264 | 17.12 boot 7: Start 0, audio plays clean on r13a with this PEP; key check negative (log 17.12); still the PEP on the tablet at boots 8-9 (BcmMode 1 there, read-only). Checked again 18.12 on the laptop: the signed .sys equals the CI .sys outside the signature, and the pepif key-service GUID is not in the binary | WORKS as the PEP base. Boot-start power driver: component `pep` is **opt-in** (never in the defaults), own gates, reboot needed. Sleep (M0/M1/M2), DDR/BCM voting, ADSP-rail modes: off by default; sleep is NOT done |

## Not packaged, state known

| Item | State | Evidence |
|---|---|---|
| RTC (clock) | WORKS, but it is UEFI-side (PipaRtcInfoDxe + `RTCInfo.bin`), not a Windows driver | 05.12 "RTC verdict PASS" (log 1200): boot 0x5c, NTP step 0 s |
| Wi-Fi | WORKS (partial for this release) via Qualcomm `qcwlan` + our `radio-auto` scripts; scripts and blobs are NOT in v0.1 | 16.12 boot 3 "Wi-Fi UP by radio-auto"; 05.12 autostart PASS 3/3 |
| Bluetooth | WORKS (partial): autostart + A2DP/HFP tests; not packaged | 05.12 autostart PASS 3/3, HFP test |

## Update 18.12.2026 (from notes, boots 7-9 on the tablet)
- pipapep **3.0.0.35** (key-free, signed): boot 7 audio plays clean on r13a (blocker "PEP key" closed); the package now carries it as opt-in component `pep` (owner decision 18.12.2026: option 2 below).
- Audio **1.0.7.6** (mic code with `MicEnable` default 0): boot 8 speakers PASS (oem56); boot 9 speakers PASS and the microphone hardware self-check PASS on both channels (peak > 0, no clipping). The Windows capture endpoint (MicStage 4) and sleep are **not done**. The package now contains 1.0.7.6 (rebuilt 18.12.2026, `MANIFEST.sha256`); microphone endpoint 1.0.7.8 and pipapep .37 have not run on hardware and are NOT packaged.
- UEFI image `kep-ge80-p1` (fix for the shutdown BSOD 0xA0): built by `uefi/patcher/`, **EXPERIMENTAL, not booted yet**.

## Open items / unclear
- **PEP**: decided 18.12.2026 (owner): the signed key-free pipapep 3.0.0.35 is shipped inside the private package as the opt-in component `pep`; the source is in `drivers/pipapep` (3.0.0.35). The tablet's boot-5 build 3.0.0.30 had an ADSP service key compiled in and must never be shipped. Publication of anything only after a separate owner Y (see the shared-lines check in the private plan `pipapep-shared-lines-20261218`).
- Audio INF defaults: `pipa-audio.inf` carries no `TdmClkAttr`/`TdmDataDelay` keys; the defaults are compiled in (TdmClkAttr 4, TdmDataDelay 0 per log 17.12 and the opus review "GO with defaults"). The shipped installer writes no override.
- `flag_adsponly` (ADSP up, no TDM/amps = no sound) is deliberately not shipped, and the installer deletes it if present; `flag_norails` is kept (as in the working bundle).
- **Vendor firmware is NOT in the package.** `adsp.*` and `aw88230_*` are Qualcomm/Xiaomi files from the device itself: the user must copy them from their own tablet into `firmware\pipa-audio\` and append their sha256 lines to `MANIFEST.sha256` BEFORE install; a package that contains them (local private build with `-IncludeVendorFirmware`) must never be handed to anyone, and they are never in git.
- The UEFI images (D2, r13a) are required and not part of this package.
- AmpPoll boot-6 confirmation, and the diagnostics (AmpDump/AmpPoll/PbStat) are still ON by default in 1.0.7.6 (diagnostic only).

## How the PEP is supplied (owner decision 18.12.2026: option 2)
Chosen: ship the signed key-free pipapep 3.0.0.35 inside the private package as component `pep` and keep its source in the repository. Not chosen: (1) ship nothing and let the user bring a PEP;
(3) source plus CI recipe only; (4) a separate private PEP package; (5) wait for a sleep-capable PEP (3.0.0.36+ not run on hardware). Install: `install.cmd -Components pep` (own Y/N, shows the installed version, refuses a downgrade,
writes the risky switches RpmhMode EpssMode TsCapMode AdspMode SleepM0 SlpStats SlpQuiet BcmMode BcmWriteOk = 0), REBOOT, then `install.cmd` for the rest. Rollback: boot D2, `uninstall.cmd -Components pep` sets Enable=0 (reboot).

## Not in v0.1 (not working or not proven)
- Sensors (pipa-sensors 1.0.3.x): installed (off) at boot 8, switched on at boot 9; accelerometer and gyroscope deliver live data, magnetometer and proximity gave none; not packaged.
- Pen charging (pipanu 1.0.0.2-1.0.0.4, nu1665): the probe-only stages B1 (mode 0/1, no TX) passed at boot 9 (log 17.12: Nu_Err 0, no TX, hall events seen); TX / real charging (B2/B3, 1.0.0.4) has NOT run yet; not packaged.
- Microphone: the hardware self-check (MicStage 1-3 in audio 1.0.7.6) passed at boot 9 on both channels; the Windows capture endpoint (M4, audio 1.0.7.7/1.0.7.8) is built but has NOT run on hardware and is not packaged.
- Sleep / deep idle: the modules (SleepM0, SlpStats, SlpQuiet in pipapep 3.0.0.32-35) are in the source, off by default; no sleep result is recorded in our notes. DDR/BCM: the tablet ran `BcmMode=1` (read/log only, no writes) at boots 8-9; its decode at boot 8 was NOT normal (the DB scan stopped, fixed only in 3.0.0.37/.38, which are not packaged). The package sets `BcmMode=0`.
- Battery calibration (pipabattcal, report-only), Type-C 15 W: built, not booted.
- GPU, camera, torch/flashlight, keyboard, OTG: not working / out of the sprint.
- Auto-rotate: disabled on purpose.
