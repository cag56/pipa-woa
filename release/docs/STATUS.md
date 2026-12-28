# pipa-woa v0.1 DRAFT - status

> [!WARNING]
> **Draft, not available.** This text was written on 2026-12-21 for a planned version 0.1. There is no installer, no package
> and no ready-made driver to download, so the steps below cannot be followed. It is kept as a record. Versions and results
> in it are out of date: the current state is in the [project README](../../README.md).

Dates refer to the maintainer's own notes (not in this repository). "Proven" = seen on the tablet, not only built.
Hardware: Xiaomi Pad 6 (pipa, SM8250). Windows 11 ARM64, test signing, our UEFI images (see INSTALL).

## Components in the package

| Component | Driver / build | Signed | Proven where | Verdict |
|---|---|---|---|---|
| Audio (speakers, 4x AW88261) | pipa-audio **1.0.7.6** (audio-1076-mic a3c970a, CI 50030413320), sys 6384727a, cat 5cf135d2, inf 6eaee1bb | test-signed | Speakers: 1.0.7.6 at boot 8 (oem56) and boot 9 (check: audio PASS; mic code off by default, `MicEnable` absent = 1.0.7.5 behaviour); the speaker fix itself (`TdmClkAttr` 1 -> 4) was confirmed at boot 6 (1.0.6.6, owner: clean at all levels). This exact signed build (sys 6384727a) is the one installed on the tablet at boot 8 and used at boot 9 | WORKS (speakers). Microphone: hardware self-check PASS at boot 9 (internal, `MicStage` 1-3); the capture endpoint exists only in 1.0.7.8 (see Update 20.12.2026), which is NOT packaged. Diagnostics (AmpDump/AmpPoll/PbStat) are still ON by default |
| Touch + pen | pipaprobe **1.0.0.53** (pen-sprint f9e8a96, CI 49366253692), sys 81875355, cat 8ca28e14, inf bc2da62d | test-signed | Pen: 16.12 boot 2 "pen WORKS (draws, pressure, buttons)" (owner, visual; boot 5 driver store still holds this version). Touch: working since 1.0.0.29 (log 14.12 inventory 1.4, 01.12) | WORKS. Partial: pen registry counters (`Pen_*`) were not captured in that boot; pen charging is not in v0.1 |
| Brightness (KTZ8866) | pipabl **1.0.0.2** (fe15055, CI 46437439163), sys cfc5ee28, cat dc8a4086, inf 75fd71ff | test-signed | 30.11 "B09 GO": chip ID 0x21 read, levels 508/817/663/Off-On/1022 read back, Errs 0, level survived reboot; still in the driver store at boot 5 (16.12) | WORKS. Default cap MaxLevel=1228 |
| Charging (limit filter) | pipachg **1.0.0.6** (d3799e9, CI 47453955081), sys 6ad9a89a, cat 3c900584, inf 65becbaa | test-signed | 05.12 A3 PASS: input limit 2.8 A, about 9.8 W into the battery (10 min, 31 C); owner decision 05.12 (log): 2000 mA default, switch kept; in the driver store at boot 5 | WORKS. Default 2000 mA (INF `IclMa=2000`, FV unchanged, 9 V NO-GO); 2800 mA (`IclMa=3000`) is opt-in only. It changes the PMIC input limit, so it is NOT in the installer defaults: explicit `-Components charging` plus its own Y/N. Uninstall only disables it (`UserOff=1`) |
| PEP (power plugin, `ACPI\PIPA0002`) | pipapep **3.0.0.35** (`sleep-m1-sprint` 5f86459, CI 50012098329, source in `drivers/pipapep`), sys c5646cc7, cat dc77433a, inf d5b3714b; default build: ADSP_SVC_KEY 0, no key | test-signed | 17.12 boot 7: Start 0, audio plays clean on r13a with this PEP; key check negative (log 17.12); still the PEP on the tablet at boots 8-9 (BcmMode 1 there, read-only). Checked again 18.12 on the laptop: the signed .sys equals the CI .sys outside the signature, and the pepif key-service GUID is not in the binary | WORKS as the PEP base. Boot-start power driver: component `pep` is **opt-in** (never in the defaults), own gates, reboot needed. Sleep (M0/M1/M2), DDR/BCM voting, ADSP-rail modes: off by default; sleep is NOT done |

## Not packaged, state known

