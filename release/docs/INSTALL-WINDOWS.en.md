# Putting Windows 11 ARM64 on the Xiaomi Pad 6 (v0.1 DRAFT, PRIVATE)

> [!WARNING]
> **Draft, not available.** This text was written on 2026-12-21 for a planned version 0.1. There is no installer, no package
> and no ready-made driver to download, so the steps below cannot be followed. It is kept as a record. Versions and results
> in it are out of date: the current state is in the [project README](../../README.md).

Status: private draft, written from our own records (hand-off documents and our `pipa-win.sh` script). **It describes what we did on our one tablet.
It is not a tested guide for yours.** Several steps are marked "not documented". Read all of it, including the warnings, before you touch anything.
Nothing here is supported. You can lose Android/Fedora and the data on the tablet.

## 0. LOUD WARNINGS

- **Repartitioning the UFS is the most dangerous step and is NOT documented here.** We rewrote the GPT of the tablet's main UFS LUN ourselves
  (13.11.2026: Windows and ESP partitions removed, `userdata` shrunk, a Fedora partition `linux` created; later `esp` and `win` re-created by the owner).
  **The exact commands, offsets and their order were not recorded.** Mark: **not documented - do not improvise.** A wrong GPT write can brick the
  device (no way to recover Android from here; we do not document that either). If you have no Windows partition yet, stop and use a community
  partitioning guide for SM8250 devices, with full backups of the partition table and `persist`/`modemst1/2`/`fsg`/`fsc`/`devinfo`.
- **Never** `fastboot flash`, `set_active` or slot B (the second slot is Android on our tablet). Never touch `userdata`, `persist`, `modemst1/2`,
  `xbl*`, `abl*`, `tz*`, `hyp*`.
- On the UEFI screen of our base image, the **Volume Down key switched the active slot** (it runs a SwitchSlots application and reboots). Do not press
  keys in that UEFI menu. (UEFI Mass Storage mode on this tablet did **not** work for us.)
- Windows will offer to format/initialize partitions that it sees (the Android/Fedora ones). **NEVER accept.**

## 1. Safeguards (verbatim; these are our rules)

1. `fastboot boot` ONLY: never flash, set_active or slot B.
2. Never touch `userdata`, `persist`, `modemst`, `xbl`, `abl`, `tz`, `hyp`.
3. Partitions only by PARTUUID, **and** check label, size and filesystem; any mismatch = STOP.
4. The first Mass Storage attach is read-only (disk read-only before any mounting).
5. Never accept Windows' offers to format or initialize Android/Fedora partitions.
6. Automount off (`mountvol /N` on Windows; on Linux mask `efi.automount`/automounters, mount only by hand).
7. Windows registry: only `reg load` / `reg unload` (offline hives).
8. Charging limits: FV <= 4.35 V; 9 V is NO-GO.
9. `qcwlan` (Wi-Fi service) `Start=4` (disabled) on disk initially.
10. Shut Windows down only with `shutdown /s /t 0`.
11. After a crash: boot the D2 image first, then `C:\pipa\s9\off.cmd` (our "switch off the experimental drivers" script; not in this package).
12. Also ours: never `ntfsfix -d`; never mount a volume Windows marked dirty; after a bugcheck, run `chkdsk` in Windows first.
13. Verify the full SHA-256 of the UEFI image before each `fastboot boot`.

## 2. What the method is (honestly)

We **do not install Windows on the tablet from a Windows installer**. We apply the Windows image from Linux to two prepared partitions:
`wimlib-imagex apply` onto an NTFS partition, then build the boot files (BCD) on a FAT32 ESP, then start Windows through `fastboot boot <uefi-image>`.
The Linux that does this is **Fedora aarch64 running on the tablet itself** (booted from its own slot; we reach it over SSH). Fedora is not described here.
A PC route (tablet exposed as a USB disk) would need UEFI Mass Storage, which **does not work on this tablet for us** (code for it exists only as an
unfinished branch, not for hardware). So "from a PC" is **untested / not documented**; "from Fedora on the tablet" is what we did.

What you need: UEFI images (see BUILD-UEFI; not supplied), a Windows 11 **ARM64** image `install.wim`/`.esd` (your own legal copy; ours was
Windows 11 Pro 26100.1, uk-UA), on the Linux side `wimlib-utils ntfs-3g ntfsprogs dosfstools hivex python3-hivex`, and BCD-SYS (jpz4085, v2.4, commit
`b87f498568b661f65af15f4f8a5273da4d6a4fe8`, GPL-3.0; bash + hivex) with small shims for `efibootmgr` (we never let it touch NVRAM).

## 3. Step 1 - find YOUR partitions (placeholders)

The project values are device-specific; ours are not given here. Write yours down once and use only them:
```sh
lsblk -o NAME,PARTLABEL,PARTUUID,SIZE,FSTYPE,LABEL      # find the ESP and Windows partitions
sudo blockdev --getsize64 /dev/disk/by-partuuid/<win-PARTUUID>      # exact size in bytes (read-only)
```
Record: `<win-PARTUUID>` (NTFS, label `WINPIPA`), `<esp-PARTUUID>` (FAT32, label `ESPPIPA`) and their exact sizes. Our sizes, for orientation only:
ESP 301989888 B (288 MiB), Windows 64424509440 B (60 GiB); the UFS logical sector is 4096. Letters like `/dev/sdb37` change when LUNs are
renumbered (it happened to us): **never type a `/dev/sdXN` name; use `/dev/disk/by-partuuid/...`.**
Before every write, a guard (we use a script) must confirm: the two partitions are not mounted, PARTUUID matches your record, label and
filesystem are right, size equals your record. Any difference = STOP.

