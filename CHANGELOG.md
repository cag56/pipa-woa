# Changelog

All notable changes to this project are documented here. The format is based on
[Keep a Changelog](https://keepachangelog.com/en/1.1.0/), and the project intends to follow
[Semantic Versioning](https://semver.org/) once releases are tagged (the maintainer sets the tags). The full dated
history is in [docs/STATUS_LOG.md](docs/STATUS_LOG.md).

## [Unreleased]

This version: code and documents. No ready-made drivers and no installer.

### Added

- **Sound**: `pipa-audio` (origin in [THIRD_PARTY.md](THIRD_PARTY.md)). Four speakers, clean at all levels.
- **Pen**: Xiaomi Smart Pen 2 in `pipaprobe`, with pressure and buttons.
- **Sensors**: `pipa-sensors`: accelerometer, gyroscope, light sensor.
- **GPU (experimental, started by hand)**: Adreno 650 driver with Direct3D 11 (origin in
  [THIRD_PARTY.md](THIRD_PARTY.md)).
  Longest run 73 minutes on 2026-12-28. The newer build of that evening (41 minutes) is not in this version.
- **Automatic rotation**, only while the GPU driver runs.
- **Microphone (one short test)**: off by default.
- **Fast memory** at 2736 MHz through `pipapep`, switched on by hand.
- Mobile hotspot in Windows works (checked by the owner on 2026-12-28).
- Brightness through the Windows slider, with the GPU driver (`pipabl` 1.0.0.5).
- Documents: [journey](docs/JOURNEY.md), reports on sound, pen, sensors, microphone and GPU,
  [THIRD_PARTY.md](THIRD_PARTY.md).
- Clock: correct at start without a network. After a full discharge the offset must be written again from Linux.
- Wi-Fi and Bluetooth autostart (`tools/windows/autostart`).
- `pipachg` 1.0.0.6: about 14 W from the charger, 9.8 W measured into the battery, with temperature steps.
- Docs index, FAQ and glossary, CONTRIBUTING, SECURITY, issue and pull request templates, docs-lint workflow.

### Changed

- README shortened. The dated table is now [docs/STATUS.md](docs/STATUS.md); diagram, layout and glossary are in
  [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md), and all credits in [docs/THANKS.md](docs/THANKS.md).
- Roadmap, safety rules, building notes and FAQ rewritten for the state of 2026-12-28. Statements that there is no
  sound, pen, sensor or GPU support are gone.
- Our own audio DSP loader `pipadsp` is frozen; `pipa-audio` replaced it.
- Bluetooth Audio Gateway (HFP) is disabled by the autostart; A2DP is unaffected.

### Removed

- The `release/` folder: drafts of an installer that does not work yet. It stays in the history and comes back with a real
  release.

### Fixed

- Blue screen 0xA0 at every shutdown and restart (UEFI image patch, 2026-12-19).

### Known issues

- The GPU driver does not start with Windows, and recovery after a hang is unproven.
- No deep sleep; sleep with Wi-Fi is not tested.
- Music stops a few seconds after the power button is pressed.
- No hardware video decoding, cameras, flashlight, pen charging or headset microphone.

## History before the first tagged release

Short summary of [docs/STATUS_LOG.md](docs/STATUS_LOG.md); versions are driver or image names, not release tags.

- **2026-12-25 to 2026-12-28**: second GPU driver: 30 minutes at 305 and 525 MHz, then 73 minutes at up to 670 MHz, then
  41 minutes with a newer build; first read-only video probe; light
  sensor; brightness slider; `pipaprobe` 1.0.0.54, `pipa-audio` 1.0.8.0, `pipa-sensors` 1.0.3.2.
- **2026-12-20 to 2026-12-24**: first GPU driver: first programs and first desktop on the GPU; fast memory; one microphone
  recording.
- **2026-12-16 to 2026-12-19**: pen; first and then clean sound; accelerometer and gyroscope; shutdown blue screen fixed.
- **2026-12-10 to 2026-12-14**: own DSP loader `pipadsp` 0.2 and 0.3; the start of the DSP failed; path frozen.
- **2026-12-05**: `pipadsp` read-only stages S1-A, A2, B PASS; `pipapep` 3.0.0.28 dry PASS; 3.0.0.29 install (first attempt BAD
  by an installer-check bug, rollback to .28, fixed, OK); stage C (ADSP QMP, LCX/LMX votes) PASS; ADSP not started.
- **2026-12-04**: Wi-Fi stable for 60+ minutes (boot 6) and enabled in one step (boot 7); `pipapep` 3.0.0.25 to
  3.0.0.27 with read-only RPMh/EPSS/TSENS modules; charging 900 mA ceiling explained; `pipachg` 1.0.0.3 to 1.0.0.5
  (about 6 W into the battery); `pipadsp` and pen mode in `pipaprobe` built.
- **2026-12-03**: first Wi-Fi in Windows (boot 5, `win-r13`): SMMU stream IDs created under the hypervisor, BDF-to-SID
  table written by UEFI; power and volume buttons; `pipaaw` probe built.
- **2026-12-02**: independent review of earlier claims; some were withdrawn and are not repeated.
- **2026-11-29 to 2026-11-30**: charger float voltage confirmed; USB tethering; `pipapep` v3 with CPU performance
  states and thermal limiter; touch watchdog.
- **2026-11-10 to 2026-11-12**: minimal PEP for the Type-C node; USB host (OTG hub, keyboard, tethering) with INF-only
  packages.
- **2026-11-08 to 2026-11-09**: touch bring-up (`pipaprobe`): firmware load, multi-touch over a HID miniport.
- **2026-11-07**: first KMDF skeleton of the touch driver and the first CI workflow.

[Unreleased]: https://github.com/cag56/pipa-woa/commits/main
