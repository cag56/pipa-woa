# Boot 6: Wi-Fi stability test (2026-12-04)

**Verdict: PASS (11 of 11 criteria).**

## What this boot was

- **Image:** UEFI `win-r13` (D2 plus `PipaPcieDxe` r13), started with `fastboot boot` from RAM. Nothing was flashed.
- **Goal:** the first long Wi-Fi session in Windows. The `qcwlan6800` 1.0.2160 driver had already worked for about 7 minutes in boot 5; boot 6 had to keep it running for at least 60 minutes and then return the service to its safe state (Start=4, disabled) before a clean shutdown.
- **How:** a fixed set of step scripts, k1 to k9, from the boot 6 test plan: baseline and gates (charge, cable, SMMU mapping and BDF table present), enabling the Wi-Fi driver, a timed stability run with a heartbeat file and a periodic HTTP probe, periodic driver checks, then disable and `shutdown /s /t 0`. Logs were collected afterwards from Linux with a read-only mount and checked by an analyser script. This report is the analyser output, translated and with identifiers removed.

## PASS criteria (from the test plan)

PASS only when every criterion is PASS. One FAIL makes the boot FAIL. Missing evidence makes it INCOMPLETE.

1. Run time at least 60 minutes, measured from the start of the timed run (k4) to the shutdown step (k9).
2. No heartbeat gap longer than 5 s.
3. At least 95 % of the HTTP probes return code 200 with the expected 22-byte body.
4. No WHEA events and no new crash dumps.
5. Clean shutdown through k9 with the `qcwlan` service at Start=4.

## Criteria

| Criterion | State | Why | Evidence |
|---|---|---|---|
| Heartbeat without gaps > 5 s | **PASS** | 1933 lines, largest gap 2.27 s | heartbeat file `hb-<boot>.txt`, line 22 |
| Run time ≥ 60 min (from "k4 OK" to k9) | **PASS** | 1:02:17 | k4 log, line 20; k9 log, line 1 |
| Network: ≥ 95 % of probes `code 200 bytes 22` | **PASS** | 127 of 127 = 100.0 %; no failures; covered 1:03:26 | `net-<boot>.txt`, lines 1 to 127 |
| No WHEA | **PASS** | WHEA-Logger: 0 events in this boot | System.evtx, records 8610 to 8781 |
| No new dumps | **PASS** | none new (4 in the k1 baseline list, 4 at the end) | dump lists at k1, at the end, and from Linux |
| Driver RUNNING throughout | **PASS** | 4 check rounds, all RUNNING, longest interval between rounds 0:20:09; the Wi-Fi device (`DEV_1101`) is not in the end-of-run problem list | k7 log, lines 3, 5, 9, 11 |
| Cable and charge | **PASS** | 127 battery lines, charge 32 to 33 %, 0 lines without cable; no limit crossed | battery log, lines 1038 and 1164 |
| No STOP | **PASS** | 10 step logs in this boot, none with STOP | logs of k1, k2, k3, k4, guard, k5, k6, k7 |
| Wi-Fi and gates | **PASS** | WLAN-AutoConfig 8001 (connected): 1 in this boot; SMMU gate `RESULT=OK`; BDF table gate `BDF_OK` | WLAN-AutoConfig Operational log, record 27; SMMU gate file, line 4; BDF gate file, line 5 |
| Start=4 confirmed twice in k9 | **PASS** | k9 read Start=4 twice; offline SYSTEM hive: Start=4, sequence numbers equal (hive clean) | k9 log, lines 4 and 10; SYSTEM hive |
| Clean shutdown through k9 | **PASS** | `shutdown /s /t 0` in k9, followed by event 6006 | k9 log, line 11; System.evtx record 8773 (6006) |

Missing evidence: none.

## Facts (do not affect the verdict)

| Fact | Value | Evidence |
|---|---|---|
| Battery log | contains zero bytes (file damaged at the end); the lines used above are intact | – |
| Time zone | UTC+2, from the logs | – |
| Clock jump | the Windows clock jumped forward by 52188 s when time sync corrected it after the network came up | System.evtx record 8708 |
| This boot in the System log | records 8610 to 8781, 172 events; no later boot in the log | System.evtx record 8610 |
| Heartbeat | 1933 lines, 1:06:05 in total, largest gap 2.27 s, 1 clock jump removed from the gap calculation | `hb-<boot>.txt` lines 1, 22, 1933 |
| WHEA in the whole System log | 0 | System.evtx |
| Dumps | 4 at k1, 4 at k9, 4 seen from Linux | – |
| k7 rounds | 4; cable present in all; charge 33 %, 32 %, 32 %, 32 % | k7 log, lines 3, 5, 9, 11 |
| Service Control Manager events for `qcwlan` | none | – |
| Kernel-Power 105 | AC online = 1 | System.evtx record 8698 |
| 30-minute safety shutdown timer | cancelled by k7 as planned | k7 log, line 6; System.evtx record 8761 (User32 1075, cancel) |
| `qcwlan` Start in the SYSTEM hive | 4, hive sequence numbers equal | SYSTEM hive |
| Shutdown events | 1074 × 2, 6006 × 1; no 41/6008/bugcheck afterwards (no later boot in the log) | System.evtx records 8703 (1074), 8771 (1074), 8773 (6006) |
| WLAN-AutoConfig | 18 events: 8000 (attempt) × 1, 8001 (connected) × 1, 11000 × 1, 11001 × 1, 11004 (security stop) × 4, 11005 (security OK) × 5, 11010 × 5 | WLAN-AutoConfig Operational log, record 27 (8001) |
| NCSI | Wi-Fi capability 0 → 2 (Internet) | NCSI Operational log, record 73 |
| Kernel-PnP events for `DEV_1101` | none | – |
| PCI interrupts (resource map) | the Wi-Fi function got MSI, 16 messages, flags 0x3 | resource map export |
| SMMU gate file | OK, written in this boot | SMMU gate file |
| BDF gate file | BDF_OK, written in this boot | BDF gate file |
| setupapi: installs of `DEV_1101` | 1 (from boot 5) | setupapi.dev.log |
| ETW trace (counters only) | Kernel-PnP 18231, NDIS 306, PCI 2 events; 3794.6 s covered; 0 events and 0 buffers lost | trace.etl |
| ETW limits | the trace was not decoded (no `tracerpt` on Linux); the parser only counts events per provider. Does not affect the verdict | – |
| SHA256SUMS of the collected set | 65 lines, 0 mismatches or missing | – |
