# Safety rules

These are the rules this project follows on its only test device. They exist because the Xiaomi Pad 6 has no
recovery console for Windows, the Android side of the tablet must stay intact, and a bad driver in Windows can
leave the device in a state that is only recoverable from a computer. If you experiment with anything from this
repository, adopt at least the first section.

## 1. Never write firmware, partitions or slots

- Start images **only** with `fastboot boot <image>`. The image lives in RAM and is gone at the next power cycle.
- Never `fastboot flash`, `fastboot erase`, `fastboot set_active`, `qbootctl`, or anything that changes the boot
  slot, `boot_*`, `dtbo_*`, `vbmeta_*` or the partition table.
- Never touch `persist` (it holds per-device calibration: sensors, Wi-Fi/BT data), the inactive slot (B), or
  `userdata`.
- Do not write to the ESP from UEFI code. Our DXE modules report through the screen and volatile UEFI variables
  only.
- Keep a known-good image (the daily `D2` here) as the fallback: after any crash, forced power-off or unexpected
  behaviour, the **next boot uses the fallback image**, and the first action is to disable whatever was being
  tested.
- Before each boot, verify the full SHA-256 of the image you are about to `fastboot boot`. File names prove nothing.

## 2. One risky change per boot

- A boot tests one change that could crash Windows (a new driver, a new driver mode, a new UEFI step). Read-only
  data collection may ride along; a second risky change may not.
- New driver features ship **disabled** (registry switch = 0). They are enabled one at a time in later boots.
- Drivers that can interfere with the next boot (for example the Wi-Fi service on an image without the SMMU route)
  are kept at `Start=4` (disabled) on disk and enabled only for the session, then set back to `Start=4` before
  shutdown.
- Shut Windows down with `shutdown /s /t 0`. After a black screen, wait 20–30 minutes (a disk check may be running)
  before holding the power key.

## 3. Staging process for anything written to the Windows disk

Files are placed on the Windows partition from Linux only through a staging script, in this order:

1. `--dry-run`: builds the payload, runs the linters, prints what would be copied and their SHA-256. It mounts
   nothing and writes nothing.
2. Review of the dry-run output and the diff by someone other than the author.
3. `--apply`: run by the maintainer in a terminal, only after typing an explicit confirmation word. It copies
   into a dedicated folder (`C:\pipa\<kit>\`), verifies every SHA-256 after the copy, unmounts and syncs.
4. Only after unmount and sync is the device considered safe to reboot.

Rules for the NTFS volume: never `ntfsfix -d`; never mount a volume that Windows marked dirty; after a bugcheck,
run `chkdsk` in Windows first. Between test boots the Windows partition is mounted from Linux only read-only, and
only to collect logs.

## 4. Payload rules (Windows scripts)

- ASCII and CRLF only; every `call`/`goto` label must exist (`tools/host/cmd-labels.py`).
- Forbidden in any `.cmd`/`.bat`/`.ps1` (including comments; enforced by `tools/host/payload-lint.sh`): WMI/CIM
  queries (`Get-WmiObject`, `Get-CimInstance`, `wmic`, `root\wmi`) and power/battery reports (`powercfg
  /sleepstudy`, `/batteryreport`, `/energy`, `srumutil`). On this device a WMI query to the battery miniport
  crashes Windows (bugcheck 0x1000007E). Battery data is read through the PMIC IOCTL only
  (`tools/windows/batt.ps1`).
- PowerShell is Windows PowerShell 5.1: no `[Environment]::TickCount64`, no hex literals ≥ 0x80000000
  ([ps51-tickcount64](findings/ps51-tickcount64.md)).
- In `cmd`, escape `<`, `>`, `|`, `&` in `echo` with `^`; quote device instance IDs that contain `&`.

## 5. Forbidden hardware accesses (learned the hard way)

- No GPIO/interrupt resources on the non-existent TLMM tile at 0x0FD00000 (bugcheck 0x124).
- Do not read PCIe PARF/PHY registers before their clocks and power domain are on.
- In halt/diagnostic images, do not read SMMU context banks, TCR/TTBR/FSR/CBA2R that are not ours, or the GIC
  distributor: one such read hung the device under the hypervisor.
- Do not enable the USB-C PD controller node (UCP0): with it the USB hub fails.
- Do not write PMIC charger registers without a reviewed read-back plan ([charging-900ma](findings/charging-900ma.md)).

## 6. Logs and privacy

- Logs are collected read-only after each test boot and analysed by a script with written PASS criteria
  (`tools/analysers/`). Missing evidence is reported as INCOMPLETE, never as PASS.
- Raw logs contain network names, MAC addresses and serial numbers and are never published; only redacted
  analyser reports go into [boot-reports/](boot-reports/).

## 7. Charge gates

Boot Windows only with enough charge: > 10 % for short boots, ≥ 40 % and a charger connected for long Wi-Fi
sessions (Windows charges at only ~1–2 W, see [charging-900ma](findings/charging-900ma.md)). Stop at ≤ 10 %.
