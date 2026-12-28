<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/assets/hero-dark.svg">
  <img alt="pipa-woa: Windows 11 on the Xiaomi Pad 6" src="docs/assets/hero-light.svg" width="100%">
</picture>

[Українською](docs/uk/README.md)

An Android tablet that boots Windows 11 for ARM, with drivers written and adapted for it one part at a time: pen, sound,
Wi-Fi, charging, sensors, and since December a GPU that draws the desktop.

`pipa` is the tablet's code name (Snapdragon 870, Adreno 650). It is also a lute with four strings.

**[What works](#what-works)** · **[The GPU](#the-gpu)** · **[Journey](docs/JOURNEY.md)** · **[Roadmap](docs/ROADMAP.md)** ·
**[Build](#build)** · **[Risks](#risks)** · **[Thanks](#thanks)**

> [!IMPORTANT]
> This is code and documents, not something you can install yet. There are no ready-made drivers and no start image.
> Everything was tested on one tablet.

## What works

| | Part | In Windows today |
|:-:|---|---|
| ✅ | **Pen** | Pressure and buttons |
| ✅ | **Speakers** | All four, clean up to 100 % |
| ✅ | **Touch** | Multi-touch and the touch keyboard |
| ✅ | **Wi-Fi** | Client and mobile hotspot |
| ✅ | **Bluetooth** | Headphones, together with Wi-Fi |
| ✅ | **Charging** | About 14 W in, 9.8 W measured into the battery |
| ✅ | **Sensors** | Motion and light |
| ✅ | **USB-C host** | Hub, keyboard, phone tethering |
| ✅ | **Processor** | Full speed on all cores, with a temperature limit |
| 🟡 | **GPU** | Desktop, Edge, Explorer, Store. Started by hand for one session |
| 🟡 | **Rotation, brightness slider** | Only while the GPU driver runs |
| 🟡 | **Microphone** | One good short recording. Off by default |
| 🟡 | **Pen charging** | The charger chip answers. Charging itself is not tested in Windows |
| 🟡 | **Sleep** | Sleeps and wakes, but does not reach deep idle |
| ⬜ | **Video decoding in hardware** | First read-only probe done |
| ⬜ | **Cameras, 9 V charging, external display** | Not yet |

✅ works · 🟡 partly · ⬜ not yet. Last checked on 2026-12-28.
**[The full table, with the date and the evidence for each line](docs/STATUS.md)**

## The GPU

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/assets/gpu-runs-dark.svg">
  <img alt="Longest run on the GPU: about 1 minute on 22 December, 15 on 23 December, 30 on 25 December, 73 on 28 December 2026" src="docs/assets/gpu-runs-light.svg" width="100%">
</picture>

On 28 December 2026 the Adreno 650 drew the Windows desktop, the Start menu, Explorer and Edge for 73 minutes: 20,501
frames, no hang, up to 670 MHz. That evening a newer build ran 32-bit, Vulkan and Direct3D 9 test programs as well, and
for its last minutes every program was allowed on the GPU.

It is not a daily driver yet. It has to be started by hand; recovery after a hang has never run on the tablet, and nobody
has tried a game. [Read the report](docs/boot-reports/gpu.md) or [see the patches](gpu/).

## How it starts

```mermaid
flowchart LR
    A["Computer<br/>fastboot boot"] --> B["Our UEFI modules<br/>Wi-Fi link, clock"]
    B --> C["ACPI tables"]
    C --> D["Our drivers<br/>power, touch, sound"]
    D --> E["Windows desktop"]
    G["GPU driver<br/>by hand"] -.-> E
```

Nothing is flashed. The start image lives in memory and is gone at the next power-off.

Some of the harder parts, each with a write-up:

- **[Wi-Fi under the hypervisor](docs/findings/smmu-under-qhee.md).** Windows cannot program the part of the chip that
  routes the Wi-Fi card's memory access, so our UEFI module does it first, in a form the hypervisor accepts.
- **[A table full of noise](docs/findings/bdf-sid-table.md).** One PCIe table holds random data after every cold boot.
  Our UEFI module writes the right values at every start, before the Wi-Fi driver runs.
- **[A power plug-in of our own](docs/findings/pep.md).** Clocks, processor speed and a temperature limit for Windows.
- **[The crackling speaker](docs/boot-reports/sound.md).** One clock attribute was 1 and had to be 4.

[Architecture, glossary and repository layout](docs/ARCHITECTURE.md)

## Build

[docs/BUILDING.md](docs/BUILDING.md) has the steps for the drivers, the UEFI modules and the GPU driver. The GPU part
fetches a public base and applies our patches. The result alone does not give you a working Windows tablet: you would
also need a UEFI base image, Qualcomm's platform and Wi-Fi drivers, and the firmware from your own tablet.

## Risks

- Use `fastboot boot` only. Never flash an image, change the boot slot or write to other partitions.
- A faulty driver can crash Windows and damage its files. There is no recovery console on this tablet.
- The charging driver changes the current that flows into the lithium battery. A mistake there can damage the battery or
  worse. The limits are in [docs/SAFETY.md](docs/SAFETY.md#8-battery-and-charging).
- The GPU driver switches the chip's clocks and power. It has stopped the screen several times during the tests.
- You act at your own risk.

## FAQ

<details>
<summary><b>Can I install this?</b></summary>

Not yet. There are no ready-made drivers, no start image and no installer.
</details>

<details>
<summary><b>Which devices does it support?</b></summary>

Only the Xiaomi Pad 6 (`pipa`, 8 GB RAM), and only the one unit it was developed on. Other devices with the same chip have
different power rails, pins and tables.
</details>

<details>
<summary><b>Why does it need a computer at every start?</b></summary>

The start image is loaded into memory with `fastboot boot` and is never written to the tablet. That is a safety rule of
this project, not a technical limit.
</details>

<details>
<summary><b>Where are the Qualcomm drivers and the firmware?</b></summary>

Not here, on purpose. This repository contains no Qualcomm, Xiaomi or Microsoft binaries.
[docs/BUILDING.md](docs/BUILDING.md) says where each piece comes from.
</details>

<details>
<summary><b>When is the next version?</b></summary>

There are no dates. The [roadmap](docs/ROADMAP.md) shows the order of the work.
</details>

## Thanks

Sound, sensors and the GPU build on work that others published:
[nishant713](https://github.com/nishant713/woa-pipa-v2),
[lgs3137](https://github.com/lgs3137/windows_oem_xiaomi_elish),
[SharkyWoA](https://github.com/SharkyWoA),
[JopangJovan](https://github.com/JopangJovan/windows_oem_xiaomi_umi),
[sjkxciuciu](https://github.com/sjkxciuciu/WOA-AT-ELISH),
[Mesa](https://www.mesa3d.org/) and [DXVK](https://github.com/doitsujin/dxvk).
Windows would not start at all without [Project Silicium](https://github.com/Project-Silicium/Mu-Silicium),
[RandomUx69](https://github.com/RandomUx69/Port-Windows-11-Xiaomi-Pad-6) and
[WOA-Project](https://github.com/WOA-Project).

**[Everyone we owe something to, and for what](docs/THANKS.md)**

## Licence

Our own code is [MIT](LICENSE), sound and sensors are BSD-2-Clause-Patent, the GPU part is AGPL-3.0-or-later, and the
documents are CC BY 4.0. [THIRD_PARTY.md](THIRD_PARTY.md) lists every folder with its origin.

Xiaomi, Snapdragon, Qualcomm and Windows are trademarks of their owners. This project is not affiliated with any of them.
