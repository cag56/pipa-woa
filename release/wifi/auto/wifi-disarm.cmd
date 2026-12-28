@echo off
rem wifi-disarm.cmd - TG 2521: the Wi-Fi switch back: writes WIFI_OFF again (the Wi-Fi branch of radio-auto does nothing from the next start).
rem Wi-Fi that is on now stays on until shutdown; Start=4 on disk is there anyway. Exit: 0 done. 3 place or admin. 12 WIFI_OFF not written.
setlocal EnableExtensions DisableDelayedExpansion
set "A=C:\pipa\auto"
set "AO=C:\pipa\auto\out"
set "PFK=HKLM\SYSTEM\CurrentControlSet\Control\Session Manager\Memory Management\PrefetchParameters"
if /i not "%~dp0"=="C:\pipa\auto\" echo STOP: the files must be in C:\pipa\auto& exit /b 3
net session >nul 2>&1
if errorlevel 1 echo STOP: run from an elevated cmd, right click, Run as administrator& exit /b 3
if not exist "%AO%" mkdir "%AO%"
set "CB="
for /f "tokens=1,2,3" %%a in ('reg query "%PFK%" /v BootId 2^>nul') do if /i "%%a"=="BootId" set "CB=%%c"
if not defined CB echo STOP: no BootId in the registry& exit /b 3
set "KL=%AO%\wifiarm-%CB%.log"
if not exist "%A%\WIFI_OFF" >"%A%\WIFI_OFF" echo The Wi-Fi branch of radio-auto is off. Delete this file only for boot B (wifi-arm).
if not exist "%A%\WIFI_OFF" call :say "FAIL: WIFI_OFF cannot be written" & exit /b 12
>"%AO%\wifiarm.st" echo BOOTID=%CB%
>>"%AO%\wifiarm.st" echo STATE=DISARMED
>>"%AO%\wifiarm.st" echo TIME=%date% %time%
call :say "wifi-disarm: WIFI_OFF is there, the Wi-Fi branch does nothing from the next start"
exit /b 0

:say
>>"%KL%" echo %date% %time% %~1
echo %~1
exit /b 0
