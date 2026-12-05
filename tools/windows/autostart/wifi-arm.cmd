@echo off
rem wifi-arm.cmd - arm the Wi-Fi branch of radio-auto for the NEXT start on r13: deletes WIFI_OFF (copy out\wifi_off.bak), writes out\wifiarm.st.
rem Allowed only when, in THIS boot: k2 SKIPPED_D2ONLY or PASS with no problem and BT OK or CHILD, k3 PASS, no OFF, no DISABLED,
rem   the Wi-Fi PCIe device there (not D2), and the owner answers Y (only errorlevel 1 of choice is Y).
rem The next start: radio-auto turns Wi-Fi on only through :wifion with all gates of the owner decision (BDF_OK and SMMU RESULT=OK of that boot,
rem   clean end of this boot, Fails), safety timer 30 minutes on the first 3 runs: radio-ok cancels it when the screen is alive.
rem Undo: wifi-disarm. Exit: 0 armed. 3 place or admin. 10 refused. 11 the owner said no. 12 WIFI_OFF not deleted.
setlocal EnableExtensions DisableDelayedExpansion
set "A=C:\pipa\auto"
set "AO=C:\pipa\auto\out"
set "WID=PCI\VEN_17CB&DEV_1101&SUBSYS_010817CB&REV_01\4&354DC085&0&0000"
set "WIDB=4&354DC085&0&0000"
set "PFK=HKLM\SYSTEM\CurrentControlSet\Control\Session Manager\Memory Management\PrefetchParameters"
if /i not "%~dp0"=="C:\pipa\auto\" echo STOP: the files must be in C:\pipa\auto& exit /b 3
net session >nul 2>&1
if errorlevel 1 echo STOP: run from an elevated cmd, right click, Run as administrator& exit /b 3
if not exist "%AO%" mkdir "%AO%"
set "CB="
for /f "tokens=1,2,3" %%a in ('reg query "%PFK%" /v BootId 2^>nul') do if /i "%%a"=="BootId" set "CB=%%c"
if not defined CB echo STOP: no BootId in the registry& exit /b 3
set "KL=%AO%\wifiarm-%CB%.log"
call :say "wifi-arm: BootId %CB%"
if exist "%A%\OFF" call :say "REFUSED: C:\pipa\auto\OFF exists" & exit /b 10
if exist "%A%\DISABLED" call :say "REFUSED: DISABLED exists, see the file. rearm first" & exit /b 10
call :d2
if "%D2%"=="1" call :say "REFUSED: no Wi-Fi PCIe device, this is D2. wifi-arm only on r13" & exit /b 10
call :kv "%AO%\k2.st"
if not "%VB%"=="%CB%" call :say "REFUSED: no k2 of this boot. k2 first" & exit /b 10
set "K2OK="
if "%VS%"=="SKIPPED_D2ONLY" set "K2OK=1"
if "%VS%"=="PASS" set "K2OK=1"
if not defined K2OK call :say "REFUSED: k2 of this boot is %VS%" & exit /b 10
if defined VC call :say "REFUSED: k2 of this boot found:%VC%" & exit /b 10
if not "%VT%"=="OK" if not "%VT%"=="CHILD" call :say "REFUSED: BT of this boot is %VT%, not OK" & exit /b 10
call :kv "%AO%\cold-%CB%.st"
if not "%VB%"=="%CB%" call :say "REFUSED: no k3 of this boot. k3 first" & exit /b 10
if not "%VS%"=="PASS" call :say "REFUSED: k3 of this boot is %VS%" & exit /b 10
if not exist "%A%\WIFI_OFF" call :say "wifi-arm: WIFI_OFF is not there, already armed" & goto :st
echo The next start turns Wi-Fi on by itself (BDF_OK and SMMU RESULT=OK of that boot, 30 minute safety timer, radio-ok cancels it).
choice /c YN /m "Arm Wi-Fi of radio-auto for the next start (Y) or not (N)"
set "AC=%errorlevel%"
if not "%AC%"=="1" call :say "wifi-arm: the owner said no, nothing changed" & exit /b 11
copy /y "%A%\WIFI_OFF" "%AO%\wifi_off.bak" >nul
del /f /q "%A%\WIFI_OFF"
if exist "%A%\WIFI_OFF" call :say "FAIL: WIFI_OFF cannot be deleted" & exit /b 12
:st
>"%AO%\wifiarm.st" echo BOOTID=%CB%
>>"%AO%\wifiarm.st" echo STATE=ARMED
>>"%AO%\wifiarm.st" echo TIME=%date% %time%
call :say "wifi-arm ARMED. Next: shutdown /s /t 0, fastboot boot r13 again, 3 minutes nothing, radio-ok if the screen is alive, k3, then kchg with the cable. Undo: wifi-disarm"
exit /b 0

rem kv FILE : VB = BOOTID, VS = STATE, VT = BT, VC = CHK of a k-state file
:kv
set "VB="
set "VS="
set "VT="
set "VC="
if not exist "%~1" exit /b 0
for /f "usebackq tokens=1,* delims==" %%a in ("%~1") do call :kv1 "%%a" "%%b"
exit /b 0
:kv1
if "%~1"=="BOOTID" set "VB=%~2"
if "%~1"=="STATE" set "VS=%~2"
if "%~1"=="BT" set "VT=%~2"
if "%~1"=="CHK" set "VC=%~2"
exit /b 0

rem d2 : D2 = 1 when the Wi-Fi PCIe device is not there
:d2
set "D2=0"
pnputil /enum-devices /connected /instanceid "%WID%" > "%AO%\kdev.txt" 2>&1
findstr /i /l /c:"%WIDB%" "%AO%\kdev.txt" >nul
if errorlevel 1 set "D2=1"
exit /b 0

:say
>>"%KL%" echo %date% %time% %~1
echo %~1
exit /b 0
