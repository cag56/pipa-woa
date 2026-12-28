# Microphone: one short test (2026-12-17 and 2026-12-20)

**Status: partly.** One recording of about 10 seconds was normal. The microphone is switched off by default and has not
been used since.

Every line says how it is known: **[log]** a machine log, **[maintainer]** heard by the maintainer.

| Date | Driver | Result |
|---|---|---|
| 2026-12-17, boot 9 | `pipa-audio` 1.0.7.6 | Internal hardware check passed twice: signal on both channels, no clipping, no register mismatch. Windows does not see a microphone in this version **[log]** |
| 2026-12-20, start 5 | 1.0.7.8 | Installed; microphone armed for one test **[log]** |
| 2026-12-20, start 6 | 1.0.7.8 | The recording device appears in Windows, hardware ready, 0 of 35 register mismatches **[log]**. **A 10-second recording in Voice Recorder was audible and normal** **[maintainer]**. Music before the recording was clean |

A second recording, made by our own test script, was quiet (about -37 dBFS). The script recorded 8-bit mono at 11 kHz and
ended with an error of its own, so it says little about the microphone.

## Not tested

- a long recording (10 minutes);
- opening and closing the microphone many times;
- music and recording at the same time;
- sleep while the microphone is on;
- the microphone with `pipa-audio` 1.0.8.0, the version in use since 2026-12-25.

Bluetooth headset microphones (HFP) do not work.

Related: [sound.md](sound.md), [status log](../STATUS_LOG.md).
