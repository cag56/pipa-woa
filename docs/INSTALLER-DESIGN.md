Design only. Nothing here can be installed today.

# Installer design

This page describes what a future installer would look like. It is a design document, not a plan with dates, and it makes
no promise that such an installer will exist.

## What a future installer would do

- Guide the user through building the drivers and the GPU driver, following [docs/BUILDING.md](BUILDING.md).
- Boot the start image into memory, so that it lives in RAM and is gone at the next power-off, as required by
  [docs/SAFETY.md](SAFETY.md#1-never-write-firmware-partitions-or-slots).
- Move files to the Windows partition only through the staged process: a dry run, a review by a second person, then an
  apply that checks the partition, makes a backup, copies and compares every SHA-256
  ([docs/SAFETY.md](SAFETY.md#3-staging-process-for-anything-written-to-the-windows-disk)).
- Have the user create their own test certificate and install only that one
  ([docs/SAFETY.md](SAFETY.md#6-test-signing)).
- Check that every third-party piece is present before copying anything
  ([docs/BUILDING.md](BUILDING.md#6-third-party-pieces-you-need-for-a-working-system)).

## What it must never do

- Never flash, erase, change the boot slot or write the partition table; the start image runs from RAM only
  ([docs/SAFETY.md](SAFETY.md#1-never-write-firmware-partitions-or-slots)).
- Never touch `persist`, `userdata` or the inactive slot
  ([docs/SAFETY.md](SAFETY.md#1-never-write-firmware-partitions-or-slots)).
- Never install or ship a test certificate from another person or project ([docs/SAFETY.md](SAFETY.md#6-test-signing)).
- Never enable 9 V charging ([docs/SAFETY.md](SAFETY.md#8-battery-and-charging)).
- Never start the GPU driver and a new low-level driver for the first time in the same session
  ([docs/SAFETY.md](SAFETY.md#9-the-gpu-driver)).

## Which parts the user has to get themselves, and why

- Windows 11 ARM64 from Microsoft; deploying it is outside the scope of this repository
  ([docs/BUILDING.md](BUILDING.md#6-third-party-pieces-you-need-for-a-working-system)).
- The Qualcomm SM8250 platform drivers and the Wi-Fi driver, which are not redistributed here
  ([docs/BUILDING.md](BUILDING.md#6-third-party-pieces-you-need-for-a-working-system)).
- The UEFI base image, a community Mu-Silicium build that is not distributed here ([docs/BUILDING.md](BUILDING.md)).
- Firmware, board data and calibration from the user's own tablet, which are never committed
  ([docs/BUILDING.md](BUILDING.md#6-third-party-pieces-you-need-for-a-working-system)).
- A test certificate the user creates, because a test certificate makes Windows trust every driver signed with its key
  ([docs/SAFETY.md](SAFETY.md#6-test-signing)).

These pieces are not ours to give or are tied to one device. The repository is source and documents only, with no ready
`.sys`, `.dll`, `.cat`, installers, certificates or signing keys ([THIRD_PARTY.md](../THIRD_PARTY.md#not-in-this-repository)).

## What is missing today

- There are no ready-made drivers, no start image and no installer ([docs/BUILDING.md](BUILDING.md)).
- A release that others can install would need a base image that may be distributed, signed drivers, and a second person
  who follows the guide on another tablet; none of that exists yet ([docs/ROADMAP.md](ROADMAP.md#later)).
- Recovery after a GPU hang has been written but never run on the tablet, and the GPU driver still starts by hand for one
  session ([docs/ROADMAP.md](ROADMAP.md#1-the-gpu-for-daily-use)).

## How the way back would look

- Because nothing is flashed and the boot slot never changes, the next power cycle removes the start image from memory
  ([docs/SAFETY.md](SAFETY.md#1-never-write-firmware-partitions-or-slots)). This does not cover installing Windows on the
  tablet, which is outside the scope of this repository ([docs/BUILDING.md](BUILDING.md#6-third-party-pieces-you-need-for-a-working-system)).
- A known-good image is kept as the fallback; after a crash or unexpected behaviour the next boot uses it
  ([docs/SAFETY.md](SAFETY.md#1-never-write-firmware-partitions-or-slots)).
- Files reach the Windows disk through a staged apply that makes a backup and compares every SHA-256 after the copy
  ([docs/SAFETY.md](SAFETY.md#3-staging-process-for-anything-written-to-the-windows-disk)). The backup can restore replaced
  files; it does not undo damage that a bad driver causes after Windows starts.
- After a GPU hang, the only sure way out is a complete power-off ([docs/SAFETY.md](SAFETY.md#9-the-gpu-driver)).

## Open questions for the maintainer

- Which base image may be distributed, and under which terms, so that a release is not tied to a single tablet?
  ([docs/ROADMAP.md](ROADMAP.md#later))
- How should drivers be signed for other people without handing out a test certificate whose key then has to be trusted?
  ([docs/SAFETY.md](SAFETY.md#6-test-signing))
- How is the guide verified on a second tablet, when the project is research on a single device?
  ([../CONTRIBUTING.md](../CONTRIBUTING.md))
- Should the installer enforce the second-reviewer step of the staging process, or leave it to the user?
  ([docs/SAFETY.md](SAFETY.md#3-staging-process-for-anything-written-to-the-windows-disk))
