# Boot 7: Wi-Fi enabled in one step (2026-12-04)

**Verdict: PASS by maintainer decision.** The analyser reported **FAIL** on one criterion (duration) and **INCOMPLETE** on another (network coverage), both for the same reason: the test lasted 21 minutes instead of the 30 required by the test plan. The maintainer deliberately shortened the run, because 60 minutes of stable Wi-Fi had already been proven in [boot 6](boot6.md). All other criteria passed.

## What this boot was

- **Image:** UEFI `win-r13`, started with `fastboot boot` from RAM. Nothing was flashed.
- **Goal:** replace the manual per-session enable of the Wi-Fi driver with a single step, `wifi-on`, that checks both gates (SMMU route and BDF table), enables the `qcwlan` service for a short window, lets a guard return it to Start=4, and then runs a short stability session.
- **Result of the gates:** `BDF_OK`, SMMU marker OK (context bank 4), `qcwlan` RUNNING, Start back to 4 on disk, guard return code 0.
- **How:** step scripts k1 to k9 plus `wifi-on` and the guard. Logs were collected from Linux with a read-only mount and checked by an analyser script. This report is the analyser output with identifiers removed, plus the maintainer's decision.

## Criteria (from the test plan)

| Criterion | State | Why | Evidence |
|---|---|---|---|
| Heartbeat without gaps > 5 s | **PASS** | 701 lines, largest gap 2.22 s | heartbeat file |
| Run time ≥ 30 min (from "wifi-on OK" to k9) | **FAIL (analyser)** | 0:21:23; shortened on purpose, see verdict | wifi-on log, k9 log |
| Network: ≥ 95 % of probes `code 200 bytes 22` | **INCOMPLETE (analyser)** | 39 of 40 = 97.5 %; 1 failed probe (the first minute); covered 0:19:41, less than the required 30 min | network probe file |
| No WHEA | **PASS** | 0 events in this boot | System.evtx |
| No new dumps | **PASS** | none new (4 in the k1 baseline list) | dump lists |
| Driver RUNNING throughout | **PASS** | 2 check rounds, both RUNNING, longest interval 0:11:38; the Wi-Fi device (`DEV_1101`) is not in the end-of-run problem list | k7 log |
| Cable and charge | **PASS** | 45 battery lines, charge 66 to 67 %, no line without cable | battery log |
| No STOP | **PASS** | no step log with STOP | step logs |
| Wi-Fi and gates | **PASS** | WLAN-AutoConfig 8001 (connected): 1; SMMU gate `RESULT=OK`; BDF gate `BDF_OK` | WLAN-AutoConfig log, gate files |
| Start=4 confirmed twice in k9 | **PASS** | k9 read Start=4 twice; offline SYSTEM hive: Start=4, sequence numbers equal | k9 log, SYSTEM hive |
| Clean shutdown through k9 | **PASS** | `shutdown /s /t 0` in k9, followed by event 6006 | k9 log, System.evtx |
| `wifi-on`: one attempt, order, guard | **PASS** | one attempt, 11 steps in the planned order, Start=3 window 7.9 s, state DONE, guard RC0 | wifi-on log, guard log |

Missing evidence: none.

## Facts (do not affect the verdict)

| Fact | Value |
|---|---|
| Time zone | UTC+2, from the logs |
| Clock jump | the Windows clock jumped forward by 4832 s when the network connected (Windows time sync; the RTC was behind) |
| This boot in the System log | 128 events; no later boot in the log |
| Heartbeat | 701 lines, 0:24:00 in total, largest gap 2.22 s, 1 clock jump removed from the gap calculation |
| WHEA in the whole System log | 0 |
| Dumps | 4 at k1, 4 at k9, 4 seen from Linux |
| k7 rounds | 2; cable present in both; charge 66 %, 67 % |
| Service Control Manager events for `qcwlan` | none |
| 30-minute safety shutdown timer | cancelled by k7 as planned |
| Shutdown events | 1074 × 2, 6006 × 1; no 41/6008/bugcheck (no later boot in the log) |
| WLAN-AutoConfig | 6 events: 8000 (attempt) × 1, 8001 (connected) × 1, 11000, 11001, 11005 (security OK), 11010 × 1 each |
| NCSI | Wi-Fi capability 0 → 2 (Internet) |
| Kernel-PnP events for `DEV_1101` | none |
| PCI interrupts | the Wi-Fi function got MSI, 16 messages, flags 0x3 |
| ETW trace | none in this boot (the trace step was not run) |
| `SHA256SUMS` of the collected set | 79 lines, 0 mismatches or missing |

## Maintainer observation

Bluetooth A2DP headphones were connected together with Wi-Fi, with video playing, from 18:53 to 19:05 (local time). No machine log backs this up.
