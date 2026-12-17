# pipa-woa v0.1 (DRAFT) - install from zero

Windows 11 ARM64 on the Xiaomi Pad 6 ("pipa", SM8250), own drivers. This is a PRIVATE DRAFT: nothing here is published or supported.
Test-signed drivers only. You use it at your own risk; read "Known risks" first.

**The package alone does not work: it needs the UEFI image r13a and our PEP (pipapep with its Parameters key). Audio is verified only with pipapep 3.0.0.30 + r13a; 3.0.0.27 and 3.0.0.35 are untested.**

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
7. `pipapep` (the PEP) installed. **It is NOT in this package and we cannot supply it.** Audio was verified only with pipapep 3.0.0.30 (it has an ADSP service key compiled in and must not be shipped); 3.0.0.27 and 3.0.0.35 are untested. Without a PEP the installer stops at `ACPI\PIPA0002` / the pipapep Parameters key. See STATUS.md. **Consequence: for someone who does not already have our PEP, v0.1 cannot produce working audio.**
8. qcwlan Wi-Fi service: if it exists, `Start` must be 4 (disabled), else the installer stops (Wi-Fi is armed later by separate scripts, not in v0.1). Check: `reg query HKLM\SYSTEM\CurrentControlSet\Services\qcwlan /v Start`. If the key does not exist, nothing to do. To set it: `reg add HKLM\SYSTEM\CurrentControlSet\Services\qcwlan /v Start /t REG_DWORD /d 4 /f`.
9. Test signing ON. Elevated Command Prompt (Start, type `cmd`, right-click, Run as administrator): `bcdedit /set testsigning on`, then `shutdown /r /t 0`. If bcdedit refuses, Secure Boot is on in the UEFI; our images are used without it. Check: `bcdedit /enum {current}` shows `testsigning  Yes`. The installer only checks this and never switches it on. Windows shows a "Test Mode" watermark; that is expected.

## 1. Check the package
The folder you got is `release-v01` (flat: the docs `INSTALL.*.md`, `STATUS.md`, `SOURCES.md` lie next to `install.cmd`; in the git repo they are under `docs\`). `MANIFEST.sha256` lists every binary with its sha256; `install.cmd` re-checks all of them and every
`.sys`/`.cat` signature (Authenticode, signer thumbprint `2CE3B264BE1B10B11EE6CA7415A9D865F2F1B00E`) before it writes anything.

## 2. Install (on image D2, then reboot to r13a for audio)
1. Boot the tablet into Windows on image **D2** (`fastboot boot D2.img`). On D2 the audio node is absent, so the audio driver only goes into the driver store and nothing touches the hardware.
2. Copy `release-v01` to the tablet (for example `C:\pipa-release-src\`).
3. Elevated command prompt (as in 0.9), `cd /d C:\pipa-release-src`, then (`install.cmd` starts PowerShell with `-ExecutionPolicy Bypass` itself; if you run `install.ps1` directly you must pass that yourself):
   - `install.cmd -DryRun`   (gates and the plan only, writes nothing)
   - `install.cmd`   (shows the plan, asks `Write these changes now [Y/N]`, answer exactly `Y`)
   - default components: `brightness`, `touch-pen`, `audio`. Only some: `install.cmd -Components touch-pen,brightness`.
   - `charging` is NOT in the defaults. Only with an explicit `-Components charging`, and it asks its own Y/N (raises the PMIC input limit to 2000 mA, FV unchanged, 9 V is NO-GO).
4. What `install.cmd` does, in order: imports the two PUBLIC test certificates, re-checks all signatures strictly, then per component `pnputil /add-driver /install`
   (brightness, touch-pen, charging, audio last). Audio also copies the firmware and two flag files to `C:\Windows\System32\drivers\pipa-audio`,
   **deletes `flag_adsponly` if present** (it means "ADSP only, no TDM/amps", i.e. no sound; it is not shipped), keeps `flag_norails`, sets pipapep `AdspMode=0` and `RpmhMode=0` (previous values, or their absence, are recorded), and removes old `pipadsp` packages (exported first, restorable). Only files listed in `MANIFEST.sha256` are copied. `state.json` is appended on every run, never overwritten. Backups of the touched registry keys: `C:\pipa-release\backup-<time>`; log: `C:\pipa-release\logs\`; record: `C:\pipa-release\state.json`.
5. Shut down with `shutdown /s /t 0`. Hold Power + Volume Down to get into fastboot, then on the PC `fastboot boot r13a.img` for audio. (Tablet without the PEP or on another image: the installer stops with `STOP:` and a reason; nothing was written. The log is in `C:\pipa-release\logs\`.)

## 3. First check
- `C:\pipa-release\state.json` lists the installed components; the newest file in `C:\pipa-release\logs\` ends with `DONE.` and has no `STOP:` or `WARNING`.
- `pnputil /enum-drivers` lists `pipabl.inf`, `pipaprobe.inf`, `pipa-audio.inf` (and `pipachg.inf` if you chose it).
- Device Manager: no yellow marks on the pipa devices. Touch works; brightness slider works.
- Audio (on r13a): play a tone at low volume first; raise slowly. Expected after the 1.0.6.6 fix (`TdmClkAttr=4`): clean on all levels, both channels.
- If something is wrong, go to Rollback.

## 4. Rollback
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
