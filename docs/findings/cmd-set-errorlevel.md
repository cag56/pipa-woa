# In `.cmd` files a successful `set` resets ERRORLEVEL

Status: fixed and confirmed on hardware (2026-12-04, boot .27 A).

## Summary

- In a `.cmd` script (not `.bat`) a successful `set` command sets ERRORLEVEL to 0. So this pattern is always false:
  ```
  call :check_something
  set "RESULT=%errorlevel%"   (or any other set)
  if errorlevel 1 ...
  ```
  The `set` between the call and the test erased the non-zero code.
- Fix: test or copy ERRORLEVEL immediately after the call, before any `set`.

## How we found it

After boot D2-b the final summary line of the test kit said "next start 22", although the install status script had confirmed that the next start is 3.0.0.25. The line was built after a `call` to the status helper, with a `set` in between, and the following `if errorlevel 1` never fired, so the fallback text was printed.

## What we did

1. Moved the `set` before the call and read ERRORLEVEL on the very next line (`set "RC=%errorlevel%"` directly after `call`).
2. Updated the Linux-side simulated `cmd.exe` model used for payload tests so that a successful `set` resets ERRORLEVEL to 0 for `.cmd` files, and added a regression test for the pattern above.
3. Booted the fixed kit: the "next start" line was correct on hardware (boot .27 A, see [p27a](../boot-reports/p27a.md)).
