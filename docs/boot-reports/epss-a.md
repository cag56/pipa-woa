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

Log-only analysis of the CPU frequencies seen in this boot (EPSS mode 1, `pipapep` 3.0.0.27, frequency set by the driver's own performance path: Windows requests a state, the PEP writes the LUT index). Details and the list of what to collect next time: [cpu-frequencies-epss](../findings/cpu-frequencies-epss.md).

### EPSS LUT per cluster

All rows are visible to Windows as P-states. The LUT was identical in every snapshot of the boot.

| Cluster | Cores | Rows | Frequency range | Notes |
|---|---|---|---|---|
| silver | 4x A55 | 17 | 300 - 1804.8 MHz | |
| gold | 3x A77 | 18 | 710.4 - 2419.2 MHz | |
| prime | 1x A77 | 21 | 844.8 - 3187.2 MHz | row 20 is the boost row (1080 mV) |

### Real frequencies

Measured by sampling the post-limiter frequency once per second (772 samples in total). The distribution has two levels per cluster: a "low" level and the maximum. Middle rows never occurred.

| Cluster | "Low" level | Maximum |
|---|---|---|
| silver | 1516.8 MHz (about 57 % of the time), 403.2 MHz (12-20 %) | 1804.8 MHz |
| gold | 1171.2 MHz (67-72 %) | 2419.2 MHz |
| prime | 1516.8 MHz (66-78 %) | 3187.2 MHz |

Every cluster reaches its maximum (shares of time at the maximum, first 308 s / next 464 s window "k5 to k6": silver 21 % / 12 %, gold 28 % / 24 %, prime 16 % / 4 %). The load in that window was light and interactive (browser, local video, scrolling), not an all-core stress test, and there was no clean idle period.

### What limits the frequency

- **Windows policy.** The low level is a Windows request, not a hardware limit (the limit-management counter for gold is 0). Which exact power-scheme setting causes it is not visible in the logs [guess: a "jump straight to maximum" ramp-up policy plus a minimum state of about 48 % for the performance class].
- **PEP.** It carries out the requests as they are: no ceiling (all caps open), fail-safe not active.
- **LMh (hardware limiter).** It only trimmed the prime boost, 3187.2 down to 2841.6 MHz, for 108 s in total. This is not temperature: 44 of those 108 s were below 60 C, and the lowest temperature under LMh was 45.9 C [guess: a current/power limit or a condition of the boost row, which is the only one with a reduced core count].
- **Thermal.** The thermal limiter never intervened: maximum 78.3 C, 0 activations.

### Conclusion

EPSS modes B2 and C will not make the device faster: their target rows (1516.8 / 1670.4 / 1747.2 MHz) are below the peaks the current path already reaches, and with the current path active they do not write at all. The next step is read-only: read the Windows power scheme and add a log of the desired states to the driver. Expected gain in peak speed: about 0. The potential is in energy at idle [guess].
