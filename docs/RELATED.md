# Related projects

Other Windows projects for the Xiaomi Pad 6 and similar Snapdragon devices, as we understood them in early December 2026.
Kept from the earlier README; the projects may have moved on. What we owe to whom is in the
[README](../README.md#thanks), licences are in [THIRD_PARTY.md](../THIRD_PARTY.md).

Status of other pipa and SM8250/SM8150 Windows projects, as far as we could check. **[claim]** = stated in the
project's own README or notes, not verified by us. **[code]** = source available, hardware result not shown.
**[shown]** = backed by logs or releases.

| Project | What it is | State (as we understand it) |
|---|---|---|
| [nishant713/woa-pipa-v2](https://github.com/nishant713/woa-pipa-v2) | Windows on pipa: drivers (touch, backlight, battery, BT/Wi-Fi power), PEP based on QualcommPEP, UEFI PCIe init, GPU bring-up notes | [claim] PEP, touch and backlight working; GPU adapter started with a patched Qualcomm KMD, blocked on the zap-shader secure-mode exit. Detailed, valuable engineering notes. Later in December its Adreno 650 driver became part of the base of ours. |
| [Project Silicium / Mu-Silicium](https://github.com/Project-Silicium/Mu-Silicium) | UEFI for Snapdragon phones and tablets, including pipa | [shown] the base of our images (a community pipa build). |
| [WOA-Project](https://github.com/WOA-Project) | Windows on ARM for Lumia and Surface Duo; Qualcomm platform packages (e.g. `windows_silicon_qcom_kona` for SM8250) and guides | [shown] general reference for Windows-on-Snapdragon bring-up. |
| [Project Aloha](https://github.com/Project-Aloha/windows_xiaomi_platforms) (nabu, Xiaomi Pad 5, SM8150) | the most complete Windows port for a Xiaomi tablet | [claim] stereo speakers, sensors and pen working; our reference for INF/ACPI layout. |
| [DevEslam1/woa-pipa](https://github.com/DevEslam1/woa-pipa) | continuation of woa-pipa-v2 with extra drivers (amplifiers, fuel gauge, Type-C, GPU helper) | [claim]/[code] new drivers without published hardware logs at the time we checked (2026-12-03). |
| [SILENT-KERNEL404/windows_oem_xiaomi_pipa](https://github.com/SILENT-KERNEL404/windows_oem_xiaomi_pipa) | packaging of the woa-pipa-v2 drivers | [code] same drivers as woa-pipa-v2. |
| [JopangJovan/windows_oem_xiaomi_umi](https://github.com/JopangJovan/windows_oem_xiaomi_umi) (Xiaomi Mi 10, SM8250) | Windows on SM8250 with ADSP/SLPI bring-up | [claim]/[code] main reference for our audio/sensor design (BSD-2-Clause-Patent). |
| [inciAli/UsbNabu](https://github.com/inciAli/UsbNabu) | Type-C / PD driver for PM8150B on nabu | [shown] releases; template for our charging plan (GPL-2.0, not copied). |
| [pipa-mainline/linux](https://github.com/pipa-mainline/linux), [sm8250-mainline](https://gitlab.com/sm8250-mainline/linux) | mainline Linux for pipa and SM8250 | [shown] our main hardware reference (device tree, rails, pins). |
| [lgs3137/windows_oem_xiaomi_elish](https://github.com/lgs3137/windows_oem_xiaomi_elish) (Xiaomi Pad 5 Pro, SM8250) | audio, sensor and GPU drivers | [code] added 2026-12-28; the origin of our audio and sensor drivers |
| [SharkyWoA](https://github.com/SharkyWoA) (SM8550) | Adreno 740 driver for Windows | [code] added 2026-12-28; the origin of our GPU driver |
