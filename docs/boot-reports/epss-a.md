# Boot EPSS A: log-only EPSS module of `pipapep` 3.0.0.27 (2026-12-04)

**Verdict: PASS (all main criteria).**

## What this boot was

- **Image:** UEFI `D2`, the daily image without PCIe, started with `fastboot boot` from RAM. Nothing was flashed. Wi-Fi stayed disabled (`qcwlan` Start=4) for the whole run.
- **Goal:** with `pipapep` 3.0.0.27 (build `0x3001b`) already installed, take a read-only charger and thermal snapshot, make one change (`EpssMode=1`, the log-only EPSS module, no hardware writes) and check that the driver runs it cleanly under load.
- **How:** two starts in one session, step scripts k1 to k7 and k9 (disable and `shutdown /s /t 0`). Logs were collected from Linux with a read-only mount and checked by an analyser script. This report is the analyser output, translated and with identifiers removed.

## Part 1: snapshot, then one change (all modes 0)

- **k1:** `pipapep` 3.0.0.27 with all modes 0. Values as expected: `Pep_Build=0x3001b`, `Pep_E2On=0x1`, `Pep_FailSafe=0x0`, `Epss_Mode=0x0`, `Epss_Why=0x1`, `TsCap_Mode=0x0`; the switches under `Parameters` are all 0 and the pending, auto-kill and key values are absent.
- **k2, read-only charger snapshot (A0), Xiaomi charger plugged before boot:** identical to the earlier D2-a snapshot. USB3 900 mA software override by the Qualcomm battery driver, adapter detected as DCP, Rp-3.0A, float 4.32 V. Nothing was written.
- **JEITA (read-only values):** SMB5 JEITA and the battery-interface temperature protection are enabled in hardware; the soft and hard hot/cold thresholds are non-zero.
- **k3, battery temperature:** read through the Windows Battery class IOCTL (no WMI): 31 °C, equal to the fuel gauge, 31 °C (difference 0.0, limit 3 °C).
- **k4, the only change of the boot:** `EpssMode=1`. No pending marker, no auto-kill value, no key.

## Part 2: first start with `EpssMode=1`

- **k5:** the driver runs EPSS mode 1: `Epss_Mode=0x1`, `Epss_Why=0x2`, `Epss_Kill=0x0`, `Epss_PendOn=0x0`, write counter 0, `Pep_E2TryPend=0x0`, `TsCap_Mode=0x0`.
- **k6:** at least 5 minutes of load (browser, scrolling, local video). Same values as k5. **[maintainer]** the system stayed smooth, no hangs.
- **Module tick counter:** 308 at k5, 772 at k6 (+464 over 464 s), so the module was alive for the whole load.
- **k7:** `EpssMode` set back to 0 live and confirmed: `Epss_Mode=0x0`, `Epss_Why=0x1`, `Parameters` back to 0.

## PASS criteria

| Criterion | State | Why |
|---|---|---|
| Gate pass file (.27 A) * | **PASS** | present |
| Part 1, k1: .27 with modes 0, `Parameters` snapshot * | **PASS** | the step script itself reported PASS |
| Part 1, k2: A0 charger snapshot (read-only) | **PASS** | the step script itself reported PASS |
| Part 1, k3: Battery class temperature | **PASS** | the step script itself reported PASS |
| Part 1, k4: `EpssMode=1`, the one change of the boot * | **PASS** | the step script itself reported PASS |
| Part 2, k5: first start with `EpssMode=1` * | **PASS** | the step script itself reported PASS |
| Part 2, k6: 5 minutes of load * | **PASS** | the step script itself reported PASS |
| Part 2, k7: `EpssMode` 0 live * | **PASS** | the step script itself reported PASS |
| k1: PEP values (.27, modes 0) * | **PASS** | all values as expected |
| k1: `Parameters` switches (all 0, no key) * | **PASS** | all values as expected |
| k4: `EpssMode` 1, no pending / auto-kill / key * | **PASS** | all values as expected |
| k5: EPSS A active (mode 1, Why 2, no writes, no pending) * | **PASS** | all values as expected |
| k6: same after load * | **PASS** | all values as expected |
| k7: mode 0, Why 1 after `EpssMode` 0 * | **PASS** | all values as expected |
| Tick counter grows between k5 and k6 * | **PASS** | 308 to 772, +464 |
| Health the same as D2-a * | **PASS** | only the network checks 7a and 7b fail, as there is no network on this image |
| No faults (WHEA, 41, 1001, 6008, dumps) since k1 * | **PASS** | 0 new WHEA / 41 / 1001 / 6008; dumps: 5 before, 4 after (none new) |
| Wi-Fi disabled (Start=4) * | **PASS** | Start=4 in every k9 run |
| Clean shutdown through k9 (both parts) * | **PASS** | clean shutdowns present (1074/6006), two of them |

Informational (do not affect the verdict): charger snapshot equals the D2-a state; JEITA on with non-zero thresholds; battery temperature matches the fuel gauge.

Missing evidence: none.

## Frequency analysis

To be published after the analysis.
