# Bluetooth on a cold boot: the UART-open race with our PEP

pipapep source is not published yet; see the README.

Status: root cause identified from logs (2026-12-01); a scheduled-task workaround is in use; the clean fix is designed but not shipped.

## Summary

- Bluetooth on pipa is a QCA6390 (WCN) radio attached to UART QUP0 SE6 (`\_SB.UAR7`). The Qualcomm stack is `qcbtfmuart` (HCI transport) on top of `qcuart` (GENI UART).
- On a cold boot Bluetooth does not come up. It fails **before a single byte reaches the chip**: `qcbtfmuart` opens the UART in `FdoDevPrepareHardware` and gets `STATUS_DEVICE_NOT_READY` (0xC00000A3). PnP does not retry, so the BT device stays in a failed-start state with no radio child.
- 0xC00000A3 is returned by **our own PEP** (`pipapep`, see [pep.md](./pep.md)). The PEP refuses the UART power-control request (`PoFxPowerControl`) until its anti-boot-loop counter has been flushed to disk ("durable"). Durability arrives ~15.8 s after kernel start (28.9 s on one boot); `qcbtfmuart` opens the port 0.5-3 s earlier. Score on logged boots: 3 out of 3 lost.
- A single `pnputil /restart-device` on the BT device after the PEP is durable always works. The workaround (`bt-coldfix`) does exactly that from a boot-triggered scheduled task, only if the radio child is missing.
- Once up, BT works well: 3 Mbaud host link, A2DP audio without stutter, range >5 m on the D2 UEFI image (about 1 m before the L16A rail was enabled).

## Background

- QCA6390 is a combo Wi-Fi/BT chip. BT_EN is GPIO21, WLAN_EN is GPIO20. On pipa nothing in the stock Windows package (built for SC8180X) powers BT up, so our PEP does it: it raises BT_EN once per boot (500 ms low, then high), votes the SE6 clocks, sets the clock rate table row, and muxes GPIO16-19 to QUP6.
- The PEP protects every hardware-touching stage with a boot-loop guard: before the first risky write it increments a counter (`Se6_Tries`) in the registry and only proceeds once `ZwFlushKey` has actually reached disk. A crash during that stage is then detected on the next boot and the stage is skipped. Until the flush succeeds, power-control requests for UAR7 are refused with 0xC00000A3.
- The stock INF expects 3.2 Mbaud; the PEP rate table and `qcuart` divider (fixed /32, 16x oversampling) give exactly 3,000,000 baud from a 48 MHz SE clock (table index 9). 115200 baud uses 3.6864 MHz (index 2).

## Evidence (2026-12-01, read-only analysis of boot logs)

Sources: `System.evtx`, the BT driver text log (`btlog.log`, debug level raised), the PEP event ring (64 entries in `Device Parameters`, timestamped with `KeQueryInterruptTime`), offline copies of the SYSTEM hive.

Cold boot timeline (times relative to kernel start; fast startup disabled, `BootType=0`):

| Time | Source | Event |
|---|---|---|
| <= +15.38 s | PEP ring | power-control requests idx 0/1 from `qcuart` refused with 0xC00000A3 ("not durable"); 49 refusals counted (`Se6_PcNotDur=0x31`) |
| ~+15.3 s | btlog | `FdoOpenDevice: Failed to open FDO I/O target, error:C00000A3` then `FdoDevPrepareHardware: status:C00000A3`, `DriverCleanup` |
| +15.863 s | PEP ring | durable reached (`Se6_DurMs=0x3DF7`); deferred PREPARE runs late (`Se6_PrepLate=1`): clock on, rate index 2 |
| +16.36 / +16.47 s | PEP ring | BT_EN phase 1 / 2: pin high, ready |
| +295.88 s | PEP ring | manual `pnputil /restart-device`: power control OK, rate index 2 |
| +296.37 s | PEP ring | rate index 9 (48 MHz) OK: host switched to 3 Mbaud |
| +297 s | System `BthMini 18` | radio started |

Durability vs. driver open across all saved hives:

| Boot | `Se6_DurMs` | refusals (`PcNotDur`) | late PREPARE |
|---|---|---|---|
| staged BT boots (BT enabled late by scripts) | 12.7-15.8 s | 0 | no |
| boot with full BT logs, 115200 baud | 28.86 s | 49 | yes |
| cold boot above | 15.86 s | 49 | yes |

Hypotheses tested:

| Hypothesis | Verdict |
|---|---|
| BT_EN race (chip not stable yet) | confirmed in a different form: the race is "PEP durable gate vs. `qcbtfmuart` start", and the failure is at port open, before BT_EN matters |
| 3 Mbaud switch (`FC48` vendor command, 150 ms timing) | refuted: the same failure at 115200, and `FC48` is only sent inside FwInit, which never ran |
| In-band sleep (IBS) before the PDO exists | refuted: IBS is enabled after FwInit |
| Debug logging changes timing | refuted as a cause: boots with full logging failed identically |
| USB selective suspend / fast startup | not applicable (UART device; `HiberbootEnabled=0`) |

