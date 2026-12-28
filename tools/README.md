# tools

Helper scripts used during the bring-up. All of them are our own code (MIT, see `LICENSE` in the repository root).
None of them writes to a partition, flashes anything or changes firmware.

## Windows side (`windows/`)

Run inside Windows 11 ARM64 on the tablet, from `cmd` or Windows PowerShell 5.1 (the inbox `powershell.exe`; PowerShell 7 is not assumed).

| Tool | What it does | Writes? |
|---|---|---|
| `batt.ps1` | Battery snapshot through the Windows battery-class IOCTLs (`IOCTL_BATTERY_QUERY_TAG`, `IOCTL_BATTERY_QUERY_INFORMATION`) on the battery device interface found with SetupAPI. Deliberately avoids WMI/CIM battery classes, which crash this platform (bugcheck 0x1000007E, see `docs/findings/pep.md`). | Only its own log file `C:\pipa\out\batt.txt` |
| `hci-reset.ps1` | Talks raw HCI (H4 over UART) to the QCA6390 Bluetooth core through the COM port of `qcuart8180`: `HCI_Reset`, `HCI_Read_Local_Version`, QCA vendor version query. Finds the device in the registry only. Used to prove the UART path before the Qualcomm BT stack was enabled. | No device configuration; sends HCI commands only |
| `bt-params.ps1` | Sets or shows the registry knobs used during the Bluetooth bring-up (e.g. exposing the UART as a COM port) without editing signed INFs. | Registry values of the BT UART device, on request only |
| `wintemp/` | `temp.cmd` / `temp.ps1`: prints CPU temperatures (TSENS0 sensors and per-cluster maxima) published by our PEP driver in the registry. `test-stub.py` checks the decode rules and file hygiene on a Linux host. | No (optional log file) |

Note: the `.ps1` files are stored with LF line endings here; Windows PowerShell accepts them, but the maintainer's boot kits convert every payload to ASCII + CRLF and check it with `host/payload-lint.sh` before it is copied to the Windows disk.

`installer/check-host.ps1` is the first, harmless part of a future installer: it checks that a PC is ready and installs nothing. See `installer/README.md`.

## Linux host side (`host/`)

| Tool | What it does | Writes? |
|---|---|---|
| `payload-lint.sh DIR` | Lint for Windows payloads (`.cmd`, `.bat`, `.ps1`): ASCII + CRLF only; no WMI/CIM/power-report commands (they crash or hang this platform); no cmd redirection characters inside message text; no PowerShell 6/7-only APIs (e.g. `[Environment]::TickCount64`, see `docs/findings/ps51-tickcount64.md`). | No |
| `cmd-labels.py` | Checks `.cmd`/`.bat` files: every `call :x` / `goto :x` has a label, no duplicate labels, no redirection characters in `rem` lines, optional list of required labels. | No |
| `a0-decode.py` | Decodes the read-only PM8150B charger/fuel-gauge register snapshot taken from Windows (the "A0" snapshot): cable states, USB current mode (100/150/500/900 mA), input current limit, float voltage, alarms against the safety limits. Also explains the byte encoding used by the Qualcomm charger extension. See `docs/findings/charging-900ma.md`. | No |
| `dsdt_scan.py IMAGE OUTDIR` | Finds the ACPI DSDT inside a UEFI image (raw FD or LZMA-compressed volumes) and extracts it for `iasl -d`. | Only into OUTDIR |
| `evtx_ev.py LOG.evtx ID[,ID...]` | Prints time, event ID, provider and data fields of the selected event IDs from an exported `.evtx` file. Needs the `python-evtx` package (the analysers below use their own stdlib parser instead). | No |
| `dmp-triage.py MINIDUMP.dmp` | First look at a Windows ARM64 kernel triage dump without a debugger: bugcheck code and parameters, exception record and context (0x7E/0x8E), PC/LR mapped to module + offset, return addresses on the stack. | No |
| `fetch-linux-firmware.sh PATH [SHA256]` | Downloads one file from linux-firmware (e.g. `qcom/a650_sqe.fw`) into `./firmware/`, optionally checks its SHA-256. Firmware is never committed to this repository. | Only into ./firmware |

Tests: `host/tests/test_cmd_labels.py` runs `cmd-labels.py` against fake `.cmd` files (stdlib `unittest`, no real batch files needed): `python3 -I tools/host/tests/test_cmd_labels.py`.

## Boot analysers (`analysers/`)

Every test boot of this project ends with a read-only collection of the Windows logs and an automatic verdict, so that "it worked" is always backed by evidence.

| Tool | What it does |
|---|---|
| `boot6-analyse.py DIR [--out DIR2]` | PASS / FAIL / INCOMPLETE verdict for the 60-minute Wi-Fi stability boot (boot 6): heartbeat gaps, duration, network probe success rate, WHEA events, new crash dumps, driver state, charger cable and charge, STOP lines, Wi-Fi connection and firmware gates, `Start=4` of the Wi-Fi service and a clean shutdown. Contains a minimal EVTX (BinXML), registry hive and ETL counter parser (stdlib only). |
| `d2-analyse-lib.py`, `d2a-analyse.py DIR` | The same approach for the PEP boots on the daily image (D2-a, D2-b, .27 A): k-script results, PEP registry values, crash-free session, Wi-Fi off, clean shutdown, charger snapshot. |

Rules built into the analysers: PASS only when every criterion is PASS; any FAIL is FAIL; missing evidence is INCOMPLETE, never PASS. The reports contain numbers, times and known keywords only; raw log lines are not copied, and a scrub filter removes GUIDs, MAC/IP addresses, SIDs, serial-like values, user paths and any value read from privacy-sensitive event fields (network names, computer and user names).

The analysers expect the output files of the maintainer's boot kits (the numbered `k1`..`k9` check scripts that run inside Windows (see docs/README.md, Jargon), plus the read-only collection script on Linux). Those kits are not published yet, so the analysers are provided as a reference for the method and for the published reports in `docs/boot-reports/`.
