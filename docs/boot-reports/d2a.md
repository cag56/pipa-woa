# Boot D2-a: PEP baseline and charger snapshot (2026-12-04)

**Verdict: PASS (all main criteria).**

## What this boot was

- **Image:** UEFI `D2`, the daily image without the PCIe0/Wi-Fi bring-up, started with `fastboot boot` from RAM. Nothing was flashed. Wi-Fi stayed disabled (`qcwlan` Start=4) for the whole boot.
- **Goal:** a read-only baseline on the working PEP (`pipapep` 3.0.0.22) before any new PEP build is installed, plus the **A0** charger snapshot: 47 PMIC charger registers read through the Qualcomm PMIC IOCTL (read IOCTL only) in three planned cable states (1: PC USB port, 2: no cable, 3: wall charger). No PC was available, so states 1 and 2 were both taken without a cable; state 3 is the Xiaomi wall charger.
- **Planned but not run in this boot:** installing `pipapep` 3.0.0.25. It was moved to a later boot; the analyser reports it as INFO, not as a failure.
- **How:** step scripts k1 (checks on the .22 build), A0 (snapshot), k9 (disable and `shutdown /s /t 0`). Logs were collected afterwards from Linux with a read-only mount and checked by an analyser script. This report is the analyser output, translated and with identifiers removed.

## PASS criteria

PASS only when every main criterion (marked *) is PASS. One FAIL makes the boot FAIL. Missing evidence makes it INCOMPLETE.

| Criterion | State | Why | Evidence |
|---|---|---|---|
| k1: checks on build .22 * | **PASS** | the step script itself reported PASS | k1 state file `STATE=PASS`; k1 log, line 11 |
| k1: PEP values (.22, E2 on, no fail-safe) * | **PASS** | all values as expected | `Pep_Build=0x30016`; `Pep_E2On=0x1`; `Pep_FailSafe=0x0`; `Pep_E2TryPend=0x0` |
| A0 (three cable states) * | **PASS** | PMIC revision OK, `END rc=0`, no ALARM and no ERR | A0 state `DONE`; state 1: 63 lines, plug 0; state 2: 64 lines, plug 0; state 3: 44 lines, plug 1 |
| install-25 * | **INFO** | not run in this boot (moved to the follow-up boot, see [install-25](install-25.md)) | install state file |
| No faults (WHEA, 41, 1001, 6008, dumps) * | **PASS** | no new WHEA, 41, 1001, 6008 events and no new dumps | 9013 System records before k1; 20 new, WHEA 0, 41/1001/6008: 0; dumps: 5 before, 4 after (none new) |
| Wi-Fi disabled (Start=4) * | **PASS** | Start=4 in every k9 run | k9 logs: `4/0x4`, `4/0x4` |
| Clean shutdown through k9 * | **PASS** | clean shutdown present (1074/6006) | 2 k9 runs before shutdown; after the last k9: 10 records, 1074/6006: 2 |

Missing evidence: none.

## Facts (do not affect the verdict)

- Charge at k1: 63 to 65 % across the k1 runs.
- "plug 0" in A0 states 1 and 2 matches "no cable" (no PC was available for state 1); "plug 1" in state 3 is the wall charger. The A0 analysis (see [findings/charging-900ma.md](../findings/charging-900ma.md)) interprets the three states.