The source of 0xC00000A3 is inferred, not traced instruction by instruction: neither `qcuart` nor `qcbtfmuart` produces that code itself; `qcbtfmuart` logs whatever the WDF I/O-target open returned, and on an earlier boot the same log line carried 0xC0000001, which is exactly what the PEP returned for a rejected rate at the time. The open path in `qcuart` issues power-control idx 0 and the cleanup issues idx 1, which matches the 0/1 pairs in the PEP ring.

## What we did

1. **Workaround `bt-coldfix` (in use).** A scheduled task (boot trigger +45 s, SYSTEM, allowed on battery, 10 min limit; created from XML because `schtasks /sc onstart` defaults to "do not start on battery"):
   - waits up to 120 s for the PEP to report BT_EN raised (`Se6_BtEn=2`);
   - asks `pnputil /enum-devices /relations` whether the BT device already has its `QCA_SHB\UART_H4` radio child; if yes, does nothing; if no, waits 20 s and checks again;
   - copies `btlog.log` and exports the PEP ring first (a restart recreates the log), then performs **one** `pnputil /restart-device` and records `RESULT OK/FAIL`.
   - Only `reg`, `pnputil`, `findstr` and `ping` are used: no WMI (see the battery WMI trap in [pep.md](./pep.md)).
2. **Why a single restart is safe at 3 Mbaud.** After a failed cold start the chip has received nothing and sits in ROM at 115200, so the restart goes 115200 -> EDL -> `FC48` -> 3 Mbaud -> patch download (1.18 s at 3 Mbaud vs ~20 s at 115200). A restart is **unsafe** only when the radio is already running at 3 Mbaud: the driver starts again at 115200, the chip does not answer, and BT is gone until reboot (no BSOD). Hence the "no child" condition and the single attempt.
3. **3 Mbaud online.** Two registry values (`BaudRate=3000000`, `DefaultBaudRate=115200`) plus a device restart; no `AllowHighRates`, no reboot. Measured: headphones play without stutter.
4. **Range.** On UEFI image C BT range was about 1 m. NVM TX-power tags in the Windows NVM are byte-identical to the stock Xiaomi NVM, so NVM was ruled out. The likely cause was the L16A 3.0 V rail (`vddasd`, antenna-switch supply in Linux DT) being off under Windows. Image D2 adds `PipaVregDxe`, which votes L16A through the UEFI RPMh protocol before boot; on D2 the maintainer observed range >5 m. The rail state was not read back from Windows, so the causal link is strong but inferred.

## What failed and why

- **Waiting inside the PEP callback.** Version 3.0.0.22 r1 made the UAR7 power-control request wait (at PASSIVE level) for durability. It was compiled out in r2 after review: `PEP_POWER_CONTROL_REQUEST` has no pending/asynchronous completion, so a wait blocks a PnP thread for up to ~30 s on an unproven path.
- **Making the stage durable earlier.** The `ZwFlushKey` in `DriverEntry` never becomes durable on these boots (`Se6_TriesPend=1` in every hive); the timer flush only succeeds 15.8-28.9 s in. Variants that skip the flush, use a UEFI variable, or trust "previous boot was clean" were rejected because they remove the guard exactly in the riskiest window (first hardware write) or touch NVRAM.
- **Latching the request and applying it later** was rejected: `qcuart` touches UART registers right after open; with the clock still off that is an SError (bugcheck 0x124), as seen on an earlier boot.
- **Side lesson, `hci-reset.ps1`.** An early HCI_Reset test script failed at `CreateFileW` before sending anything: in Windows PowerShell 5.1 the literal `0xC0000000` (GENERIC_READ|GENERIC_WRITE) is an `Int32` (-1073741824) and does not convert to the `uint` parameter. The P/Invoke was moved into C# (`Add-Type`) with `0x80000000u`/`0x40000000u` constants and the script got a PowerShell 5.1 CI job. Details: [ps51-tickcount64.md](./ps51-tickcount64.md).

## Clean-fix candidates (not implemented)

| Variant | Change | Risk |
|---|---|---|
| V1 (preferred) | `_DEP` of the BT node on a dummy device bound to a tiny UMDF driver, so BT starts only once user mode (and therefore the PEP flush) is up | low: failure means "no BT", not a bugcheck; but a `_DEP` on a node with no driver blocks BT forever |
| V2 | BT `_STA` follows a readiness flag + `AcpiNotify` from the PEP | medium: new PoFx path, AML MMIO read |
| V3 | binary patch of the BT driver | not recommended (re-signing, no registry knob exists) |
| V4 | AML wait loop in `_PS0` | not recommended: blocks the ACPI thread and does not order the failing request |

`bt-coldfix` stays until a clean variant passes three consecutive cold boots.

## Open questions

- Three consecutive cold-boot successes with `bt-coldfix` have not yet been recorded.
- IBS (in-band sleep) and music sessions longer than 30 minutes are untested.
- Who issues the 49 power-control pairs in ~0.1 s (one is `qcbtfmuart`; the rest are presumably other COM-port clients) is unknown.
- Which registry value really controls the BT snoop log (`BtSnoopHciEnabled=0` does not stop it).
- The L16A rail state under Windows has not been read back; the range improvement on D2 is an observation, not a measurement.

Related: [pep.md](./pep.md), [ps51-tickcount64.md](./ps51-tickcount64.md).
