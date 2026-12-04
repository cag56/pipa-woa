# pipabl 1.0.0.2 (KTZ8866 backlight, ACPI\PIPA0005)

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
