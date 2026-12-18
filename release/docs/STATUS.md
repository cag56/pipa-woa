# pipa-woa v0.1 DRAFT - status

Dates and line pointers refer to the maintainer's private `notes/log.md` (not in this repo). "Proven" = seen on the tablet, not only built.
Hardware: Xiaomi Pad 6 (pipa, SM8250). Windows 11 ARM64, test signing, our UEFI images (see INSTALL).

## Components in the package

| Component | Driver / build | Signed | Proven where (log.md) | Verdict |
|---|---|---|---|---|
| Audio (speakers, 4x AW88261) | pipa-audio **1.0.7.6** (audio-1076-mic a3c970a, CI 50030413320), sys 6384727a, cat 5cf135d2, inf 6eaee1bb | 2CE3B264 | Speakers: 1.0.7.6 at boot 8 (oem56) and boot 9 (check: audio PASS; mic code off by default, `MicEnable` absent = 1.0.7.5 behaviour); the speaker fix itself (`TdmClkAttr` 1 -> 4) was confirmed at boot 6 (1.0.6.6, owner: clean at all levels). **Caveat:** the exact build run at boots 8-9 was an earlier 1.0.7.6 build; the packaged sys 6384727a is the final reviewed one (Z1/Z2 teardown fixes, opus review GO, signature-only difference vs CI) and has not been checked on the tablet as such | WORKS (speakers). Microphone: hardware self-check PASS at boot 9 (internal, `MicStage` 1-3); **no Windows capture endpoint yet** (1.0.7.8 not run on hardware: not packaged). Diagnostics (AmpDump/AmpPoll/PbStat) are still ON by default |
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
- Audio **1.0.7.6** (mic code with `MicEnable` default 0): boot 8 speakers PASS (oem56); boot 9 speakers PASS and the microphone hardware self-check PASS on both channels (peak > 0, no clipping). The Windows capture endpoint (MicStage 4) and sleep are **not done**. The package now contains 1.0.7.6 (rebuilt 18.12.2026, `MANIFEST.sha256`); microphone endpoint 1.0.7.8 and pipapep .37 have not run on hardware and are NOT packaged.
- UEFI image `kep-ge80-p1` (fix for the shutdown BSOD 0xA0): built by `uefi/patcher/`, **EXPERIMENTAL, not booted yet**.

## Open items / unclear
- **PEP version for the package is unclear.** The tablet that produced all the "works" rows above ran pipapep 3.0.0.30 (oem55) at boot 5, which is the "boot E" signed build with an ADSP service key compiled into the .sys (BUILD-INFO) - it must NOT be shipped. Key-free: 3.0.0.35 was booted at boot 7 (audio plays clean, key check negative); 3.0.0.27 is untested with audio. v0.1 does not ship a PEP and requires an installed one (the package alone does not work: it also needs the UEFI image r13a).
- Audio INF defaults: `pipa-audio.inf` carries no `TdmClkAttr`/`TdmDataDelay` keys; the defaults are compiled in (TdmClkAttr 4, TdmDataDelay 0 per log 17.12 and the opus review "GO with defaults"). The shipped installer writes no override.
- `flag_adsponly` (ADSP up, no TDM/amps = no sound) is deliberately not shipped, and the installer deletes it if present; `flag_norails` is kept (as in the working bundle).
- Audio needs the firmware blobs from the device itself (Qualcomm/Xiaomi). They are only in the local package, never in git.
- The UEFI images (D2, r13a) are required and not part of this package.
- AmpPoll boot-6 confirmation, and the diagnostics (AmpDump/AmpPoll/PbStat) are still ON by default in 1.0.7.6 (diagnostic only).

## How to supply the PEP (owner decision, NOT made here)
1. Ship nothing; the user brings a PEP built elsewhere (current state; v0.1 then works only for someone who already has one).
2. Ship the signed key-free pipapep 3.0.0.35 (booted at boot 7, audio clean) inside the package, as a fifth component with its own gates.
3. Ship pipapep as source plus a CI recipe (GitHub Actions) so the user builds and signs it with their own test certificate.
4. Separate private "PEP package", handed over individually with the UEFI patcher inputs; the public package stays driver-only.
5. Wait for a PEP that is sleep-capable and reviewed (3.0.0.36/.37 are not run on hardware); v0.1 stays as the documented limit until then.

## Not in v0.1 (not working or not proven)
- Sensors (pipa-sensors 1.0.3.x): installed (off) at boot 8, switched on at boot 9; no verified sensor data yet, not packaged.
- Pen charging (pipanu, nu1665): built, not booted (a grafted `acpitabl.dat` is still pending).
- Microphone: plan only (mic-plan 17.12), no code.
- Sleep / deep idle (pipapep 3.0.0.34/35 SlpStats/SlpQuiet): built, not booted.
- Battery calibration (pipabattcal, report-only), Type-C 15 W: built, not booted.
- GPU, camera, torch/flashlight, keyboard, OTG: not working / out of the sprint.
- Auto-rotate: disabled on purpose.
