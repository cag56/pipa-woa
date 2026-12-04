# Boot D2-b: first start of `pipapep` 3.0.0.25 (2026-12-04)

**Verdict: PASS (all main criteria).**

## What this boot was

- **Image:** UEFI `D2`, the daily image without PCIe, started with `fastboot boot` from RAM. Nothing was flashed. Wi-Fi stayed disabled (`qcwlan` Start=4) for the whole boot.
- **Goal:** first start of `pipapep` 3.0.0.25 (build `0x30019`, the RPMh/cmd-db read module) with all new modes at 0 (off), and a 10-minute check that nothing changes compared with .22.
- **How:** step scripts k1 (first start checks), k2 (re-check after 10 minutes: touch, BT, repeated values), k9 (disable and `shutdown /s /t 0`). Logs were collected from Linux with a read-only mount and checked by an analyser script. This report is the analyser output, translated and with identifiers removed.

## PASS criteria

| Criterion | State | Why | Evidence |
|---|---|---|---|
| k1: first start of build .25 * | **PASS** | the step script itself reported PASS | k1 state file `STATE=PASS`; k1 log, line 12 |
| k2: 10 minutes, touch, BT, repeated values * | **PASS** | the step script itself reported PASS (after 703 s) | k2 state file `STATE=PASS`; k2 log, line 10 |
| k1: PEP values (.25, modes 0) * | **PASS** | all values as expected | `Pep_Build=0x30019`; `Pep_E2On=0x1`; `Pep_FailSafe=0x0`; `Pep_E2TryPend=0x0`; RPMh mode and reason values absent (modes off) |
| k2: PEP values after 10 minutes * | **PASS** | same values as k1 and as .22 | same values as k1 |
| Health the same as D2-a * | **PASS** | same as D2-a (build .22); only the network checks 7a and 7b fail, as there is no network on this image | k1 and k2: FAIL 7a, 7b only |
| Gate pass file (gate for the .27 build) * | **PASS** | present | `STATE=PASS` |
| No faults (WHEA, 41, 1001, 6008, dumps) * | **PASS** | no new WHEA, 41, 1001, 6008 events and no new dumps | 9378 System records before k1; 10 new, WHEA 0, 41/1001/6008: 0; dumps: 5 before, 4 after (none new) |
| Wi-Fi disabled (Start=4) * | **PASS** | Start=4 in the k9 run | k9 log: `4/0x4` |
| Clean shutdown through k9 * | **PASS** | clean shutdown present (1074/6006) | 1 k9 run before shutdown; after it: 9 records, 1074/6006: 2 |

Missing evidence: none.

## Facts (do not affect the verdict)

- Charge at k1: 74 %.
- **[maintainer]** Touch, scrolling and Bluetooth headphones worked.
- The final summary line printed by the test kit wrongly said "next start 22". This is a reporting bug in the kit: the install status script confirmed that the next start is 3.0.0.25. It is being fixed before the next boot; it does not affect any criterion above.
