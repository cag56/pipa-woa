# pipachg: charge-current filter for the Xiaomi Pad 6 (Windows ARM64)

## Summary

| | |
|---|---|
| **What it does** | Upper filter on the PMIC extension device that raises the USB input current limit (2 A, or 3 A mode) behind safety gates, with temperature steps; it can only lower the limit on its own. |
| **Risk** | High: it raises the input current of the charger. Wrong values can damage the battery, the tablet or the charger. The limits in `chgcore.h` (current steps, temperatures, no 9 V) are there on purpose: do not raise them |
| **Status** | ✅ 1.0.0.6, charging about 14 W from the charger (about 9.8 W into the battery) |
| **Hardware ID** | `ACPI\QCOM25CE` (extension INF; adds `UpperFilters=pipachg` to this one device) |
| **License** | MIT |

## Install and uninstall

Test-signed builds only (this repository ships no binaries): build it ([../../docs/BUILDING.md](../../docs/BUILDING.md)), test-sign, then from an elevated prompt `pnputil /add-driver pipachg.inf /install`. Uninstall: `pnputil /delete-driver <oemNN.inf> /uninstall` (find the name with `pnputil /enum-drivers`).

## Registry parameters

`HKLM\SYSTEM\CurrentControlSet\Services\pipachg\Parameters`: `Enabled`, `UserOff`, `NoAttach`, `IclMa`, `FccMa` and read-only reports; see below.

## Rollback

`UserOff=1` online; offline procedure below. Never delete `Services\pipachg` while an `UpperFilters` value still names it.

## Evidence

[docs/boot-reports/a3.md](../../docs/boot-reports/a3.md), [docs/findings/charging-900ma.md](../../docs/findings/charging-900ma.md)

---

## Details

A small KMDF upper filter driver on the PMIC extension device (`ACPI\QCOM25CE`, `qcpmicext8250`). By default Windows
charges the tablet at about 1-2 W because the battery manager (`qcbattmngr`) asks the PMIC for a 900 mA USB limit.
`pipachg` raises that limit to 2 A, or to a "3 A" mode (see below), but only when every safety gate passes, and it can
only ever lower the limit again on its own.

Design, evidence and measurements: [docs/boot-reports/a3.md](../../docs/boot-reports/a3.md) and
[docs/findings/charging-900ma.md](../../docs/findings/charging-900ma.md). License: MIT (see the top-level LICENSE).

**Test-signed only.** This repository contains source code only: no `.sys`, `.cat` or certificate. You must build
and test-sign the driver yourself, on a machine with test signing enabled. Nothing here is production quality, and it
changes the input current limit of a lithium battery charger. Use it at your own risk, read
[docs/SAFETY.md](../../docs/SAFETY.md) first.

## What it intercepts

The filter sits above `qcpmicext8250` and looks at two IOCTLs that `qcbattmngr` sends to it:

- **FA0** (`0x801B0FA0`): charge parameters (full charge current, float voltage, input current limit).
- **FD0**: the "high current" (HC) switch.

Pass-through is the default. When the gates below pass, the filter rewrites the FA0 input limit field (2 A or the
"3 A" code) and sends its own FA0 and FD0 requests once per cable plug session. It never writes PMIC registers
directly: the PMIC write path is not referenced anywhere in the driver, and the CI scans the built `.sys` for it
(`test/scan_sys.py`).

## Gates (all must hold)

- Type-C reports a 3.0 A source (Rp 3.0 A);
- the charger is a DCP (dedicated charging port), 5 V only (QC 5 V); no 9 V, no PD/QC negotiation;
- the cable check passes;
- the float voltage is never changed (the standard value from `qcbattmngr` stays);
- every change is read back from the PMIC (input limit register at or below the allowed value, charge current at or
  below its cap), otherwise the filter lowers again and trips for the rest of the plug session.

## Temperature levels

