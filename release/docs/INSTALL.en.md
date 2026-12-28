# pipa-woa v0.1 (DRAFT) - install from zero

> [!WARNING]
> **Draft, not available.** This text was written on 2026-12-21 for a planned version 0.1. There is no installer, no package
> and no ready-made driver to download, so the steps below cannot be followed. It is kept as a record. Versions and results
> in it are out of date: the current state is in the [project README](../../README.md).

Windows 11 ARM64 on the Xiaomi Pad 6 ("pipa", SM8250), own drivers. This is a PRIVATE DRAFT: nothing here is published or supported.
Test-signed drivers only. You use it at your own risk; read "Known risks" first.

**The package needs the UEFI image r13a and a PEP. The signed pipapep 3.0.0.35 is in the package as the opt-in component `pep` (owner decision 18.12.2026). The vendor firmware for audio is NOT in the package: you copy it from your own tablet (section 0, item 10).**

**Verified on our tablet (notes, 17-19.12.2026): UEFI r13a + pipapep 3.0.0.35 (boot 7: "music plays clean"; 3.0.0.35 has no service key in the binary, key check negative) and audio driver 1.0.7.6 (boots 8-9: speakers PASS). The BSOD 0xA0 at shutdown is gone with the main UEFI image `r13a-kep-ge80-p1` (b880763e): three clean shutdowns in a row on 19.12 (boot 10), of them two with this exact image. The package contains audio 1.0.7.6 and the signed pipapep 3.0.0.35 as the opt-in component `pep` (see STATUS.md). The microphone endpoint worked in one short test with audio 1.0.7.8 on 20.12 (that build is NOT in the package); sleep, pen charging and the GPU (driver load failed, Code 31) are NOT done.**

## Order of work (follow it top to bottom)
1. Requirements and honest limits: section 0 below.
2. **Backups** (before anything is written): section 0a.
3. **Base image and its sha256**: you bring `pipa_uefi-v1.img` (sha256 `312a1efd264bd5f1261afe6fad79fa431a1d7d4caf82362ddaec742a001b1d22`); we do not ship it and do not know its source URL. [BUILD-UEFI.en.md](BUILD-UEFI.en.md) section 2.
4. **Patcher**: build the UEFI images D2, r13a and the main image `r13a-kep-ge80-p1` (target `r13a-kep-ge80-p1`, includes the 0xA0 fix; booted on our tablet, see section 5) with `uefi/patcher/pipa_uefi_patch.py` ([BUILD-UEFI.en.md](BUILD-UEFI.en.md), section 0b: what was and was not tested). Use `r13a-kep-ge80-p1` for daily use; r13a stays as the fallback. The ps2/`kep-ge80-p1` variants (ProfileSelect) are EXPERIMENTAL.
5. **Windows on the tablet**: [INSTALL-WINDOWS.en.md](INSTALL-WINDOWS.en.md) (documented with gaps; partitioning is not documented).
6. **First boot** of Windows on image D2 (`fastboot boot`, never flash): section 2 step 1.
7. **Drivers**: `install.cmd` (sections 1-2).
8. Reboot to r13a (`fastboot boot`), **first check**: section 3.
9. **Rollback**: section 4 (and INSTALL-WINDOWS section 9).
10. **Known issues** and what is not done: section 5.

Facts below come from our own notes (not in this repository); anything not seen on the tablet is marked as unverified.

## 0a. Backups (do them first)
- Unlocking the bootloader wipes the tablet (see 0, item 1). Copy off everything you want to keep before you start.
- Before any partition work: full backups of the partition table and of `persist`, `modemst1`, `modemst2`, `fsg`, `fsc`, `devinfo` (INSTALL-WINDOWS section 0; how to read them is not described here). We never write these partitions.
- Keep a copy of the base image and of every UEFI image you build, each with its sha256 (`sha256sum`), and **keep D2 and r13a at hand**: they are the rollback (`fastboot boot` only).
- Rule 13 of INSTALL-WINDOWS section 1: verify the full sha256 of the UEFI image before every `fastboot boot`.
- The installer itself backs up the registry keys it touches to `C:\pipa-release\backup-<time>` and records every change in `C:\pipa-release\state.json` (section 2).

