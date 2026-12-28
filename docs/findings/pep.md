# pipapep: our own Platform Extension Plugin for SM8250

Source: [drivers/pipapep](../../drivers/pipapep/). This page describes design, behaviour, versions and evidence only.

> **Update 2026-12-28.** This page describes the state of 2026-12-04. Since then 3.0.0.25 to .27 have run, and the tablet uses
> **3.0.0.46**. The source here is that version with translated comments and two small helpers written from scratch; this
> exact source has not run on the tablet. New since this page: the audio DSP can ask the plugin for power (2026-12-11), and memory can be raised to
> 2736 MHz by a bandwidth vote (first 2026-12-20, by hand, off by default). The "NO-GO" for bandwidth votes below was
> lifted for that one reviewed vote only. Deep sleep is still not reached. See the [status log](../STATUS_LOG.md).

Status (2026-12-04): 3.0.0.22 r2 is the production build and passed the D2-a boot. 3.0.0.25, .26 and .27 are built, reviewed and unit-tested on the host, **not installed**. Every new module is off by default.

## Summary

- Windows on ARM needs a PEP (Platform Extension Plugin, a PoFx plug-in) to manage device power states, CPU performance and idle. The Qualcomm PEP shipped in the available driver package (`qcpep8250`) is actually built for SC8180X and lacks SM8250 tables; it is unusable on pipa. We therefore write our own, `pipapep`, a KMDF boot-start driver bound to ACPI `PIPA0002`.
- Design rule: **no rewrite, only modules**. Each feature sits behind its own registry switch, is off by default (`NOCLOBBER` in the INF), has a disk-durable "pending" marker with auto-kill on the next boot, and is enabled for hardware one risky module per boot.
- Production .22 provides: device power management for UCP0 and UAR7 (Bluetooth UART), CPU DVFS through EPSS (Windows sees all three clusters up to 1804/2419/3187 MHz), a stepped thermal limiter with TSENS, an LMh/thermal event log, fail-safe restore, and the SE6 clock/BT_EN service that makes Bluetooth possible.
- Not achieved: hardware DRIPS (platform deep idle). Sleep-power figures quoted earlier are **not proven** (see Open questions).

## Background

- `PIPA0002` is declared in our DSDT; the driver registers with `PoFxRegisterPluginEx` (DPM + PPM callbacks) from `DriverEntry`.
- Being boot-start was essential: CPU performance capabilities are queried once at processor initialization. A demand-start PEP registers too late and the kernel never sends `PEP_NOTIFY_PPM_QUERY_PERF_CAPABILITIES` (0x0B). Snapdragon PCs have only `_LPI` (no `_CPC`/`_PSS`) in ACPI; performance comes entirely from the PEP's PPM interface. A second missing piece was a feedback counter structure that `fxppm` requires before it sends 0x0B (fixed in 3.0.0.16).
- On SM8250 CPU frequency hardware is **EPSS**, not OSM (SM8150): three 4 KB blocks at 0x18591000 / 0x18592000 / 0x18593000; LUT at +0x100 (40 x 4 bytes; L in bits 7:0, cores 18:16, source 31:30), VLUT (mV) at +0x200, current L after LMh at +0x20, requested row index at +0x320. Frequency = L x 19.2 MHz. Linux `qcom-cpufreq-hw.c` and the live device tree agree.
- Rows found under Windows (logged from the LUT): silver 17 rows (300-1804.8 MHz), gold 18 rows (710.4-2419.2 MHz), prime 21 rows (844.8-3187.2 MHz). Without a PEP, UEFI leaves rows 13/0/0 = 1516.8 / 710.4 / 844.8 MHz, i.e. prime at roughly a quarter of its peak.

## Version history (from the commit log)