The battery temperature comes from the Battery class IOCTL (the same value Android uses):

| Battery temperature | Behaviour |
|---|---|
| 10 C to 40 C | "3 A" mode, only if enabled in the registry (otherwise 2 A) |
| 40 C to 43 C | 2 A |
| 43 C to 45 C | stock behaviour (HC off), not a trip; 2 A comes back after cooling |
| above 45 C | emergency: back to stock, trip until the cable is replugged; hardware JEITA stays on |
| below 10 C, or no fresh reading for more than 60 s | stock |

Hysteresis: a level is raised only when the temperature is 2 C below the threshold (on the cold side: at least 12 C)
and has stayed so for 60 s of fresh readings; lowering is immediate.

"3 A" mode actually programs an input limit of 2800 mA (the field encoding of `qcpmicext` can only express multiples
of 8 steps, so 3000 mA is not reachable). Measured result: about 14 W from the charger and about 9.8 W into the
battery over a 10-minute test at 31 C (see the A3 report).

## Watchdog only lowers

After arming, a watchdog reads the PMIC every few seconds. It can only lower the limit (back to stock) and never
raises it. Any limit above the current level's cap, a stale temperature, a cable unplug under HC, or leaving the D0
power state ends the raised state. Raising again happens only through a new plug session, with all gates repeated
and at most 10 attempts per boot.

## Crash-loop protection

`AddDevice` runs before the SYSTEM registry hive is writable, so it only reads the counters (`BootAttempts` at 3 or
more, or `NoAttach=1`, means the filter does not attach). The filter arms itself about 120 s after boot and only when
the battery interface exists; before that it is a pure pass-through. A crash in the first 120 s is not counted: this
case is covered only by the offline rollback below.

## Registry (`HKLM\SYSTEM\CurrentControlSet\Services\pipachg\Parameters`)

- `Enabled` (INF writes 1 on every install);
- `UserOff`: the owner's permanent off switch; the INF never writes it, so it survives reinstalls. Effective only if
  `Enabled=1` and `UserOff` is not 1; read live (within 10 s). `UserOff=1` removes HC if it was on and leaves only the
  watchdog lowering;
- `NoAttach` (INF writes it with NOCLOBBER); `BootAttempts`, `Armed`, `ArmTimeS`;
- `IclMa` (2000 or 3000, INF default 2000) and `FccMa` (0 = keep the value from `qcbattmngr`, or 400 to 2500);
- read-only reports: `OneShot`, `RaiseAttempts`, `Raises`, `Trips`, `Unplugs`, `IclEffMa`, `FccEffMa`, `LastLevel*`,
  `LevelChanges`, `ThermalStocks`, `LastExit*`.

## Rollback details

Online:

```
reg add HKLM\SYSTEM\CurrentControlSet\Services\pipachg\Parameters /v UserOff /t REG_DWORD /d 1 /f
```

(back: `/d 0`, or `reg delete ... /v UserOff /f`).

Offline (for example from Linux, if Windows does not start): in the offline SYSTEM hive remove the `UpperFilters`
value from the `Enum\ACPI\QCOM25CE\...` key, then set `NoAttach=1` and `UserOff=1` under
`Services\pipachg\Parameters`. Never delete `Services\pipachg` while an `UpperFilters` value still names it.

## Files

- `chgcore.c`, `chgcore.h`: all decision logic in plain C, no WDK dependency;
- `pipachg.c`: the KMDF 1.33 wrapper (queues, IOCTL forwarding, watchdog, work items);
- `pipachg.inf`: extension INF (`UpperFilters` at device level); `pipachg.vcxproj`: ARM64 project;
- `test/run.sh`: host tests (`gcc`, `python3`): unit and phase tests of `chgcore.c`, source-policy greps, the `.sys`
  scanner self-test and mutation tests (`test/chgtest.c`, `test/scan_sys.py`).

Built and tested as version 1.0.0.6.
