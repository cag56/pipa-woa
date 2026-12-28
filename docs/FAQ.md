# FAQ

Short answers for newcomers. Each answer links to the file that shows the fact.

## Can I install this?

No. This is code and documents, not something you can install yet: there are no ready-made drivers, no start image and no
installer. See [docs/BUILDING.md](BUILDING.md).

## Which devices does it support?

Only the Xiaomi Pad 6 (`pipa`, 8 GB RAM), and only the one unit it was developed on. See the [README](../README.md).

## Why `fastboot boot` and not flashing?

The start image is loaded into memory with `fastboot boot` and is gone at the next power-off; it is never written to the
tablet. That is a safety rule of this project, not a technical limit, because a bad driver can leave the device in a state
that is only recoverable from a computer. See [SAFETY.md](SAFETY.md#1-never-write-firmware-partitions-or-slots).

## What happens to Android?

The start image is not written to the tablet: it runs from RAM and the boot slot is not changed. The project's rules
forbid touching `persist`, the inactive slot and `userdata`. See
[SAFETY.md](SAFETY.md#1-never-write-firmware-partitions-or-slots). Windows itself does live on the tablet's storage;
installing it is outside the scope of this repository, so nothing here promises that this step leaves Android intact. See
[BUILDING.md](BUILDING.md#6-third-party-pieces-you-need-for-a-working-system).

## Where do I get the drivers?

Our drivers build from source in this repository. The Qualcomm platform and Wi-Fi drivers and the firmware (Wi-Fi/BT
board data, DSP firmware, calibration, GPU microcode) come from your own device or the sources listed in
[docs/BUILDING.md](BUILDING.md#6-third-party-pieces-you-need-for-a-working-system); the UEFI base image is a community
Mu-Silicium build you obtain from its publisher ([docs/BUILDING.md](BUILDING.md#4-uefi-modules-uefi)). None of it is in
this repository.

## What works with the GPU today?

Started by hand for one session, the GPU draws the Windows desktop, the Start menu, the touch keyboard, Explorer, Edge,
Store, Settings and Notepad, and runs x64 and x86 test programs. It is not for daily use. Direct3D 9 and Vulkan have passed only with small test
programs; Direct3D 12, OpenGL and games have not been tried on the tablet. See the [status table](STATUS.md#works) and
[what is not yet](STATUS.md#not-yet).

## Are games playable?

Not yet. Direct3D 12, OpenGL and games have not been tried on the tablet, and nobody has tried a game. See
[STATUS.md](STATUS.md#not-yet).

## Do the cameras work?

Not yet. The camera and flashlight drivers are built but not shown to work. See [STATUS.md](STATUS.md#not-yet).

## Is sleep usable?

Not for daily use. Windows sleeps and wakes up, but it does not reach a deep idle state, and sleep with Wi-Fi active has
never been tested. See [STATUS.md](STATUS.md#partly) and [ROADMAP.md](ROADMAP.md#3-sleep).

## How long does the battery last?

Not measured yet. A full charge cycle has not been measured; the longest measured charging test is 10 minutes. See
[SAFETY.md](SAFETY.md#8-battery-and-charging).

## Will it work on another Snapdragon 870 tablet?

No. It is only for the Xiaomi Pad 6 (`pipa`, 8 GB RAM) and only the one unit it was developed on; other devices with the
same chip have different power rails, pins and tables. See the [README](../README.md).

## How can I help without a tablet?

Contributions are most useful as facts, evidence and corrections rather than large features. You can report hardware facts
with sources, fix docs, or submit small code changes that include a host test that runs without the device. See
[CONTRIBUTING.md](../CONTRIBUTING.md).

## When will there be a release I can install?

There are no dates. A release that others can install needs a base image that may be distributed, signed drivers, and a
second person who follows the guide on another tablet. See [ROADMAP.md](ROADMAP.md#later).

## What can break my tablet?

A bad driver can crash Windows and damage its files, and there is no recovery console for Windows on this tablet. That is
why the project never flashes anything and, as a rule, tests one risky change per boot. See [SAFETY.md](SAFETY.md).
