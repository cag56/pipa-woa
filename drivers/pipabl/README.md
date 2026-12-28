# pipabl 1.0.0.5 (KTZ8866 backlight, ACPI\PIPA0005)

## Summary

| | |
|---|---|
| **What it does** | Backlight control for the KTZ8866 over I2C (GENI engine in FIFO mode); brightness level cap, boot level, display on/off handling. |
| **Status** | In daily use; 1.0.0.5 installed on the tablet 2026-12-25. |
| **Hardware ID** | `ACPI\PIPA0005` (SSDT `pbl0.asl`) |
| **License** | MIT |

## Install and uninstall

Test-signed builds only (this repository ships no binaries): build it ([../../docs/BUILDING.md](../../docs/BUILDING.md)), test-sign, then from an elevated prompt `pnputil /add-driver pipabl.inf /install`. Uninstall: `pnputil /delete-driver <oemNN.inf> /uninstall` (find the name with `pnputil /enum-drivers`).

## Registry parameters

`HKLM\SYSTEM\CurrentControlSet\Enum\ACPI\PIPA0005\0\Device Parameters`: `MaxLevel` (default 1228), `MinLevel`, `BootLevel`, `DispOffCtl` (1 = switch the backlight off with the display), `SliderCtl` (1 = follow the brightness slider of Windows; needs our GPU driver, which sends the value); full list in the header of `pipabl.c`.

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

## 1.0.0.3: safe to use with DispOffCtl = 1
- No new register: still only KTZ8866 0x04, 0x05 and 0x08 bit 6.
- The clock votes and the SE setup are looked at before every transfer; 1.0.0.2 did it only at start, and reading an SE without its
  clock can hang the SoC.
- 0x08 is written only while its other bits read 0x1F, so only 0x1F and 0x5F can go out. Anything else (bad read, or a chip that lost
  its set-up): no write, error 18. "Lit" means 0x5F, not only bit 6.
- Display on, SET_POWER(1) and a start that finds it dark: three tries, read back, then again every 2 s until it is lit
  (Bl_LightLate). Driver stop: ten tries (Bl_StopLit). SET_POWER(0) counts as dark too: the next display on or driver stop lights it.
- It stays dark only if the I2C bus or the clock never comes back, or if the chip lost its set-up: over-voltage and current would be
  its own defaults and those registers are not ours. Then a full power-off: UEFI sets up the chip.
- A failed read no longer becomes level 0, which "display on" would have written.
- Counters Bl_DispOffN, Bl_DispOnN, Bl_DispErrN, Bl_DispLast, Bl_DarkMaxMs, Bl_SeAgain, Bl_StartLit (only if it was found dark).
- test/test_dispoff.c runs pipabl.c on a PC against a model of the clocks, the SE and the chip; -v prints every write.

## 1.0.0.5: the slider is heard whoever starts first
- 1.0.0.4 made \Callback\PipaDisplayPower without OBJ_PERMANENT. ExCreateCallback closes its handle, so the name was gone at once and the
  GPU driver, which opens it at its first message, made another object: no message ever arrived. Now OBJ_PERMANENT, as in the GPU driver;
  the object stays until the power off.
- Bl_SliderSeen = 1 once any message arrived, good or bad. Bl_SliderReg = 0 says only that we listen.
- After a PnP rebalance the slider and DispOffCtl are registered again (SelfManagedIoRestart). The level stays, BootLevel is not used.
- Bl_Slider* go to the registry at change or error 1, 2, 4, 8..., also when the bus is dead.
- Tests 55-64; 55 and 57 are red on 1.0.0.4.

## 1.0.0.4: brightness slider of Windows, SliderCtl (superseded by 1.0.0.5, never installed)
- SliderCtl = 1 listens to \Callback\PipaDisplayPower, which our GPU driver sends (Argument1 = 8..2047, Argument2 = 4). Default 0:
  nothing is registered and the driver does what 1.0.0.3 does. Read at driver start only.
- 8..2047 is spread evenly over MinLevel..MaxLevel. Anything else is only counted (Bl_SliderBadN).
- Writes 0x04 and 0x05 only, after 0x08 was read good. It never lights or darkens the panel and never saves BootLevel.
- The callback itself only takes note (it may run at DISPATCH_LEVEL); a work item writes, always the newest value.
