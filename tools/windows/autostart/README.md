# Wi-Fi and Bluetooth autostart (Windows side)

Batch scripts that bring Bluetooth and Wi-Fi up by themselves on the Xiaomi Pad 6 after a cold start, instead of
manual steps. Results and open issues: [docs/boot-reports/radio-autostart.md](../../../docs/boot-reports/radio-autostart.md).
License: MIT (see the top-level LICENSE). These are test scripts for one device, not an installer for others: they
expect the folder `C:\pipa\auto`, helper scripts in `C:\pipa\s9` (`common.cmd`, `guard.cmd`, the maintainer's common helpers and guard; not published) and the
Qualcomm drivers (not included). They are plain ASCII with CRLF line ends, no WMI.

## What runs

`radio-auto.cmd` runs as the scheduled task `\pipa\radio-auto` (SYSTEM, 20 s after Windows starts; definition in
`radio-auto-task.xml`). Order: switch files and the `DISABLED` file, the failure counter, the check that the previous
boot with autostart ended cleanly, then the Bluetooth branch, then the Wi-Fi branch.

## Conditions

- **Bluetooth** is started after the PEP is ready (the cold-boot race workaround).
- **Wi-Fi** is started only when the SMMU read-back result of this boot is OK and the BDF-to-SID marker (`BDF_OK`) of
  this boot is present, i.e. only on the `win-r13` image. Otherwise the branch is skipped and the driver stays disabled.
- An unclean previous boot with autostart (events 41, 6008, 1001, a WHEA error, a new dump, no clean shutdown event) or
  too many failures writes the file `DISABLED`: the autostart then does nothing until `rearm.cmd REARM` is run by hand.
- The driver start type on disk is always 4 (disabled); the task enables it for the running boot only.

## Switches

| File in `C:\pipa\auto` | Effect |
|---|---|
| `OFF` | everything off (Bluetooth and Wi-Fi) |
| `WIFI_OFF` | Wi-Fi off only (default after install, `k1`); the Bluetooth branch still runs |
| `DISABLED` | written by the task itself after a failure; removed only by `rearm.cmd REARM` |

`wifi-arm.cmd` deletes `WIFI_OFF` for the next start (after a confirmation; refused on the wrong image);
`wifi-disarm.cmd` writes it again. `koff.cmd` turns the whole autostart off online (creates `OFF`, deletes the task, re-enables the old `bt-coldfix` task).

## Test and install order

The script names `k1`, `k2`, `k3` are short step names: `k1` = **install**, `k2` = **guard check**, `k3` = **cold-start check**.

1. `k1.cmd` (install): install the task from `radio-auto-task.xml`, `WIFI_OFF` on, the old `bt-coldfix` task disabled with a backup.
2. `k2.cmd` (guard check): guard test (only on the `D2` image; on `win-r13` it only reads the last result).
3. `k3.cmd` (cold-start check): read-only check after a cold start: task ran in this boot, Bluetooth OK, Start=4, no failures, no
   WHEA/41/6008/1001; three cold starts in a row count as a PASS.
4. `wifi-arm.cmd` when the Wi-Fi branch is to be tried on `win-r13`.
5. `radio-ok.cmd` cancels the 30-minute safety shutdown timer of the task (`shutdown /a`) once the screen is known to be alive; `rearm.cmd REARM` clears `DISABLED` after you have read the reason.

## HFP

HFP/SCO does not work yet, and with it enabled the headphone audio endpoint takes about a minute to appear. The
autostart therefore sets the Bluetooth Audio Gateway service (`BTAGService`) to Start=4 and stops it on every run;
A2DP music is not affected. `hfp-on.cmd` puts it back to Manual and creates `HFP_KEEP` so the task leaves it alone;
`hfp-off.cmd` undoes that.

## Rollback

Create `C:\pipa\auto\OFF` (or run `koff.cmd`); to remove the task: `schtasks /delete /tn \pipa\radio-auto /f`. Offline
from Linux: create an empty file `OFF` in the folder `pipa/auto` in the root of the Windows partition.
