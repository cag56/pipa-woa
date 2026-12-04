# Windows PowerShell 5.1 pitfalls in boot payloads (TickCount64 and friends)

Status: fixed and enforced by a lint (2026-12-04).

## Summary

- Windows 11 ships **Windows PowerShell 5.1** on .NET Framework 4.8 as `powershell.exe`. PowerShell 7 is not installed on the tablet. APIs and syntax that exist only in .NET Core / PowerShell 6-7 silently misbehave.
- `[Environment]::TickCount64` does not exist in .NET Framework 4.8. In PowerShell 5.1 a missing static property evaluates to `$null` without an error, so "seconds since boot" became 0 and a readiness check in the D2-a boot scripts reported "Windows runs 0 s / NOT READY".
- Fix: `[long][Environment]::TickCount -band 4294967295` (unsigned view of the 32-bit millisecond counter: never negative, correct up to 49.7 days of uptime). `TickCount64` and other PowerShell 6/7-only forms are now refused by our payload lint.
- Related pitfall found earlier: hex literals `0x80000000`-`0xFFFFFFFF` are `Int32` (negative) in PowerShell, so `0xC0000000` cannot be passed to a `uint` parameter.

## Background

All work inside Windows is done by small `.cmd` scripts staged to `C:\pipa\...` from Linux and started by hand. They call `powershell -NoProfile -Command "..."` for anything `cmd.exe` cannot do (timestamps, file age, unsigned arithmetic). These scripts are tested on Linux with a simulated `cmd.exe` world, so a PowerShell-version mistake is invisible until a real boot.

## Evidence (2026-12-04, D2-a boot)

- The maintainer saw the first readiness step stop with "NOT READY, Windows runs 0 s". The uptime helper (`f_up` in the shared `common.cmd`) used `[Environment]::TickCount64`.
- Under PowerShell 5.1: `[Environment]::TickCount64` -> `$null`; `[int]($null/1000)` -> 0. No exception, no non-zero exit code, so `for /f` captured "0" and the script treated the value as valid.
- `[Environment]::TickCount` exists but is a signed `Int32` in milliseconds: it turns negative after 24.9 days and wraps after 49.7 days.
- The maintainer patched one script by hand during the boot; the boot itself passed (see the D2-a boot report in `docs/boot-reports/`).

## What we did

1. Replaced every uptime/age computation in the shared helper of the D2-a, D2-b and PEP-install payloads with:
   ```
   [int](([long][Environment]::TickCount -band 4294967295)/1000)
   ```
   and made the caller treat a missing or non-numeric result as -1 ("unknown"), never as 0.
2. Extended `payload-lint.sh` (run by every stage script before anything is copied to the Windows partition) with a "Windows PowerShell 5.1 only" rule:
   - `TickCount64` is refused anywhere (including comments, XML and C# here-strings, because .NET Framework 4.8 has no `TickCount64` either);
   - PowerShell 6/7-only syntax and parameters are refused in `.ps1` files and in the quoted text of `powershell` lines of `.cmd`/`.bat`: `??`, `?.`/`?[`, `&&`/`||` pipeline chains, the ternary `a ? b : c`, `ForEach-Object -Parallel`, `Join-String`, `Get-Uptime`, `-AsByteStream`, `utf8NoBOM`, `-AsHashtable`, `Get-Error`, `Test-Json`, `$IsWindows`/`$PSStyle`, `Get-Date -UnixTimeSeconds/-AsUTC`, `Split-Path -LeafBase/-Extension`, `ConvertFrom-Json -Depth`, `Select-String -Raw`.
   - The host simulator now models the three `TickCount` forms (64 -> 0, raw -> signed, masked -> unsigned) and fails on any form it does not know.
3. Results after the fix: lint 38/38 files clean; payload test suites 169, 122 and 190 checks pass. (Mutation results for this change were not separately analysed.)

## Other PowerShell 5.1 / cmd.exe pitfalls we hit

- **Hex literals >= 0x80000000 are negative `Int32`.** On 2026-11-30 an HCI_Reset test script failed at `CreateFileW` before sending anything: `0xC0000000` (GENERIC_READ|GENERIC_WRITE) evaluated to -1073741824 and did not convert to the `uint` parameter of the P/Invoke. Fix: move the P/Invoke into C# (`Add-Type`) with `0x80000000u`/`0x40000000u` constants, and add a PowerShell 5.1 CI job for that script. Project rule since then: no hex literal >= 0x80000000 in `.ps1` code; use decimal strings cast to `[uint32]` or C# constants.
- **`cmd.exe` redirection inside message text.** `<`, `>`, `|`, `&` inside an `echo` (or inside the quoted text passed to a `call :label` that echoes it) are redirections and pipes: an arrow like `->` in a log message creates or truncates a file. Escape them with `^` or avoid them; the lint flags arrows and comparisons (`->`, `=>`, `<-`, `>=`, `<=`) in `echo` text and redirect characters in `call :label "..."` text. Device instance IDs containing `&` must always be quoted.
- **`for /f` and stderr.** Inside `for /f ('...')` the redirect must be written `2^>nul`; a failing PowerShell call then yields an empty variable, which must be checked explicitly (`if not defined ...`).
- **Encoding.** Payload `.cmd/.bat/.ps1` must be ASCII with CRLF line endings (lint rule); Task Scheduler XML is UTF-16LE with BOM.
- **Forbidden keywords.** Battery-related WMI/CIM and `powercfg` energy/battery/sleep-study reports crash the machine (bugcheck 0x1000007E, see [pep.md](./pep.md)); the lint refuses those words in every payload file, including comments.

## Open questions

- The lint is regex-based; it cannot prove that a PowerShell expression is 5.1-compatible, only that the known 6/7-only forms are absent. Real `cmd.exe`/PowerShell 5.1 execution is still only exercised on actual boots (plus the CI job for scripts that have one).

Related: [bt-cold-boot-race.md](./bt-cold-boot-race.md), [pep.md](./pep.md).