| Version | Date | What changed |
|---|---|---|
| v2 | 2026-11-10 | minimal PEP: DPM only, allow-list with UCP0 |
| 3.0.0.1-.13 | 2026-11-29 | `PepMode` bit stages: 0x01 DPM, 0x02 R1 (read EPSS state), 0x04 R2 (read LUT/VLUT and TSENS), 0x08 E1 (accept CPUs via PPM, no perf), 0x10 E2 (write **only** the row index at +0x320). Fail-safe, boot-loop guard (`Stage_Attempt/Done`), E2 arming |
| .14 | 2026-11-30 | boot-start (group Base), `Enable` kill switch, full PPM perf chain (0x0B, 0x29, 0x2A, 0x0C, 0x2B/0x0D, 0x21) |
| .16 / .17 | 2026-11-30 | `fxppm` feedback counter (0x0B finally arrives); 0x0A reports the real domain frequency from EPSS +0x20 |
| .18 | 2026-11-30 | stepped thermal limiter with hysteresis, event ring, previous-boot summary |
| .19-.21 | 2026-11-30 | UART QUP0 SE6 service for `\_SB.UAR7` (Bluetooth): clock votes incl. own GPLL0 vote, rate table, BT_EN, keep-alive, UAR7 event ring |
| .22 r2 | 2026-12-01 | Wi-Fi preparation: live parameters re-read every 5 s, `WlanEnMode` (GPIO20), stub Qualcomm PEP interfaces (off), read-only PCIe0 clock/GDSC snapshots; `Pep_Build` 0x30016 |
| .23 | reserved | DRIPS S0 experiments |
| .24 | draft | "A+2": reading OK, RPMh/BCM bandwidth voting **NO-GO** (compiled out) |
| .25 | 2026-12-03 | module 1: cmd-db + RPMh read (`RpmhMode`), `Pep_Build` 0x30019 |
| .26 | 2026-12-03 | .25 + module 2: TSENS cap (`TsCapMode`), `Pep_Build` 0x3001A |
| .27 | 2026-12-03 | .26 + module 3: EPSS direct (`EpssMode`), `Pep_Build` 0x3001B |

## Production build 3.0.0.22 r2

- **DVFS.** With E2 the kernel drives the EPSS row index. Ceiling `PepMaxIdx` (3-byte REG_BINARY, default rows 16/11/10). Measured on 3.0.0.16-.17 (2026-11-30, project logs): `PerformanceImplementation=4`, peaks silver 1804, gold 2419, prime 3187 MHz.
- **What we never write:** voltage (EPSS picks VLUT itself with AOP/CPR), `+0xb0` dcvs_ctrl, `+0x308` interrupt clear, LUT, VLUT, LMh, TSENS. LMh stays active and lowers L independently of our request. Worst case is therefore "a higher row at its own stock voltage, with hardware throttling".
- **Fail-safe.** The safe row of each domain is read in `DriverEntry` before any write. A fail-safe routine sets a global flag, waits for in-flight writes to drain, restores the safe rows on every domain we touched and turns E2 off until reboot. Triggers include invalid TSENS (3 bad readings in a row), unexpected LUT shape (exact row counts, strictly increasing L in 15..170), PoFx registration failure, unknown PPM ids, D0Exit, unload, CPU unregister, system-state entry, idle callbacks. Every write is bracketed by an in-flight counter and a fail-safe check.
- **Thermal.** Stepped limiter on the maximum of the decision sensors (TSENS0 0x0C263000, 1 s tick): soft 85 C caps to a safe index, hard 95 C drops to row 0. Thermal stress test B03 (2026-11-30): Tmax 86.8 C, hard limit never reached.
- **Bluetooth service** (`Se6Enable`): see [bt-cold-boot-race.md](./bt-cold-boot-race.md). Its durable-gate is the cause of the cold-boot BT race.
- **Diagnostics** go to `Enum\ACPI\PIPA0002\0\Device Parameters` (written only from PASSIVE timer/flush paths): build id, mode, fail-safe mask, per-domain LUT/VLUT, rings for SE6, UAR7 and PCIe.

D2-a boot (2026-12-04, UEFI D2, Wi-Fi off): PASS. Read back from the running driver: `Pep_Build=0x30016`, `Pep_E2On=1`, `Pep_FailSafe=0`, `Pep_E2TryPend=0`; no WHEA, no unexpected shutdowns (events 41/1001/6008), no new dumps, clean shutdown. See the D2-a boot report in `docs/boot-reports/`.

## Modules after .22 (built, not installed)

All three follow the same template: `<Module>Mode` REG_DWORD, default 0 = byte-for-byte .22 behaviour; mode re-read live every 5 s and may only be lowered live; `<Module>_Pend` written with `ZwFlushKey` **before** the first new MMIO access; if a boot starts with `Pend=1`, the module auto-kills itself (`<Module>_AutoKill=1`) until a human clears it.

