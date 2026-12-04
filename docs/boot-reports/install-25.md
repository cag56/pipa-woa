# Install 25: `pipapep` 3.0.0.25 installed (2026-12-04)

**Verdict: PASS (all main criteria).**

## What this boot was

- **Image:** UEFI `D2`, the daily image without PCIe, started with `fastboot boot` from RAM. Nothing was flashed. Wi-Fi stayed disabled (`qcwlan` Start=4) for the whole boot.
- **Goal:** check the working PEP (`pipapep` 3.0.0.22) once more, take the read-only charger snapshot again, and then install `pipapep` 3.0.0.25 with the reviewed install script. The new build only takes effect at the next start.
- **How:** step scripts k1 (checks on the .22 build), A0 (read-only charger snapshot), install-25, k9 (disable and `shutdown /s /t 0`). Logs were collected from Linux with a read-only mount and checked by an analyser script. This report is the analyser output, translated and with identifiers removed.

## PASS criteria

PASS only when every main criterion (marked *) is PASS. One FAIL makes the boot FAIL. Missing evidence makes it INCOMPLETE.

| Criterion | State | Why | Evidence |
|---|---|---|---|
| k1: checks on build .22 * | **PASS** | the step script itself reported PASS | k1 state file `STATE=PASS`; k1 log, line 10 |
| k1: PEP values (.22, E2 on, no fail-safe) * | **PASS** | all values as expected | `Pep_Build=0x30016`; `Pep_E2On=0x1`; `Pep_FailSafe=0x0`; `Pep_E2TryPend=0x0` |
| A0 (three cable states) * | **PASS** | PMIC revision OK, `END rc=0`, no ALARM and no ERR | A0 state `DONE`; state 1: 63 lines, plug 0; state 2: 64 lines, plug 0; state 3: 44 lines, plug 1 |
| install-25 * | **PASS** | exit code 0; the install log proves the installation | install state file `RC0`; install log has the OK line; `pnputil` code 3010 (reboot needed) |
| No faults (WHEA, 41, 1001, 6008, dumps) * | **PASS** | no new WHEA, 41, 1001, 6008 events and no new dumps | 9269 System records before k1; 9 new, WHEA 0, 41/1001/6008: 0; dumps: 5 before, 4 after (none new) |
| Wi-Fi disabled (Start=4) * | **PASS** | Start=4 in every k9 run | k9 logs: `4/0x4`, `4/0x4`, `4/0x4` |
| Clean shutdown through k9 * | **PASS** | clean shutdown present (1074/6006) | 3 k9 runs before shutdown; after the last k9: 9 records, 1074/6006: 2 |

Missing evidence: none.

## Facts (do not affect the verdict)

- Charge at k1: 63 to 70 %; at k3: 70 %.
- `pnputil` code 3010 is the normal "reboot required" result: the .25 build starts at the next boot (see [d2b.md](d2b.md)).
