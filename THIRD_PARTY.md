# Third-party code and licenses

Checked on 28 Dec 2026 against the license files and SPDX headers of the upstream projects and against our own tree.
Not every single line was compared, and this is not legal advice.
Rule: if the origin or the license of a file is unclear, the file is not here.
If you find your work here without credit, or with the wrong license, please open an issue.

## Folders of this repository

| Folder | Origin | License |
|---|---|---|
| `drivers/inf-only`, `pipaaw`, `pipabl`, `pipachg`, `pipadsp`, `pipapep`, `pipasmmu` | own code | MIT |
| `drivers/pipaprobe` | own code; the HID miniport follows [map220v/nt36523_win](https://github.com/map220v/nt36523_win) (MIT, © 2020 Gustave Monce) | MIT |
| `drivers/pipa-audio` | [lgs3137/windows_oem_xiaomi_elish](https://github.com/lgs3137/windows_oem_xiaomi_elish) `elish-audio`, commit f3f69b642665, through [nishant713/woa-pipa-v2](https://github.com/nishant713/woa-pipa-v2) `drivers/pipa-audio`, commit 3890c456; changes for this tablet are ours | BSD-2-Clause-Patent |
| `drivers/pipa-sensors` | the same elish repository, `elish-sensors`, commit f3f69b642665; changes for this tablet are ours, and `src/elish_smc.asm` was written anew | BSD-2-Clause-Patent |
| `drivers/pipa-common` | own code shared by the two drivers above | BSD-2-Clause-Patent |
| `drivers/pipadod` | [microsoft/Windows-driver-samples](https://github.com/microsoft/Windows-driver-samples) `video/KMDOD`, commit d49bb7d, with our changes | MS-PL |
| `gpu/` | own files, patches by nishant713 and us, parts taken over from SharkyWoA; the base is fetched, see below | AGPL-3.0-or-later |
| `tools/gpuprobe/gpuprobe`, `payload` | own code | BSD-2-Clause-Patent |
| `tools/gpuprobe/vendor/unixnu/pipa` | [xVanTuring/UniXNU-pipa](https://github.com/xVanTuring/UniXNU-pipa), commit cdb3d62; two files changed, see its `README-pipa.txt` | BSD-2-Clause-Patent, UniXNU contributors |
| `tools/gpuprobe/vendor/unixnu/AdrenoFirmware` | [UniXNU/AdrenoFirmware](https://github.com/UniXNU/AdrenoFirmware), commit 20ad3d7 | BSD-2-Clause-Patent, ArmVirtPlatform contributors |
| `uefi/`, `acpi/` | own DXE modules, tables, patcher and tests. No UEFI image. `uefi/tools/genphy.py` writes a header from your own Linux tree; that header is GPL-2.0-only and is not here | MIT |
| `tools/` (the rest), `release/`, `.github/` | own code | MIT |
| `docs/` and the other texts | own | CC BY 4.0 |

Register addresses, bit fields and values in our drivers were read in the Linux kernel, in the Xiaomi kernel sources and in public device
trees. Facts were taken, no code; the headers of the files name the source.

`drivers/pipapep` keeps its structure close to what Windows asks of a power engine plug-in. The interface was learned with the help of
[NikkaGames/QualcommPEP](https://github.com/NikkaGames/QualcommPEP) (MIT, © 2026 Nika Okromtchedlishvili).

## GPU driver: what `gpu/fetch-source.sh` and the build scripts fetch

| Part | Upstream | License |
|---|---|---|
| Kernel driver, D3D11 library, Mesa layer for Windows | [JopangJovan/windows_oem_xiaomi_umi](https://github.com/JopangJovan/windows_oem_xiaomi_umi) `Source/GPU`, commit 7217db8d294a; it comes from SharkyWoA's [Adreno740-KMD](https://github.com/SharkyWoA/Adreno740-KMD), [Adreno740-D3D11-DXVK](https://github.com/SharkyWoA/Adreno740-D3D11-DXVK) and [Adreno740-UMD-Mesa](https://github.com/SharkyWoA/Adreno740-UMD-Mesa) | AGPL-3.0-or-later |
| The port to this tablet (ten patches, in this repository) | nishant713/woa-pipa-v2 `gpu/a650`, commit 7a39903ca305 | AGPL-3.0-or-later |
| Triton files inside the D3D11 library | Turing Software LLC | MIT |
| DXVK | [anonymix007/dxvk](https://github.com/anonymix007/dxvk) 086cea5b0008, a branch of [doitsujin/dxvk](https://github.com/doitsujin/dxvk) | zlib |
| dxbc-spirv; Vulkan and SPIR-V headers | [doitsujin/dxbc-spirv](https://github.com/doitsujin/dxbc-spirv), [Khronos](https://github.com/KhronosGroup) | see each project |
| Mesa, Turnip | [Mesa](https://gitlab.freedesktop.org/mesa/mesa) 3b45ed48e81f | mostly MIT |

`dp.c`, `dp.h`, `dp_hw_core.c` and `dp_hw_core.h` of that base call themselves exact ports of Linux code, while the base is offered under
the AGPL. Linux code is GPL-2.0-only. We do not copy these files here; the question is one for their authors.

`win_iris_ioctl.h`, the interface to the video driver inside the D3D11 library, is SharkyWoA's
([QcomIris](https://github.com/SharkyWoA/QcomIris)), AGPL-3.0-or-later.

## Not in this repository

| What | Why |
|---|---|
| Firmware, Qualcomm and Xiaomi drivers, board data, the DSDT of the tablet, UEFI images, Microsoft files | not ours to give; use your own device |
| Ready `.sys`, `.dll`, `.cat`, installers, certificates, signing keys | this version is source and documents only |
| Hardware video decoding | not finished. It will be a separate driver under GPL-2.0-only, because parts of it are ported from Linux, and it will not be mixed with the AGPL parts |
| Cameras, power rails and other parts of woa-pipa-v2 without a license; elish folders without SPDX lines | no license |
| `elish_cs35l41_otp.h` | GPL-2.0-only, and not the amplifier of this tablet |
| Newer states of the GPU driver | this version holds the state of the 73-minute run. A newer one ran for 41 minutes on 2026-12-28 and is not prepared for publishing yet |

## Projects we read and thank

SharkyWoA, nishant713, lgs3137, JopangJovan, NikkaGames (Nika Okromtchedlishvili), map220v, Gustave Monce, xVanTuring and UniXNU,
Project-Silicium (Mu-Silicium), WOA-Project, Mesa, DXVK, vkd3d-proton, pipa-mainline, hhdy, sjkxciuciu, bubblegg, Evsio0n, scx110a, and the
Linux kernel developers.
