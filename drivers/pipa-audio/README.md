# pipa-audio 1.0.8.0 (speakers and microphone through the ADSP, ACPI\PIPA0008)

## Summary

| | |
|---|---|
| **What it does** | PortCls/WaveRT audio driver: starts the ADSP, talks to it over GLINK and APR, and plays through the four AW88261 amplifiers. |
| **Status** | Speakers work on the tablet since 2026-12-17; 1.0.8.0 installed 2026-12-25, tone and music heard by the owner. The microphone passed one short test on 2026-12-20 and is off by default. This text has cleaned comments and one reworded log line; the rest of the code is what ran. |
| **Hardware ID** | `ACPI\PIPA0008` |
| **License** | BSD-2-Clause-Patent, see [LICENSE](LICENSE) |

## Risks

The driver starts a signed DSP image, writes to shared SoC state (SMEM, SMMU, AOSS QMP, clocks and pins of the LPASS) and drives real
speakers. A wrong amplifier profile or a raised level can damage them: start at a low volume and do not lower `AmpBaseAtten` or
`RightAttenFloor`. Temperature and excursion of the speakers were not measured. A fault in the DSP start can hang or restart the tablet.

## You must supply yourself

No firmware is in this repository. The driver reads these files of **your own** tablet from `System32\drivers\pipa-audio`:

- the ADSP image, `adsp.mdt` and `adsp.b00`, `adsp.b01`, ...;
- the Awinic profile `aw88230_2113_pipa.bin`.

## Install and uninstall

Build it ([../../docs/BUILDING.md](../../docs/BUILDING.md)), test-sign it, put the firmware in place, then from an elevated prompt
`pnputil /add-driver pipa-audio.inf /install`. Uninstall: `pnputil /delete-driver <oemNN.inf> /uninstall`.

## Registry parameters

`Services\PipaAudio\Parameters`, all optional: `MicEnable` and `MicStage` (absent = microphone off), `ColdStartRetries`, `WatchIdleMs`,
`AmpBaseAtten`, `RightAttenFloor`, `AmpStartRetry`, `AmpDump`, `PbStat`, `TdmDataDelay`, `TdmClkAttr`, `Diag*`. They are explained where
`src/elish_sound.c` and `src/pipa_mic.h` read them. The log is `%SystemRoot%\Temp\pipa-audio.log`.

## Rollback

Set `Services\PipaAudio\Start` to 4 (offline if Windows does not start), or uninstall the driver.

## Tests

`bash tests/run.sh` (Linux, clang): the real `elish_sound.c` and `elish_adsp.c` against a small model of the ADSP with late and missing
answers, plus the tests of the cold start, the microphone tables and the lock mode.

## Origin

Based on lgs3137's `elish-audio` for the Xiaomi Pad 5 Pro,
[windows_oem_xiaomi_elish](https://github.com/lgs3137/windows_oem_xiaomi_elish) (`Sources/elish-audio`, commit `f3f69b642665`), through
nishant713's [woa-pipa-v2](https://github.com/nishant713/woa-pipa-v2) (`drivers/pipa-audio`, commit `3890c456`). Both carry the SPDX line
BSD-2-Clause-Patent. Files that start with `pipa_` and everything in `tests/` are ours, except `pipa_aw88261.c`, which comes from
woa-pipa-v2 with our changes. Register values for this tablet were read from Linux on the same tablet; no Linux code is in here.
