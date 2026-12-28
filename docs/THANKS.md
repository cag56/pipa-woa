# Thanks

[Back to the README](../README.md)

This port builds on work that other people published. Where their code is in this repository, their licence and
notices stay with it; the exact list is in [THIRD_PARTY.md](../THIRD_PARTY.md).

**Sound, sensors and the GPU would not exist here without:**

| Project | What we owe to it |
|---|---|
| [nishant713/woa-pipa-v2](https://github.com/nishant713/woa-pipa-v2) | Public Windows work on this tablet, the audio driver we adapted, and the Adreno 650 work our GPU driver builds on |
| [lgs3137/windows_oem_xiaomi_elish](https://github.com/lgs3137/windows_oem_xiaomi_elish) | Audio and sensor drivers for the Xiaomi Pad 5 Pro, the origin of ours, and the base of our first GPU driver |
| [SharkyWoA](https://github.com/SharkyWoA) | The Adreno 740 driver for Windows (kernel driver, Mesa, DXVK and VKD3D parts), from which our GPU driver descends |
| [JopangJovan/windows_oem_xiaomi_umi](https://github.com/JopangJovan/windows_oem_xiaomi_umi) | The Adreno 650 version for the Xiaomi Mi 10, and a reference for audio and sensors |
| [sjkxciuciu/WOA-AT-ELISH](https://github.com/sjkxciuciu/WOA-AT-ELISH) | Mesa's Turnip driver on Windows for the Adreno 650 |
| [Mesa](https://www.mesa3d.org/) | Turnip (Vulkan) and Zink, the open drivers for Adreno |
| [DXVK](https://github.com/doitsujin/dxvk), [anonymix007/dxvk](https://github.com/anonymix007/dxvk) | Direct3D on top of Vulkan, and the version that works as a Windows display driver library |
| [xVanTuring/UniXNU-pipa](https://github.com/xVanTuring/UniXNU-pipa) and [UniXNU](https://github.com/UniXNU) | Adreno 650 power and firmware code; it is part of [tools/gpuprobe](../tools/gpuprobe/) |
| [vkd3d-proton](https://github.com/HansKristian-Work/vkd3d-proton) | Direct3D 12 on top of Vulkan (not yet used on the tablet) |
| [NikkaGames/QualcommPEP](https://github.com/NikkaGames/QualcommPEP) | An open power plugin for Qualcomm chips, our reference for the Windows power interfaces |

**Starting Windows at all:**

| Project | What we owe to it |
|---|---|
| [Project Silicium / Mu-Silicium](https://github.com/Project-Silicium/Mu-Silicium) | UEFI for Snapdragon devices, the family our base image belongs to |
| [RandomUx69/Port-Windows-11-Xiaomi-Pad-6](https://github.com/RandomUx69/Port-Windows-11-Xiaomi-Pad-6) | The community UEFI image for this tablet that our images are patched from |
| [Project Mu](https://microsoft.github.io/mu/), [EDK II](https://github.com/tianocore/edk2) | The build system of the UEFI modules |
| [WOA-Project](https://github.com/WOA-Project) | Windows on Snapdragon in general, and guides to the platform packages |
| [Project Aloha](https://github.com/Project-Aloha/windows_xiaomi_platforms) | The Windows port for the Xiaomi Pad 5, our reference for device layout |
| [map220v/nt36523_win](https://github.com/map220v/nt36523_win) and Gustave Monce | The model for a Windows touch driver on this family of controllers |
| [microsoft/Windows-driver-samples](https://github.com/microsoft/Windows-driver-samples) | The samples behind `pipadod` and other drivers |

**Knowledge about the hardware:** [pipa-mainline/linux](https://github.com/pipa-mainline/linux),
[sm8250-mainline](https://gitlab.com/sm8250-mainline/linux), the Linux kernel,
[LineageOS](https://github.com/LineageOS/android_device_xiaomi_pipa),
[linux-msm/hexagonrpc](https://github.com/linux-msm/hexagonrpc),
[libssc](https://codeberg.org/DylanVanAssche/libssc).

**Projects we read and learned from:** [DevEslam1/woa-pipa](https://github.com/DevEslam1/woa-pipa),
[SILENT-KERNEL404/windows_oem_xiaomi_pipa](https://github.com/SILENT-KERNEL404/windows_oem_xiaomi_pipa),
[inciAli/UsbNabu](https://github.com/inciAli/UsbNabu),
[map220v/MiPad5-Drivers](https://github.com/map220v/MiPad5-Drivers),
[FerrisMind/nabu-charger](https://github.com/FerrisMind/nabu-charger),
[Minedows/NabuPen-Windows](https://github.com/Minedows/NabuPen-Windows),
[CLF184/NabuPrimeCore](https://github.com/CLF184/NabuPrimeCore),
[jungdesign/alioth-woa-drivers](https://github.com/jungdesign/alioth-woa-drivers),
[hhdy/matepad11-dby-w09-woa-drivers](https://github.com/hhdy/matepad11-dby-w09-woa-drivers),
[aTechGeekDev/renegade-apollo](https://github.com/aTechGeekDev/renegade-apollo),
[qcom-toolbox/ios-umi](https://github.com/qcom-toolbox/ios-umi),
[scx110a/xiaomi-elish-driver-pack](https://github.com/scx110a/xiaomi-elish-driver-pack),
woa-alioth by bubblegg and instantnoodle-woa by Evsio0n.

If you are missing here, or would like to be named differently, please open an issue.
