# SOURCES - who gave what (v0.1 DRAFT)

> [!WARNING]
> **Draft, not available.** This text was written on 2026-12-21 for a planned version 0.1. There is no installer, no package
> and no ready-made driver to download, so the steps below cannot be followed. It is kept as a record. Versions and results
> in it are out of date: the current state is in the [project README](../../README.md).

Honest status: licences were NOT audited. "unknown" means we did not find a licence file or header, not that none exists. Nothing here is a legal opinion.
The release package is private; if it is ever made public, every row marked unknown/derived must be cleared first.

## Our own work (in the package)
| Part | Origin | Licence |
|---|---|---|
| pipabl (backlight KTZ8866), pipaprobe (touch+pen), pipachg (charge filter) | written by us (development repository, not public), register facts cross-checked with the Linux driver code and Android sources below | pipachg: MIT (as in the public staging repo); pipabl/pipaprobe: not stated yet |
| pipa-audio 1.0.7.6 | **derived** from the v2 `pipa-audio` (below), changed by us (AFE clock fix, AmpPoll, buffered log, KMUTEX-guarded AmpPoll, microphone path, off by default) | inherits v2 status, see below |
| install scripts, docs | ours | to be set before any publication |
| test certificate | none is offered: everybody makes their own | n/a |

## Third-party projects used
| Project | Upstream | What we took / used it for | Licence status |
|---|---|---|---|
| **v2** woa-pipa-v2 (nishant713) @3890c45 | github.com/nishant713/woa-pipa-v2 | The `pipa-audio` driver source (ADSP PAS boot, SMEM/GLINK/APR, AFE TDM, 4x AW88261) and its firmware layout; the `ACPI\PIPA0008` approach. Our audio fix was found by comparing with Linux, but the code base is v2's | No root LICENSE file in the repo. `drivers/pipa-audio/src/*` headers say SPDX BSD-2-Clause-Patent (derived from elish-audio per their docs). `pep/QualcommPEP/LICENSE` is MIT. Other v2 drivers: no licence. Status: **headers only, unverified** |
| **elish** windows_oem_xiaomi_elish (lgs3137 / Luoxueowo) @f3f69b6 | github.com/lgs3137/windows_oem_xiaomi_elish | Origin of the elish-audio code that v2 builds on (the TDM clock attribute value 1 we corrected came from there); inventory/reference for sensors, GPU (not used) | No LICENSE file. SPDX BSD-2-Clause-Patent in several sources; `elish_cs35l41_otp.h` is GPL-2.0-only (we do not use it). Binaries in that repo are Qualcomm/Xiaomi blobs, not ours |
| **Linux pipa-mainline** (and mainline Linux sound/soc/qcom) | github.com/pipa-mainline/linux (branch pipa/6.15.11); `sound/soc/qcom/sm8250.c`, `qdsp6/q6afe-dai.c`, `q6afe.h` | Reference only: device tree, AW88261, NT36532 command set, and the evidence for `TdmClkAttr=4` (`q6afe-dai.c:472-476`). Register values and sequences were reimplemented | Linux kernel: GPL-2.0-only. We do not knowingly copy kernel code into the shipped drivers; this was not audited line by line |
| **ios-umi** (qcom-toolbox) | github.com/qcom-toolbox/ios-umi | Reference for SM8250 (Mi 10) bring-up | unknown |
| **QualcommPEP** (NikkaGames) | github.com/NikkaGames/QualcommPEP | Reference for PEP structure; our `pipapep` is a separate implementation and is NOT in v0.1 | MIT file present in the v2 copy; upstream not checked |
| xiaomi-pipa-firmware (pipa-mainline) | github.com/pipa-mainline/xiaomi-pipa-firmware | Reference for the firmware set (kept in a local third-party folder, not in git) | unknown; vendor blobs |
| Others in the private index (`plans/third-party-index.md`): UsbNabu, nabu-charger, NabuPen-Windows, alioth-woa-drivers, NabuPrimeCore, woa-pipa (DevEslam1), renegade-apollo, device_xiaomi_pipa (LineageOS), xiaomi-elish-driver-pack, libssc, hexagonrpc, Mu-Silicium, windows_silicon_qcom_kona, Project-Aloha nabu, MiPad5-Drivers, mesa, Xiaomi-fix-battery-one-percent, hackios umi, windows-driver-samples | see the index | Read-only references; nothing from them is in the v0.1 package | not checked, per project |
| Mu-Silicium | github.com/Project-Silicium/Mu-Silicium | UEFI base our images are built on (images not in this package) | not checked |

## Vendor files (never in git)
`firmware\pipa-audio\*` (`adsp.b00..b18`, `adsp.mdt`, `aw88230_2113_pipa.bin`): the device's own Qualcomm/Xiaomi firmware. Not ours, no redistribution right assumed; only listed by name + sha256 in `MANIFEST.sha256`.