| Item | State | Evidence |
|---|---|---|
| RTC (clock) | WORKS, but it is UEFI-side (PipaRtcInfoDxe + `RTCInfo.bin`), not a Windows driver | 05.12 "RTC verdict PASS": boot 0x5c, NTP step 0 s |
| Wi-Fi | WORKS on our tablet (partial for this release): at boot 10 (19.12) it came up by itself via Qualcomm `qcwlan` + our `radio-auto`/`netpriv` scripts, SSH worked; source scripts are in `release/wifi/` (owner decision: Y, scripts without blobs); the Qualcomm driver/firmware, helper scripts `common.cmd`/`smmu-run.cmd`/`netpriv.ps1` and the UEFI PCIe route must be supplied by the user, nothing works without them; known gap: crash inside the Start=3 window (fix `session-radiofix` laptop-only, not tested on a tablet); `qcwlan` stays Start=4 on disk; blobs are NOT in v0.1 | 19.12 22:08 "Wi-Fi by itself, WIFI=DONE Fails=0"; 16.12 boot 3; 05.12 autostart 3/3 |
| Bluetooth | NOT confirmed now: radio Off at the check of 19.12; older test 05.12 autostart 3/3 and HFP passed; not packaged | 19.12 check WARN (radio Off); 05.12 |

## Update 18.12.2026 (from notes, boots 7-9 on the tablet)
- pipapep **3.0.0.35** (key-free, signed): boot 7 audio plays clean on r13a (blocker "PEP key" closed); the package now carries it as opt-in component `pep` (owner decision 18.12.2026: option 2 below).
- Audio **1.0.7.6** (mic code with `MicEnable` default 0): boot 8 speakers PASS (oem56); boot 9 speakers PASS and the microphone hardware self-check PASS on both channels (peak > 0, no clipping). The Windows capture endpoint (MicStage 4) and sleep are **not done**. The package now contains 1.0.7.6 (rebuilt 18.12.2026, `MANIFEST.sha256`); microphone endpoint 1.0.7.8 (it has since run on hardware, see Update 20.12.2026) and pipapep .37 and later are NOT packaged.
- UEFI image **`r13a-kep-ge80-p1`** (sha256 b880763e..., r13a + the 0xA0 fix, built by `uefi/patcher/` from r13a, bit-identical to ours): booted on the tablet 19.12 (boot 10): clean shutdown 3 times (2 with this image), no 0xA0; at the same boot audio, sensors, touch, battery and Wi-Fi/SSH checks passed (log 19.12 21:31, 21:55, 22:08). This is the recommended daily image. The ProfileSelect variants (ps2, `kep-ge80-p1`, cd47f117) stay EXPERIMENTAL (cd47f117 booted once with the D2 profile). A quiet variant (no debug text) is reviewed but NOT booted and not in v0.1.

## Update 20.12.2026 (starts 0-7 on the tablet; status per claim: PROVEN = seen on the tablet, LAPTOP = laptop/CI only, PLANNED)
| Claim | Status | Detail |
|---|---|---|
| Microphone with pipa-audio **1.0.7.8** | PROVEN, one short test | Start 6 (20.12 21:02-21:05): after the owner's Y the mic was armed for ONE test; Windows capture endpoint appeared, hardware ready, readback mismatches 0/35; the owner confirmed a normal audible 10 s recording in Voice Recorder (the kit's own MCI recording was quiet, about -37 dBFS, and its exit code 18 was a kit fault). NOT tested: long recording (10 min), 10x open/close, music + recording together, sleep. Off by default (`MicEnable`/`MicStage` back to 0 on disk after each start) |
| Audio package contents | LAPTOP | The package still has 1.0.7.6 (no endpoint). 1.0.7.8 is not in `MANIFEST.sha256`; adding it is an OPEN owner decision (plans/release-v01-20261221.md) |
| pipapep **3.0.0.38** | PROVEN as dry run | Dry run only (read-only, no writes) |
| pipapep **3.0.0.40** | PROVEN installed | Installed on the tablet 20.12 (start 4); Pep_Build 0x30028 at boot B; not in the package (the package has .35); which one ships is an OPEN owner decision |
| DDR speed-up (BcmMode 2) | PROVEN in ONE start (boot B 20.12) | Required the owner's final Y and a confirmation in that same start; at 40.9 C: memory write about 1.6x, copy 1.16x, read within noise; screen, touch, sound OK. The permission does not survive a reboot. NOT a v0.1 feature, not enabled by the installer, no repeat start yet |
| Pen charging | NOT working (as before) | Pen writing as before; pipanu stays out of the package |
| GPU | NOT usable | Start 7 (20.12 21:37-21:41): install and read-only probe passed; load FAILED, Code 31, status 0xC00000BB; GPU not touched, safe state read back, screen and touch normal. Cause being analysed (laptop) |
| Quiet UEFI image (480bc9a8) | PARTIAL: started once, cleanly; three clean starts are required | Start 3 (20.12): all stages OK, Wi-Fi/audio service OK, clean shutdown confirmed by the owner; NOT in v0.1 |
| UEFI image `r13a-kep-ge80-p1` (b880763e) | PROVEN, 8 clean shutdowns confirmed by the owner | 3 on 19.12, 5 on 20.12; no 0xA0; recommended image. The patcher reproduces it bit-identically from our r13a (LAPTOP, acpicheck PASS); a from-scratch build v1 -> r13a is NOT verified |
| Sleep, Bluetooth, battery calibration, sensors packaging | PLANNED | unchanged |

