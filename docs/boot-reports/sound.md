# Sound: from an idle DSP to clean speakers (2026-12-05 to 2026-12-25)

**Status: works.** Speakers, both sides, checked by ear by the maintainer. First clean result 2026-12-17; the driver in
use since 2026-12-25 is `pipa-audio` 1.0.8.0.

Every line says how it is known: **[log]** a machine log, **[maintainer]** heard or seen by the maintainer.

## The hardware

Four Awinic AW88261 amplifiers sit behind the audio DSP (ADSP) on a TDM link. Windows can only play sound after the DSP
has been started with its firmware and the amplifiers have been set up. The DSP firmware and the amplifier profile come
from the tablet itself and are not in this repository.

## Two approaches

1. **Our own loader, `pipadsp`** (5 to 12 December). The read-only stages passed, and on 2026-12-11 the driver created
   the shared-memory item that the DSP needs (`PASS_CREATED`) **[log]**. The start of the DSP itself was attempted on
   2026-12-12 and did not happen: a registry flush failed early in the start, and the driver stopped at its own gate
   **[log]**. This path was frozen on 2026-12-14.
2. **`pipa-audio`**, derived from the audio driver of
   [nishant713/woa-pipa-v2](https://github.com/nishant713/woa-pipa-v2), which in turn builds on
   [lgs3137/windows_oem_xiaomi_elish](https://github.com/lgs3137/windows_oem_xiaomi_elish). This is the path that works.

## The starts

| Date | Driver | Result |
|---|---|---|
| 2026-12-16, boot 2 | 1.0.6.4 | The DSP comes up (`AUDIO_READY=1`), no error events. Amplifiers left off on purpose **[log]** |
| 2026-12-16, boot 3 | 1.0.6.4 | **First sound.** All four amplifiers started **[log]**. At 30 % volume the right side is clean, the left side crackles **[maintainer]** |
| 2026-12-16, boot 4 | 1.0.6.5 | No sound: the driver package had not been signed (device code 52). Our mistake, not a hardware problem **[log]** |
| 2026-12-17, boot 5 | 1.0.6.5 | TDM data delay changed from 1 to 0: now both sides crackle, already at 10 % **[maintainer]** |
| 2026-12-17, boot 6 | 1.0.6.6 | **Clean at every level up to 100 %, both sides, tone and music** **[maintainer]** |
| 2026-12-17, boot 7 | 1.0.6.6 | Music is clean with our power plugin `pipapep` 3.0.0.35 **[maintainer]** |
| 2026-12-25 | 1.0.8.0 | Installed; check passed **[log]**; tone and music fine **[maintainer]** |
| 2026-12-28 | 1.0.8.0 | Music stayed clean while the GPU ran at 670 MHz with fast memory **[maintainer]** |

## What caused the crackle

The clock attribute of the TDM interface was 1; Linux uses 4 for the same interface. The same speakers had been clean in
Linux at 30 % and 70 %, so the hardware was fine and the fault had to be in our configuration. With the attribute set to
4 the crackle was gone. The finding is one start with the change against several starts without it.

## Known limits

- Windows stops music a few seconds after the power button is pressed (2026-12-25 **[maintainer]**). It is probably a
  Windows rule for explicit standby, not a driver fault; this is not proven on the tablet.
- No equaliser or speaker tuning like the one in Android.
- Bluetooth hands-free audio (HFP) does not work; that is a separate item.

Related: [microphone.md](microphone.md), [status log](../STATUS_LOG.md), [journey](../JOURNEY.md).
