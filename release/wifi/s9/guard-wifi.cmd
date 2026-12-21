@echo off
rem guard-wifi.cmd (= guard.cmd, but the last call is off-wifi.cmd, not the emergency off.cmd) - started by k4 in its OWN minimized window. Waits until qcwlan is RUNNING, 5 seconds more, then Start=4. Not RUNNING in 90 s: Start=4 too.
rem Own console: closing window 1 does not end it. It needs no screen. A full hang of the machine stops it like everything else.
setlocal EnableExtensions DisableDelayedExpansion
title s9 guard - do not close
set "C=%~dp0common.cmd"
set "S9LOG="
call "%C%" init guard
if errorlevel 1 exit /b 3
if exist "%OUT%\guard.done" del /f /q "%OUT%\guard.done"
>"%OUT%\guard.armed" echo BOOTID=%CB%
call "%C%" say "guard armed: Start=4 follows after RUNNING, or after 90 s"
set "SEEN="
for /l %%n in (1,1,45) do call :poll
if defined SEEN call "%C%" say "guard: qcwlan is RUNNING, 5 s more"
if not defined SEEN call "%C%" say "guard: qcwlan was not RUNNING in 90 s"
ping -n 6 127.0.0.1 >nul
call "%~dp0off-wifi.cmd"
set "RC=%errorlevel%"
>"%OUT%\guard.done" echo BOOTID=%CB%
>>"%OUT%\guard.done" echo STATE=RC%RC%
if not "%RC%"=="0" title START IS NOT 4
if not "%RC%"=="0" pause
exit /b %RC%

:poll
if defined SEEN exit /b 0
call "%C%" qstate
if "%QS%"=="4" set "SEEN=1"
if "%QS%"=="4" exit /b 0
ping -n 3 127.0.0.1 >nul
exit /b 0