- **.25 RPMh / cmd-db (read only).** Mode 1 maps the cmd-db region 0x80860000 (0x20000 bytes, address from the live Linux DT `qcom,cmd-db` reserved-memory node) `READONLY|NOCACHE`, at least 120 s after start, after checking it is not Windows RAM; reads the 8-byte header (magic), then only validated headers and records (<= 384 entries, 50 ms cap, SEH), unmaps immediately and logs the resource list. Mode >= 2 (votes) is refused: no vote code and no RSC mapping exist in the binary. Written from scratch; QualcommPEP (MIT) and Linux `cmd-db.c` were used only for format numbers. Host tests: parser fuzzing with 30,000 corrupted images, ASan/UBSan, 29/29 mutants caught.
- **.26 TSENS cap.** Per-domain caps at 75/80 C from that domain's TSENS sensors (silver 1-5, gold 6-9 and 11-13, prime 10 and 14), below every visible DT trip (passive 90/95 C, critical 110 C) and below the .18 limiter, which stays. Mode 1 = log only. Mode 2 (actually capping) is compiled out and acts as mode 1 until a mode-1 log exists. `RpmhMode=1` together with `TsCapMode=1` is **NO-GO**: one new module per boot.
- **.27 EPSS direct.** For boots without E2: mode 1 logs time per temperature band, seconds under LMh throttling and foreign writes to +0x320; mode 2 (write a fixed row, default 13/9/8, capped by 16/11/10 and by the TSENS cap) is compiled out and additionally needs a key value. Emergency stop at >= 85 C, 3 readback mismatches, or a run of bad TSENS reads. Never writes while E2 owns +0x320.
- AOP QMP (reading MSGRAM 0x0C300000) is designed for a later `.28`; its write modes are NO-GO.

## Install and rollback approach

- Replacing a loaded PEP needs a reboot (the driver cannot unload), i.e. one more `fastboot boot`. Packages are installed with `pnputil` from a staged script, on the D2 image, with Wi-Fi disabled.
- Online rollback: a script that reinstalls the .22 package. Offline rollback from Linux (Windows partition mounted only by the maintainer): levels "restore the .22 image", "reset module modes to 0", "PEP off" (`Enable=0` kill switch: `DriverEntry` returns before `WdfDriverCreate`), and "service Start=4" as last resort.
- Host-side tests for the install scripts run against a simulated `cmd.exe` world; the real `cmd.exe` path of package removal while the old `.sys` is loaded has not been exercised.

## What failed and why

- **Demand-start PEP never got perf queries** (fixed by boot-start in .14 and the `fxppm` feedback counter in .16).
- **DSDT v26 caused bugcheck 0x124 (2026-11-30)**: GpioIo/GpioInt on a non-existent TLMM tile (MMIO 0x0FD00000) is an SError. Fixed in v27; rule: never declare GPIO resources on that tile.
- **Battery WMI trap (bugcheck 0x1000007E).** Any WMI query for the battery data GUIDs (e.g. `BatteryFullChargedCapacity`) crashes the machine. Root cause (static disassembly, 2026-12-01): the Qualcomm battery miniclass `QueryWmiDataBlock` replaces every status except success and `STATUS_WMI_GUID_NOT_FOUND` with `STATUS_INVALID_PARAMETER` - including `STATUS_PENDING` from BATTC. The WMI core therefore frees the IRP immediately, and the BATTC worker later completes a freed IRP (access violation in `WMILIB!WmiCompleteRequest`). It is deterministic and independent of ACPI data. Protection in place: deny ACL on those WMI GUIDs and `MaintenanceDisabled=1`; all Windows payloads are linted against WMI/CIM/powercfg-report keywords. A one-instruction fix (a conditional branch at offset 0x829C made unconditional, so the status passes through as in Microsoft's `simbatt` sample) is prepared but **not installed**; it needs its own boot.
- **RPMh voting (.24)** was stopped at review: a wrong BCM vote can starve the interconnect; it stays compiled out.

## Open questions

- Hardware DRIPS is not reached. Earlier "DRIPS 34/51/71 %" figures are not platform-state residency and two of them came from corrupted records; "~1.6 W in sleep" rests on 3.5-4 fuel-gauge steps (real range 1.2-1.7 W). No sleep longer than 30 minutes on battery has been measured.
- Which exact r1/r2 build of .22 sits in the DriverStore (both have the same DriverVer).
- LMh thresholds on pipa are unknown (no `lmh` node in the SM8250 DT).
- .25 has not been checked on hardware: whether Windows treats the cmd-db region as reserved and accepts a `READONLY|NOCACHE` mapping.
- None of .25/.26/.27 has been through MSVC `/W4` link, Driver Verifier or a real boot.

Related: [bt-cold-boot-race.md](./bt-cold-boot-race.md), [charging-900ma.md](./charging-900ma.md), [ps51-tickcount64.md](./ps51-tickcount64.md).