## Open items / unclear
- **PEP**: decided 18.12.2026 (owner): the signed key-free pipapep 3.0.0.35 is shipped inside the private package as the opt-in component `pep`; the source is in `drivers/pipapep` (3.0.0.35). The tablet's boot-5 build 3.0.0.30 had an ADSP service key compiled in and must never be shipped. Publication of anything only after a separate owner Y (see the shared-lines check in the private plan `pipapep-shared-lines-20261218`).
- Audio INF defaults: `pipa-audio.inf` carries no `TdmClkAttr`/`TdmDataDelay` keys; the defaults are compiled in (TdmClkAttr 4, TdmDataDelay 0 per log 17.12 and the review "GO with defaults"). The shipped installer writes no override.
- `flag_adsponly` (ADSP up, no TDM/amps = no sound) is deliberately not shipped, and the installer deletes it if present; `flag_norails` is kept (as in the working bundle).
- **Vendor firmware is NOT in the package.** `adsp.*` and `aw88230_*` are Qualcomm/Xiaomi files from the device itself: the user must copy them from their own tablet into `firmware\pipa-audio\` and append their sha256 lines to `MANIFEST.sha256` BEFORE install; a package that contains them (local private build with `-IncludeVendorFirmware`) must never be handed to anyone, and they are never in git.
- The UEFI images (D2, r13a, r13a-kep-ge80-p1) are required and not part of this package (you build them with `uefi/patcher/`).
- AmpPoll boot-6 confirmation, and the diagnostics (AmpDump/AmpPoll/PbStat) are still ON by default in 1.0.7.6 (diagnostic only).

## How the PEP is supplied (owner decision 18.12.2026: option 2)
Chosen: ship the signed key-free pipapep 3.0.0.35 inside the private package as component `pep` and keep its source in the repository. Not chosen: (1) ship nothing and let the user bring a PEP;
(3) source plus CI recipe only; (4) a separate private PEP package; (5) wait for a sleep-capable PEP (3.0.0.36+ not run on hardware). Install: `install.cmd -Components pep` (own Y/N, shows the installed version, refuses a downgrade,
writes the risky switches RpmhMode EpssMode TsCapMode AdspMode SleepM0 SlpStats SlpQuiet BcmMode BcmWriteOk = 0), REBOOT, then `install.cmd` for the rest. Rollback: boot D2, `uninstall.cmd -Components pep` sets Enable=0 (reboot).

## Not in v0.1 (not working or not proven)
- Sensors (pipa-sensors 1.0.3.x): installed (off) at boot 8, switched on at boot 9; accelerometer and gyroscope deliver live data, magnetometer and proximity gave none; not packaged.
- Pen charging (pipanu, nu1665): NOT working. Boot 9 B1 (probe) passed; boot 10 B2 (TX) FAILED: the chip answered on I2C but `Nu_FwVer` read 0 (log 19.12 21:47, 22:09); the 19.12 check shows pen WARN. 20.12 B2 with the test driver pipanu 1.0.0.5 PASSED: firmware 0x11, CRC 0x66 (log 20.12 19:32); charging itself (B3) not attempted. Not packaged.
- Microphone: the hardware self-check (MicStage 1-3 in audio 1.0.7.6) passed at boot 9 on both channels. The Windows capture endpoint (M4, audio 1.0.7.8) worked once in a short test on 20.12 (start 6; long recording and repeat NOT tested; off by default) but is not packaged (decision open).
- Sleep / deep idle: not done; no sleep with this package was measured. Older measurements with other builds: 25 sleeps with 0-71 % deep-idle residency, one 73 min sleep at 70 % (11.12, pipapep 3.0.0.30); the claim that this is a "loop" is not proven (log 20.12). The modules (SleepM0, SlpStats, SlpQuiet in pipapep 3.0.0.32-35) are in the source, off by default. DDR/BCM: the tablet ran `BcmMode=1` (read/log only, no writes) at boots 8-9; 3.0.0.38 ran as a dry run and 3.0.0.40 is installed on the tablet (DDR speed-up proven in one start only, see Update 20.12.2026); both are NOT packaged. The package sets `BcmMode=0`.
- Battery: Windows and Linux percentages differ by about 14 % (owner, log 18.12 19:46); calibration (pipabattcal, report-only) is not done. Type-C 15 W: built, not booted.
- GPU: NOT usable (Basic Display only); on 20.12 the GPU driver was installed but its load failed with Code 31 (probe passed). Camera, torch/flashlight, keyboard, OTG: not working / out of v0.1.
- Auto-rotate: disabled on purpose.
