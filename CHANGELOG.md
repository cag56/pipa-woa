# Changelog

All notable changes to this project are documented here. The format is based on
[Keep a Changelog](https://keepachangelog.com/en/1.1.0/), and the project intends to follow
[Semantic Versioning](https://semver.org/) once releases are tagged (the maintainer sets the tags). The full dated
history is in [docs/STATUS_LOG.md](docs/STATUS_LOG.md).

## [Unreleased]

### Added

- Audio (partial, no sound yet): `pipadsp` read-only stages S1-A, A2 and B and `pipapep` 3.0.0.29 stage C (ADSP QMP on/off, LCX/LMX votes reset to 0) passed on the tablet on 2026-12-05; the ADSP is not started. Code not published yet.
- `pipapep` 3.0.0.28 dry run passed; 3.0.0.29 (ADSP QMP and voltage votes, off by default) installed after a fixed installer check.
- RTC (partial): Correct offline on boot (verified: NTP correction +0 s); the offset file is written from Linux and must be refreshed after a full battery drain — automation pending.
- Wi-Fi and Bluetooth autostart on the `win-r13` image: 3 of 3 cold starts passed (Wi-Fi: 2 of 2 armed) (`tools/windows/autostart`).
- `pipachg` 1.0.0.6: charging about 14 W from the charger (about 9.8 W into the battery), with temperature steps.
- Project documentation: docs index, FAQ and glossary, CONTRIBUTING, SECURITY, issue and pull request templates,
  per-driver README template, docs-lint workflow, driver build template workflow.

### Changed

- Bluetooth Audio Gateway (HFP) is disabled by the autostart; A2DP is unaffected.

### Known issues

- Sleep with Wi-Fi active is not tested; HFP/SCO (microphone) does not work; no GPU acceleration.

## History before the first tagged release

Short summary of [docs/STATUS_LOG.md](docs/STATUS_LOG.md); versions are driver or image names, not release tags.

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
