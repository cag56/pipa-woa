# pipapep 3.0.0.35 (Power Engine Plugin, ACPI\PIPA0002)

## Summary

| | |
|---|---|
| **What it does** | Boot-start Power Engine Plugin: device PEP whitelist, read-only EPSS/TSENS, CPU performance states with fail-safe and a stepped thermal limiter, Bluetooth UART clock; further modules (cmd-db/RPMh, sleep M0/M1/M2, DDR/BCM, ADSP rails) are off by default. |
| **Status** | 3.0.0.35 booted on the tablet (17.12.2026: audio plays clean on UEFI r13a; default switches). Sleep and DDR/BCM voting are NOT done: read/log only, off by default |
| **Hardware ID** | `ACPI\PIPA0002` (`pep0-pipa0002.asl`) |
| **License** | MIT |

## Install and uninstall

Test-signed builds only (this repository ships no binaries): build it ([../../docs/BUILDING.md](../../docs/BUILDING.md)), test-sign, then from an elevated prompt `pnputil /add-driver pipapep.inf /install`. Uninstall: `pnputil /delete-driver <oemNN.inf> /uninstall` (find the name with `pnputil /enum-drivers`). It is boot-start: a reboot is needed.

## Registry parameters

`Parameters\PepMode` (bit table below), `Parameters\Enable`, and per-module switches (`TsCapMode`, `EpssMode`, `RpmhMode`, `Se6Enable`, `AdspMode`, `SleepM0`, `SlpStats`, `SlpQuiet`, `BcmMode`); see `pipapep.inf`. The INF sets every risky switch to 0 or leaves it absent (= off).

## Build flavours and the ADSP key

The default build has `ADSP_WR_ALLOWED 0`, `ADSP_TEST_KEY 0`, `ADSP_SVC_KEY 0`: the ADSP "pepif" write service is not compiled in. A special build exists only when someone passes a key from OUTSIDE git (msbuild `/p:AdspWrAllowed=1 /p:AdspSvcKey=0x...`); such a binary must never be published. This repository holds no key and no workflow here refers to a key secret.

## Rollback

`Parameters\Enable` = 0 makes `DriverEntry` return immediately; `PepMode` 0 is an inert stub. 

Offline rollback from Linux (Windows does not start): with the Windows partition mounted and a backup of the `SYSTEM` hive
(`Windows/System32/config/SYSTEM`) made first, set `Enable` to 0 in `ControlSet001\Services\pipapep\Parameters`
with `hivexregedit --merge` and a `.reg` file such as:

```
Windows Registry Editor Version 5.00

[\ControlSet001\Services\pipapep\Parameters]
"Enable"=dword:00000000
```

If that is not enough, set `Start` to 4 (disabled) under `ControlSet001\Services\pipapep` the same way. Do not write the hive
if it is dirty (unclean shutdown): boot Windows once or repair the volume first.

## Evidence

[docs/findings/pep.md](../../docs/findings/pep.md), [cpu-frequencies-epss](../../docs/findings/cpu-frequencies-epss.md), boot reports [d2a](../../docs/boot-reports/d2a.md), [d2b](../../docs/boot-reports/d2b.md), [install-25](../../docs/boot-reports/install-25.md), [p27a](../../docs/boot-reports/p27a.md), [epss-a](../../docs/boot-reports/epss-a.md)

---

## Details

KMDF Power Engine Plugin (PEP) for SM8250 on the Xiaomi Pad 6, registered with `PoFxRegisterPluginEx`. Boot-start
(StartType 0, group Base) so that registration happens before processor initialisation. Every feature is behind a
bit of `Parameters\PepMode` (read only in `DriverEntry`) or its own switch; `Parameters\Enable` = 0 makes
`DriverEntry` return immediately.

| PepMode bit | Stage |
|---|---|
| `0x00` | inert stub: no PoFx, no MMIO |
| `0x01` | V2: device PEP (DPM) with a whitelist (`\_SB.UCP0`); fixes Code 10 of the USB-C connector driver |
| `0x02` | R1: read-only EPSS (CPU frequency domains) |
| `0x04` | R2: read-only EPSS LUT and TSENS |
| `0x08` | E1: processor PEP (PPM) for CPU0..7, no P-states / idle states (`_LPI` from DSDT) |
| `0x10` | E2: P-states: writes only the LUT index (`+0x320`), only with R1+R2+E1 and a validated LUT/TSENS |

Safety: a "safe index" per domain is read before any write; any anomaly (TSENS unreadable, LUT check failed, PoFx
error, D0Exit, unload, system state change) latches fail-safe, restores the safe indices and stops all writes until reboot.
A stepped thermal limiter with hysteresis (`pepthr.h`) and optional TSENS cap (`peptscap.h`, `TsCapMode`), direct-EPSS
module (`pepepss.h`, `EpssMode`), cmd-db/RPMh reader (`rpmh_core.h`, `RpmhMode`), QUP0 SE6 UART service for Bluetooth
(`pipapep_se6.h`, `Se6Enable`) and Qualcomm PEP interfaces for Wi-Fi bring-up (`pipapep_qc.h`) are all off by default
(see `pipapep.inf`). Write paths that are not yet validated are compiled out (`TSC_CAP_ALLOWED 0`, `EPS_WR_ALLOWED 0`).

Diagnostics: `Pep_*`, `Se6_*`, `Rpmh_*`, `TsCap_*`, `Epss_*` values under the device's `Device Parameters` key;
`tools/rpmh_read.py` decodes the `Rpmh_*` values, `test/pep18read.py` the thermal ring.

Host tests (Linux, gcc/cc + Python 3): `bash test/run.sh` builds the pure-logic headers into host simulators
(`thrsim`, `tscapsim`, `rpmhtest`, `rpmhdrv`, `epsssim`, `sstsim`, `bcmsim`, `slp0sim`) and runs the mutant checks (`pepboth.py`, `epssmut.py`,
`tscapmut.py`, `adspmut.py`): every mutant must be caught. `tools/gen_se6_rcg.py` regenerates `se6_rcg_tbl.h`.

PPM structures and IDs were checked against `pepfx.h` from WDK 10.0.26100. cmd-db layout facts come from the public
Linux `drivers/soc/qcom/cmd-db.c`; no code was taken from it.

Comments in the 3.0.0.28+ sources are partly in Ukrainian and refer to `NOTES.md` sections; that internal log is not in this repository.
This tree is `sleep-m1-sprint` 5f86459 (the build CI run 50012098329) with only these changes: SPDX headers, one comment in `pipapep_adsp.h`
and two host-test fixture constants in `test/adspsim.c` / `test/adspmut.py` replaced by neutral values (neither affects the binary). The static
guards of that branch (`slp0guard.py`, `bcmguard.py`, `sstguard.py`) compare against git snapshots of earlier builds and are not part of this repository.
The host tests were not run again after these edits on the laptop that prepared them (no C compiler there).
