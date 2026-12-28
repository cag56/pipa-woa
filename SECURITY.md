# Security and privacy policy

## Reporting a vulnerability

This project is experimental research code for one tablet and has no supported releases. If you find something that
could harm other users (for example a driver bug that can be triggered from user mode, or a script that writes
somewhere it should not), please use GitHub's private vulnerability reporting for this repository
("Security" tab, "Report a vulnerability"). If that is not available, open an issue that says only that you have a
security report, without details, and the maintainer will arrange a private channel.

## What not to post in logs, issues or pull requests

Logs from Windows, UEFI and Linux contain identifiers that are personal or can be used to attack a device. Remove or
replace them with a placeholder before posting:

- serial numbers (device, board, battery, storage, display) and IMEI;
- MAC addresses (Wi-Fi, Bluetooth, USB) and IP addresses;
- Wi-Fi network names (SSID), saved passwords, tokens, cookies, account names, e-mail addresses;
- cryptographic keys, certificates, product keys, BitLocker recovery keys, private keys and your own signing certificates;
- `BootId` values and other per-boot GUIDs, machine and user names, install paths that contain a user name;
- full registry exports and event logs (post only the lines that matter);
- contents of `persist`, calibration blobs and anything dumped from the modem, Wi-Fi or sensor partitions.

The analysers in `tools/analysers` produce reports with identifiers removed; attach those rather than raw logs.

## Never post or submit

- Qualcomm, Xiaomi or Microsoft binaries and firmware (`.sys`, `.cat`, `.mbn`, `.elf`, `.img`, UEFI images);
- anything extracted from a locked bootloader, TrustZone or the modem.

## Safety of the code itself

Nothing here is production quality. Read [docs/SAFETY.md](docs/SAFETY.md). Drivers can only be test-signed, by you, with
a certificate you made yourself. Never install a test certificate from somebody else: Windows would trust everything
signed with its key. The charging
filter changes the input current limit of a lithium battery, and the GPU driver changes clocks and power of the chip.
