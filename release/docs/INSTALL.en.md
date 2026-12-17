# pipa-woa v0.1 (DRAFT) - install from zero

Windows 11 ARM64 on the Xiaomi Pad 6 ("pipa", SM8250), own drivers. This is a PRIVATE DRAFT: nothing here is published or supported.
Test-signed drivers only. You use it at your own risk; read "Known risks" first.

**The package alone does not work: it needs the UEFI image r13a and our PEP (pipapep with its Parameters key). Audio is verified only with pipapep 3.0.0.30 + r13a; 3.0.0.27 and 3.0.0.35 are untested.**

## 0. What you need
- Xiaomi Pad 6 with an **unlocked bootloader** (unlocking is out of scope; it wipes the tablet).
- A PC with `fastboot`. We only ever run **`fastboot boot <uefi-image>`** (RAM boot). **Never `fastboot flash`, never change the active slot, slot B stays untouched.**
- A pipa UEFI image that exposes the pipa ACPI nodes (our images: `D2` = without the audio node, `r13a` = with audio node `PIPA0008`).
  The images are not part of this package (not published; build instructions are not in v0.1).
- Windows 11 ARM64 already installed and booting on the tablet. Partitioning / getting Windows onto the tablet is **out of scope** (community Windows-on-ARM guides for SM8250 devices; no link is vendored here).
- The qcwlan Wi-Fi service must have `Start=4` (disabled) on disk; the installer refuses to continue otherwise (Wi-Fi is armed later by separate scripts, not in v0.1).
- `pipapep` (the power engine plugin, node `ACPI\PIPA0002`) must already be installed. It is NOT in this package yet (open item, see STATUS.md).
- Test signing ON in Windows: elevated prompt, `bcdedit /set testsigning on`, reboot. The installer checks it and never switches it on itself.

## 1. Check the package
The folder you got is `release-v01`. `MANIFEST.sha256` lists every binary with its sha256; `install.cmd` re-checks all of them and every
`.sys`/`.cat` signature (Authenticode, signer thumbprint `2CE3B264BE1B10B11EE6CA7415A9D865F2F1B00E`) before it writes anything.

## 2. Install (on image D2, then reboot to r13a for audio)
1. Boot the tablet into Windows on image **D2** (`fastboot boot D2.img`). On D2 the audio node is absent, so the audio driver only goes into the driver store and nothing touches the hardware.
2. Copy `release-v01` to the tablet (for example `C:\pipa-release-src\`).
3. Elevated command prompt:
   - `install.cmd -DryRun`   (gates and the plan only, writes nothing)
   - `install.cmd`   (shows the plan, asks `Write these changes now [Y/N]`, answer exactly `Y`)
   - default components: `brightness`, `touch-pen`, `audio`. Only some: `install.cmd -Components touch-pen,brightness`.
   - `charging` is NOT in the defaults. Only with an explicit `-Components charging`, and it asks its own Y/N (raises the PMIC input limit to 2000 mA, FV unchanged, 9 V is NO-GO).
4. What `install.cmd` does, in order: imports the two PUBLIC test certificates, re-checks all signatures strictly, then per component `pnputil /add-driver /install`
   (brightness, touch-pen, charging, audio last). Audio also copies the firmware and two flag files to `C:\Windows\System32\drivers\pipa-audio`,
   **deletes `flag_adsponly` if present** (it means "ADSP only, no TDM/amps", i.e. no sound; it is not shipped), keeps `flag_norails`, sets pipapep `AdspMode=0` and `RpmhMode=0` (previous values, or their absence, are recorded), and removes old `pipadsp` packages (exported first, restorable). Only files listed in `MANIFEST.sha256` are copied. `state.json` is appended on every run, never overwritten. Backups of the touched registry keys: `C:\pipa-release\backup-<time>`; log: `C:\pipa-release\logs\`; record: `C:\pipa-release\state.json`.
5. Shut down with `shutdown /s /t 0`, then `fastboot boot r13a.img` for audio.

## 3. First check
- Device Manager: no yellow marks on the pipa devices. Touch works; brightness slider works.
- Audio (on r13a): play a tone at low volume first; raise slowly. Expected after the 1.0.6.6 fix (`TdmClkAttr=4`): clean on all levels, both channels.
- If something is wrong, go to Rollback.

## 4. Rollback
- Soft: `uninstall.cmd` (reads `C:\pipa-release\state.json`; asks Y/N; `pnputil /delete-driver ... /uninstall`; removes the firmware files it wrote and restores backed-up ones; restores pipapep `AdspMode/RpmhMode` (deletes them if they were absent), pipadsp packages and Start). **Charging is only disabled** (`Services\pipachg\Parameters\UserOff=1`), never deleted: do not pnputil-delete pipachg while `UpperFilters` still names it. Full removal is a manual, reviewed step.
- If `flag_adsponly` existed before the install, uninstall restores it, which disables sound again. That is an honest rollback to the prior state. Warning: removing `touch-pen` removes the only touch driver; keep a keyboard or an SSH path if you do this.
- Audio only, fastest: create an empty file `flag_noaudio` in `C:\Windows\System32\drivers\pipa-audio` (the driver then stays off) or boot image **D2** (no audio node).
- Crash after install: `fastboot boot D2.img`, run `uninstall.cmd` for the suspect component (bisect: half of the components at a time).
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
