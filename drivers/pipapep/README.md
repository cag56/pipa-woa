# pipapep 3.0.0.27 (Power Engine Plugin, ACPI\PIPA0002)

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
(`thrsim`, `tscapsim`, `rpmhtest`, `rpmhdrv`, `epsssim`) and runs the mutant checks (`pepboth.py`, `epssmut.py`,
`tscapmut.py`): every mutant must be caught. `tools/gen_se6_rcg.py` regenerates `se6_rcg_tbl.h`.

PPM structures and IDs were checked against `pepfx.h` from WDK 10.0.26100. cmd-db layout facts come from the public
Linux `drivers/soc/qcom/cmd-db.c`; no code was taken from it.
