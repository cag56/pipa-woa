# Safety rules

> **This can break your tablet.** You act at your own risk. The project cannot promise support or a repair. There are no
> ready-made drivers and no installer: whatever you try, you built it yourself and are responsible for it.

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

- As a rule, a boot tests one change that could crash Windows (a new driver, a new driver mode, a new UEFI step). Read-only
  data collection may ride along; a second risky change may not. (In mid-December 2026 the maintainer
  tested several drivers per boot, each with its own off switch. That is faster, but a failure is harder to place.)
- New driver features ship **disabled** (registry switch = 0). They are enabled one at a time in later boots.
- Drivers that can interfere with the next boot (for example the Wi-Fi service on an image without the SMMU route)
  are kept at `Start=4` (disabled) on disk and enabled only for the session, then set back to `Start=4` before
  shutdown.
- Shut Windows down with `shutdown /s /t 0`. After a black screen, wait 20–30 minutes (a disk check may be running)
  before holding the power key.

## 3. Staging process for anything written to the Windows disk

Files go to the Windows partition from another computer only through a staging script, in this order:

1. Dry run: builds the payload, runs the linters, prints what would be copied and its SHA-256. It writes nothing.
2. Review of the output and the change by someone other than the author.
3. Apply: started by the maintainer in a terminal, only after typing a confirmation word. It checks that it has the right
   partition (identifier, label, size, file system), makes a backup, copies, and compares every SHA-256 after the copy.
4. Only after the partition is unmounted is the tablet considered safe to restart.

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

## 6. Test signing

- Make your own test certificate, keep its private key to yourself, and install only that one. A test certificate makes
  Windows trust every driver signed with its key, so never install one from another person or project, including this one.
- Test-signing mode lowers the security of Windows. Use it only on a tablet that you use for experiments.

## 7. Logs and privacy

- Logs are collected read-only after each test boot and analysed by a script with written PASS criteria
  (`tools/analysers/`). Missing evidence is reported as INCOMPLETE, never as PASS.
- Raw logs contain network names, MAC addresses and serial numbers and are never published; only redacted
  analyser reports go into [boot-reports/](boot-reports/).

## 8. Battery and charging

- **Voltage:** the float voltage must never exceed 4.35 V. Windows charges to 4.32 V, and our driver does not change that.
- **Current:** `pipachg` raises only the input current limit, up to 2.8 A at 5 V. It steps down above 40 °C, returns to the
  stock limit above 43 °C and stops above 45 °C. The longest measured test is 10 minutes
  ([report](boot-reports/a3.md)); a full charge cycle has not been measured.
- **9 V charging is off limits** here. Nothing in this repository enables it, and nobody should add it casually.
- Any write to the power chip (charging, USB power output, flashlight, camera supplies) needs its own review first.
- **Charging in Linux needs supervision.** On this tablet the Linux charger driver was found to compute the float voltage
  with a wrong formula: the register value it left means 4.78 V instead of the intended 4.37 V (register read on
  2026-11-28). Do not leave the tablet charging in Linux unless something else limits the voltage.
- Start Windows with enough charge: more than 10 % for a short test, 40 % or more for a long one. Stop at 10 %.

## 9. The GPU driver

- It is started by hand and ends with the session. After a restart Windows is back on the ordinary display. Keep it so
  until recovery after a hang has been proven on the tablet.
- After a GPU hang the only sure way out is a complete power-off.
- Raise the clock and the memory speed in steps, watch the temperature, and stop at a limit set beforehand.
- Do not run the GPU driver and a new low-level driver for the first time in the same start.