## 0. What you need (read this first, honestly)
**What this package is not.** It is not a "download and click" installer for a stock tablet. It installs 4 drivers on a tablet that ALREADY runs Windows 11 ARM64 on our UEFI image with our PEP. Three required things are NOT supplied here and v0.1 gives no way to obtain them from us: the UEFI images, the PEP, and the Windows-on-the-tablet setup. (The UEFI build and the Windows setup are now described privately, with gaps: [BUILD-UEFI.en.md](BUILD-UEFI.en.md), [INSTALL-WINDOWS.en.md](INSTALL-WINDOWS.en.md). Still not supplied: the base image, the PEP.) Without them the installer stops at its first gate (this is by design and harmless). If you do not already have them, v0.1 cannot get you a working tablet; do not expect support.

Terms: **UEFI image** = the small boot image we load into RAM with fastboot; it runs instead of Android and tells Windows what hardware exists (ACPI nodes `PIPA000x`). **PEP** = Platform Extension Plugin, `pipapep`, the driver that powers/clocks the SoC blocks for Windows (device `ACPI\PIPA0002`). **ADSP** = the Qualcomm audio DSP. **FV** = battery float (full-charge) voltage. **Test signing** = a Windows mode that accepts drivers signed with a non-Microsoft (test) certificate.

Requirements, in the order you need them:
1. Xiaomi Pad 6 with an **unlocked bootloader**. Out of scope: use Xiaomi's official unlock procedure (Xiaomi account, a waiting period and the official unlock tool); it wipes the tablet and cannot be undone by this package.
2. A PC with `fastboot` (Google platform-tools) and the USB driver for it. Tablet into fastboot mode: power off, hold Power + Volume Down; `fastboot devices` must list it. We only ever run **`fastboot boot <uefi-image>`** (RAM boot, nothing is written). **Never `fastboot flash`, never change the active slot, slot B stays untouched.**
3. A pipa UEFI image: `D2` = without the audio node, `r13a` = with audio node `PIPA0008`. **NOT in this package and not published (they contain vendor blobs). Documented privately: see [BUILD-UEFI.en.md](BUILD-UEFI.en.md) (how to build r13a yourself from a base image with our patcher; the base image itself and its source are not supplied, upstream commit "to be confirmed").** The installer needs the PEP node `ACPI\PIPA0002`, which only such an image provides; an arbitrary UEFI will not do.
4. Windows 11 ARM64 installed on the tablet and booting from our UEFI image. **Documented privately, with gaps: see [INSTALL-WINDOWS.en.md](INSTALL-WINDOWS.en.md)** (what we did on our tablet; repartitioning the UFS is deliberately NOT documented: do not improvise). Never format what Windows offers to format (Android/Fedora partitions).
5. A way to type and click before the touch driver exists (a fresh install has no working touch). v0.1 does not describe one; USB OTG is not part of v0.1. Plan this before you start, or the first install is blind.
6. A way to get the folder onto the tablet (e.g. writing it to the Windows partition from another OS, or a USB stick if you have a working USB path). The Wi-Fi driver is not in v0.1, so do not count on the network.
7. `pipapep` (the PEP). **It is in the package as component `pep` (signed 3.0.0.35, key-free, booted at boot 7: clean music; source in `drivers/pipapep`).** The older 3.0.0.30 had an ADSP service key compiled in and is never shipped. It is a boot-start power driver, so it is NOT in the defaults: install it first with `install.cmd -Components pep` (own Y/N, shows the installed version, refuses a downgrade), then REBOOT, then install the rest in a second run. Without a PEP the audio installer stops at the pipapep Parameters key. See STATUS.md.
8. qcwlan Wi-Fi service: if it exists, `Start` must be 4 (disabled), else the installer stops (Wi-Fi is armed later by separate scripts, not in v0.1). Check: `reg query HKLM\SYSTEM\CurrentControlSet\Services\qcwlan /v Start`. If the key does not exist, nothing to do. To set it: `reg add HKLM\SYSTEM\CurrentControlSet\Services\qcwlan /v Start /t REG_DWORD /d 4 /f`.
9. Test signing ON. Elevated Command Prompt (Start, type `cmd`, right-click, Run as administrator): `bcdedit /set testsigning on`, then `shutdown /r /t 0`. If bcdedit refuses, Secure Boot is on in the UEFI; our images are used without it. Check: `bcdedit /enum {current}` shows `testsigning  Yes`. The installer only checks this and never switches it on. Windows shows a "Test Mode" watermark; that is expected.

