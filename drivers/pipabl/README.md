# pipabl 1.0.0.2 (KTZ8866 backlight, ACPI\PIPA0005)

## Summary

| | |
|---|---|
| **What it does** | Backlight control for the KTZ8866 over I2C (GENI engine in FIFO mode); brightness level cap, boot level, display on/off handling. |
| **Status** | ✅ in daily use (1.0.0.2) |
| **Hardware ID** | `ACPI\PIPA0005` (SSDT `pbl0.asl`) |
| **License** | MIT |

## Install and uninstall

Test-signed builds only (this repository ships no binaries): build it ([../../docs/BUILDING.md](../../docs/BUILDING.md)), test-sign, then from an elevated prompt `pnputil /add-driver pipabl.inf /install`. Uninstall: `pnputil /delete-driver <oemNN.inf> /uninstall` (find the name with `pnputil /enum-drivers`).

## Registry parameters

`HKLM\SYSTEM\CurrentControlSet\Enum\ACPI\PIPA0005\0\Device Parameters`: `MaxLevel` (default 1228), `MinLevel`, `BootLevel`; full list in the header of `pipabl.c`.

## Rollback

Set `MaxLevel` back to the default, or uninstall the driver (the panel then keeps the level set by UEFI).

## Evidence

Daily use on the device; see [docs/STATUS_LOG.md](../../docs/STATUS_LOG.md).

---

## Details

Registry parameters: HKLM\SYSTEM\CurrentControlSet\Enum\ACPI\PIPA0005\0\Device Parameters (INF sets defaults; full list in the header of pipabl.c).

## MaxLevel (new in 1.0.0.2)
- REG_DWORD, INF default 1228 (60 % of 2047), NOCLOBBER (a user value survives reinstall).
- Valid range 1..2047; 0 or anything above 2047 -> 1228. MinLevel larger than MaxLevel is lowered to MaxLevel.
- Every level write is clamped to MaxLevel: IOCTL SET_LEVEL (the clamped value is what -Save persists as BootLevel),
  BootLevel applied at start, SET_POWER(on) (lowers the level first if the chip is above the cap), display-on restore, BlinkTest.
- GET_INFO reports the effective cap in MaxLevel, so brightness.ps1 percentages scale to it.
- Change it in the registry (Device Parameters, value MaxLevel) and restart the device, e.g. `brightness.ps1 -SetParam MaxLevel=<n> -Restart`.

## 1.0.0.2 fixes
- Release: display callback unregistered and BL_EN restored while the MMIO mappings are still alive, then State=0 and unmap (SelfManagedIoCleanup no longer does it).
- I2cRx: RX FIFO words clamped to (Len+3)/4.