## 4. Step 2 - format (the two partitions only; destroys their content)

Print and re-read the command, check the partition once more, then (these are the commands our script prints; the owner runs them by hand):
```sh
sudo mkfs.vfat -F 32 -S 4096 -s 1 -n ESPPIPA /dev/disk/by-partuuid/<esp-PARTUUID>
sudo mkntfs -Q -s 4096 -c 4096 -L WINPIPA /dev/disk/by-partuuid/<win-PARTUUID>
```
`-S 4096`/`-s 4096` state the 4096-byte UFS sector explicitly; `-s 1` on the FAT is needed because a 288 MiB FAT32 with 4096-byte sectors needs
one sector per cluster to reach 65525 clusters. If your ESP has another size, recompute this. Then `blkid -p`, `fsck.vfat -n`, `ntfsfix -n` (read-only checks).

## 5. Step 3 - apply Windows

```sh
wimlib-imagex info install.wim                       # choose the index of "Windows 11 Pro" (we used Pro; index depends on the image)
sudo wimlib-imagex apply install.wim <index> /dev/disk/by-partuuid/<win-PARTUUID>   # NTFS-3G mode, straight onto the volume
```
Our script asks for a typed confirmation first, and checks FS and label. A full apply took about 2 minutes (image in cache).

## 6. Step 4 - boot files (ESP)

1. Mount the ESP and the Windows volume by hand (by PARTUUID), then run BCD-SYS from the fixed commit:
   `PATH=<shim-dir>:$PATH ./bcd-sys.sh <mnt-win> -f UEFI -s <mnt-esp> -l <en-us|uk-ua> -v` (the shim `efibootmgr` does nothing, so no NVRAM change).
2. BCD-SYS creates `EFI/BOOT/BOOTX64.efi`; on aarch64 copy `Windows/Boot/EFI/bootmgfw.efi` to `EFI/BOOT/BOOTAA64.EFI` and delete a `BOOTX64.efi`
   that is a byte copy of `bootmgfw.efi`.
3. Keep a copy of the BCD: `EFI/Microsoft/Boot/BCD.pipa-backup` (made before the flag changes).
4. In every OS-loader object of the BCD (offline, with `hivex`): `16000009 = 00` (recovery environment off; without it a crash led to WinRE, useless
   without touch), `250000e0 = 01 00...` (8 bytes, IgnoreAllFailures), `26000090 = 01` (boot log on: `C:\Windows\ntbtlog.txt`). Then test signing
   (`bcdedit /set testsigning on`, or the offline equivalent) for drivers that you built and signed with your own test certificate.
5. Unmount both, `sync`.

## 7. Step 5 - first answer file and first boot

- `Windows\Panther\unattend.xml` (CRLF): a local account (choose your own name and password; ours is not published), autologon, `BypassNRO=1` in `specialize`,
  skip OOBE, your time zone/computer name. Without the Panther file the first boot stops in OOBE and needs touch, which does not exist yet.
- Qcwlan: if the service exists on disk, set `Start=4` offline (`reg load` the SYSTEM hive of the tablet, change, `reg unload`).
- On the PC, tablet in fastboot (power off, Power + Volume Down): `fastboot boot D2.img` (hash checked). Shut down only with `shutdown /s /t 0`.

## 8. What the first boot lacks (honest)

- **No touch, no USB host, no network at first.** Our way to run commands in Windows without them was a small SYSTEM service ("PipaAgent": a delayed-start
  service running `cmd.exe /c C:\pipa\agent.cmd`) written offline, with `ServicesPipeTimeout` raised. Everything after that went through our own staging
  (`pipa-fstage` on Fedora, bundles with SHA-256 lists and dry-run/apply). **This tooling is the owner's custom tooling and is not part of the release.** You would
  have to build equivalent offline staging or a way to type (USB keyboard via OTG worked only after our INF-only USB packages; see `drivers/inf-only/`).
- The Qualcomm drivers come from the community BSP `WOA-Project/windows_silicon_qcom_kona` (and our own); import them offline, test-signed. Which exact set
  we loaded on the first boots is **not documented here**.
- For the touchscreen, brightness, audio: continue with INSTALL.en.md (our four drivers; needs our PEP, not supplied).

## 9. Rollback / crash

- Crash or black screen: wait 20-30 minutes (a disk check may run), then hold Power. Next boot: image **D2**, then `C:\pipa\s9\off.cmd` (ours).
- Dirty NTFS after a crash: do not mount it from Linux read-write; boot Windows and run `chkdsk` first. Never `ntfsfix -d`.
- The Android/Fedora partitions are untouched by this procedure as long as you only wrote the two partitions found in step 1.
- Which UEFI image to start: `r13a-kep-ge80-p1` (main image: r13a + shutdown BSOD 0xA0 fix; booted on our tablet 19.12, clean shutdown 3 times; BUILD-UEFI 0b), `r13a` as the fallback, `D2` as the rescue. The ProfileSelect variants are EXPERIMENTAL. Always `fastboot boot`, never flash.

## 10. Not documented (honest list)

1. Creating/resizing the UFS partitions (GPT edit): **not documented - do not improvise.**
2. Installing/booting Fedora on the tablet, and how the tablet reached its present slot layout.
3. A PC-only route (Mass Storage): does not work for us; untested.
4. Which BSP drivers/ACPI tables were imported on the first boot, and the exact `agent.cmd` contents.
5. `pipa-fstage`, `C:\pipa\s9\off.cmd`, kits: the owner's tooling, not in this package.
6. No third person has followed this document end to end.
