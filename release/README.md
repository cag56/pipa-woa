# pipa-woa release v0.1 (DRAFT, private)

> [!WARNING]
> **Draft, not available.** This text was written on 2026-12-21 for a planned version 0.1. There is no installer, no package
> and no ready-made driver to download, so the steps below cannot be followed. It is kept as a record. Versions and results
> in it are out of date: the current state is in the [project README](../README.md).

**Vendor firmware.** The audio driver needs Qualcomm/Xiaomi firmware (`adsp.*`, `aw88230_*`). It belongs to the device owner and is NOT in this repository and NOT in the default package: the user must copy it from their own tablet into `firmware\pipa-audio\` and append its sha256 lines to `MANIFEST.sha256` before installing (`firmware\README-FIRMWARE.txt` in the package). The private local build made with `build-package.ps1 -IncludeVendorFirmware` contains those blobs and must NEVER be handed to anyone. This repo holds only scripts, docs and the manifest.

`MANIFEST.sha256` is in plain `sha256sum -c` format (check on Linux/Git Bash from the package folder: `sha256sum -c MANIFEST.sha256`); where each file came from is in `MANIFEST.sources.txt`.

The package needs the UEFI image r13a (built with `uefi/patcher`, see BUILD-UEFI) and a PEP: the signed pipapep 3.0.0.35 is in the package as the opt-in component `pep` (owner decision 18.12.2026; source in `drivers/pipapep`). See INSTALL.en.md / INSTALL.uk.md, STATUS.md, SOURCES.md (in the git repo under docs\, in the package next to this file). Not supplied: the UEFI images (you build them from your own base image), the vendor firmware, the Windows-on-the-tablet setup; without them the installer stops at its gates.