10. **Vendor firmware (audio)**: `adsp.mdt`, `adsp.b00`..`b18` and `aw88230_2113_pipa.bin` are Qualcomm/Xiaomi files and are NOT in this package. Copy them from YOUR OWN tablet into `firmware\pipa-audio\` and append their lines to `MANIFEST.sha256` (`sha256sum firmware/pipa-audio/adsp.* firmware/pipa-audio/aw88230_2113_pipa.bin >> MANIFEST.sha256`; the manifest is plain `sha256sum -c` format) BEFORE you run the installer. Never hand a package that contains them to anyone.

## 1. Check the package
The folder you got is `release-v01` (flat: the docs `INSTALL.*.md`, `STATUS.md`, `SOURCES.md` lie next to `install.cmd`; in the git repo they are under `docs\`). `MANIFEST.sha256` lists every file with its sha256 (check on Linux/Git Bash: `sha256sum -c MANIFEST.sha256`; sources in `MANIFEST.sources.txt`); `install.cmd` re-checks all of them and every
`.sys`/`.cat` signature (Authenticode, signer thumbprint `2CE3B264BE1B10B11EE6CA7415A9D865F2F1B00E`) before it writes anything.

## 2. Install (on image D2, then reboot to r13a for audio)
1. Boot the tablet into Windows on image **D2** (`fastboot boot D2.img`). On D2 the audio node is absent, so the audio driver only goes into the driver store and nothing touches the hardware.
2. Copy `release-v01` to the tablet (for example `C:\pipa-release-src\`).
3. Elevated command prompt (as in 0.9), `cd /d C:\pipa-release-src`, then (`install.cmd` starts PowerShell with `-ExecutionPolicy Bypass` itself; if you run `install.ps1` directly you must pass that yourself):
   - `install.cmd -DryRun`   (gates and the plan only, writes nothing)
   - `install.cmd`   (shows the plan, asks `Write these changes now [Y/N]`, answer exactly `Y`)
   - default components: `brightness`, `touch-pen`, `audio`. Only some: `install.cmd -Components touch-pen,brightness`.
   - `pep` is NOT in the defaults either: run `install.cmd -DryRun -Components pep`, then `install.cmd -Components pep`, answer its own Y/N, **reboot** (a PEP cannot be removed while Windows runs; rollback in section 4), then run `install.cmd` again for the drivers. It writes the risky switches (RpmhMode EpssMode TsCapMode AdspMode SleepM0 SlpStats SlpQuiet BcmMode BcmWriteOk) = 0 and records the previous values in `state.json`; `PepMode` is not touched.
   - `charging` is NOT in the defaults. Only with an explicit `-Components charging`, and it asks its own Y/N (raises the PMIC input limit to 2000 mA, FV unchanged, 9 V is NO-GO).
4. What `install.cmd` does, in order: imports the two PUBLIC test certificates, re-checks all signatures strictly, then per component `pnputil /add-driver /install`
   (pep first, then brightness, touch-pen, charging, audio last). Audio also copies the firmware and two flag files to `C:\Windows\System32\drivers\pipa-audio`,
   **deletes `flag_adsponly` if present** (it means "ADSP only, no TDM/amps", i.e. no sound; it is not shipped), keeps `flag_norails`, sets pipapep `AdspMode=0` and `RpmhMode=0` (previous values, or their absence, are recorded), and removes old `pipadsp` packages (exported first, restorable). Only files listed in `MANIFEST.sha256` are copied. `state.json` is appended on every run, never overwritten. Backups of the touched registry keys: `C:\pipa-release\backup-<time>`; log: `C:\pipa-release\logs\`; record: `C:\pipa-release\state.json`.
5. Shut down with `shutdown /s /t 0`. Hold Power + Volume Down to get into fastboot, then on the PC `fastboot boot r13a.img` for audio. (Tablet without the PEP or on another image: the installer stops with `STOP:` and a reason; nothing was written. The log is in `C:\pipa-release\logs\`.)

## 3. First check
- `C:\pipa-release\state.json` lists the installed components; the newest file in `C:\pipa-release\logs\` ends with `DONE.` and has no `STOP:` or `WARNING`.
- `pnputil /enum-drivers` lists `pipabl.inf`, `pipaprobe.inf`, `pipa-audio.inf` (and `pipachg.inf` if you chose it).
- Device Manager: no yellow marks on the pipa devices. Touch works; brightness slider works.
- Audio (on r13a): play a tone at low volume first; raise slowly. Expected with the `TdmClkAttr=4` fix: clean on all levels, both channels (1.0.7.6 on the tablet: speakers PASS at boots 8-9).
- If something is wrong, go to Rollback.

## 4. Rollback
- PEP: `uninstall.cmd -Components pep` only DISABLES it (`Services\pipapep\Parameters\Enable=0`, effective after a reboot); the package stays in the store. If Windows does not start: boot image D2 or follow the offline hive procedure in `drivers/pipapep/README.md` ("Rollback"; set `Enable` to 0, then `Start` to 4).
- Soft: `uninstall.cmd` (reads `C:\pipa-release\state.json`; asks Y/N; `pnputil /delete-driver ... /uninstall`; removes the firmware files it wrote and restores backed-up ones; restores pipapep `AdspMode/RpmhMode` (deletes them if they were absent), pipadsp packages and Start). **Charging is only disabled** (`Services\pipachg\Parameters\UserOff=1`), never deleted: do not pnputil-delete pipachg while `UpperFilters` still names it. Full removal is a manual, reviewed step.
- If `flag_adsponly` existed before the install, uninstall restores it, which disables sound again. That is an honest rollback to the prior state. Warning: removing `touch-pen` removes the only touch driver; keep a keyboard or an SSH path if you do this.
- Audio only, fastest: create an empty file `flag_noaudio` in `C:\Windows\System32\drivers\pipa-audio` (the driver then stays off) or boot image **D2** (no audio node).
- Crash after install: `fastboot boot D2.img`, run `uninstall.cmd` as administrator, optionally `-Components <name>` for the suspect component (bisect: half of the components at a time). Without `-Components` it removes everything recorded except charging.
- If even D2 does not reach the desktop: the package has no rescue tool. Untested ideas, no promise: Windows Recovery / Safe Mode, then `pnputil /enum-drivers` and `/delete-driver` for the oem inf of the driver you added (names in `state.json`). Your Android/Fedora partitions are never touched by this package; the tablet can be returned to Android only with Xiaomi tooling, not described here.
- The test certificates stay in the stores after uninstall. Remove them yourself if you no longer need them:
  `certutil -delstore Root 33629a0d3bf03c9c8af0afa848a3cd0fabf7a7e6` and `certutil -delstore TrustedPublisher 2ce3b264be1b10b11ee6ca7415a9d865f2f1b00e`, then `bcdedit /set testsigning off`.
- There is no flash-based rollback because nothing is ever flashed.

## 5. Known risks
- Test signing lowers Windows driver security; the test certificates (public part only, no private key in this package) make this machine trust whatever is signed with that key. Remove them when done.
- `charging` (pipachg) raises the battery input current limit to 2000 mA through a PMIC filter (IclMa; FV unchanged, 9 V is NO-GO). It is opt-in only.
- `audio` starts the ADSP from Windows. A wrong UEFI image (anything but r13a for audio), wrong firmware or a half install can reset the SoC; keep D2 at hand.
- Firmware files in `firmware\pipa-audio` are the device's own Qualcomm/Xiaomi blobs. They are not ours and are not to be redistributed.
- Never run `fastboot flash`, `set_active`, `dd`, `parted` or format the partitions Windows asks about (Android/Fedora ones).
- Windows shut down only with `shutdown /s /t 0`.
- Never hand the local package to anyone: it contains vendor firmware blobs.
- Sensors, pen charging, microphone, sleep, GPU, camera/torch are NOT in v0.1.

### Known issues (from our notes; "unverified" = not confirmed on the tablet)
- **BSOD 0xA0 at shutdown** happened on our tablet with r13a. With the image `r13a-kep-ge80-p1` (b880763e) it did not happen: clean shutdown three times on 19.12 (boot 10, log 21:10, 21:31, 21:55); and after five starts on 20.12; eight clean shutdowns confirmed by the owner in total. Still a small sample, not a proof for every case. The *quiet* variant (no debug text, 480bc9a8) has been started once so far, cleanly (three clean starts are required) and is NOT part of v0.1. Still use `shutdown /s /t 0`. The image works by an in-RAM patch of the boot manager (`fastboot boot` only).
- **Microphone**: **proven on the tablet, one short test only.** With pipa-audio **1.0.7.8** (start 6, 20.12.2026) the Windows capture endpoint appeared and the owner heard a normal, audible 10 s recording in Voice Recorder. NOT tested: long recording, repeat open/close, music + recording together, sleep. It is **off by default** (`MicEnable` absent/0; arming needs the owner's explicit step). **The package still contains 1.0.7.6, which has no endpoint**; whether 1.0.7.8 goes into v0.1 is an open owner decision (plans/release-v01-20261221.md).
- **Sleep / deep idle**: not done and not measured on this package. pipapep 3.0.0.35 has no standby (next boot may run a safe "AutoKill" recovery). In older tests with another build, deep-idle residency varied widely (0-71 % across 25 sleeps; one 73 min sleep at 70 %), and the "loop" reading of that figure is unproven. Do not rely on sleep or close the cover.
- **Auto-rotate does not work**: Windows sees the built-in display as "other" (Basic Display driver, no GPU driver); manual orientation works (cause analysed, unconfirmed).
- **Touch keyboard** appeared in desktop mode only after an extra registry tweak (`TouchKeyboardTapInvoke=2`, boot 8), because a keyboard-like HID device counts as a physical keyboard. The tweak is not in this package.
- **Wi-Fi**: on our tablet it came up by itself at boot 10 (19.12, `radio-auto`/`netpriv` scripts, SSH worked). The **source scripts** are now in `release/wifi/` (see its README); they contain NO Wi-Fi driver, firmware or board data, and **nothing works until you supply those yourself** (the Qualcomm `qcwlan` driver and its data from your own tablet, our helper scripts `common.cmd`/`smmu-run.cmd`/`netpriv.ps1` that are not in this draft, a UEFI image with the PCIe route). The installer does not install them. Safety: `qcwlan` stays Start=4 on disk; after a crash the task writes `DISABLED` and keeps Wi-Fi off; boot D2, run `s9\off.cmd`, then `rearm REARM` and `wifi-arm`. **Known gap:** a crash in the few seconds of Start=3 can leave Start=3 on disk (simulator, laptop); the fix is not tested on a tablet and is not included. **Bluetooth**: radio was Off at the last check (19.12); an older test (05.12) passed A2DP/HFP; not packaged, not re-measured.
- **Pen charging**: not working (20.12: with the test driver pipanu 1.0.0.5 the charger chip's firmware started for the first time, version 0x11, CRC 0x66; no charging was attempted, and that driver is not in this package). The charger chip answered on I2C at boot 10 but the transmit stage failed (firmware version read 0, 19.12); pen writing and pressure were confirmed on 16.12 (owner, visual) but the check of 19.12 only gave a WARN for the pen, so treat even that as not re-confirmed.
- **Battery percentage**: Windows and Linux readings on our tablet differ by about 14 % (owner report 18.12); calibration is not done, treat the percentage as approximate.
- **GPU**: not usable (software display only). On the tablet (20.12, start 7): install and the read-only probe passed, but loading the GPU driver FAILED with Code 31 (status 0xC00000BB in AddDevice; the display stack refused the device before our driver's AddDevice ran). The tablet stayed in a safe state, screen and touch normal. Camera, torch, USB OTG: not working / not in v0.1.
- **DDR speed-up (pipapep 3.0.0.40)**: seen working in ONE start only (20.12, boot B: memory write about 1.6x, copy 1.16x, read within noise; screen, touch, sound OK). It needs a fresh owner confirmation in every start and never survives a reboot. It is NOT a feature of v0.1 and is not enabled by the installer.
