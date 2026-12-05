@echo off
rem radio-ok.cmd - boot B and the warm-up runs: the screen is alive, cancel the 30 minute safety timer of radio-auto. One touch, as administrator.
setlocal EnableExtensions DisableDelayedExpansion
if not exist "C:\pipa\auto\out" mkdir "C:\pipa\auto\out"
shutdown /a
set "RC=%errorlevel%"
>>"C:\pipa\auto\out\radio-ok.log" echo %date% %time% shutdown /a exit code %RC%
echo radio-ok: shutdown /a exit code %RC%. 0 = the timer is cancelled, 1116 = there was no timer.
exit /b 0
