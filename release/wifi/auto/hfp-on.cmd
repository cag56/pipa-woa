@echo off
rem hfp-on.cmd - owner TG 2481: HFP back for all BT devices. BTAGService Start=3 (Manual), file HFP_KEEP so that radio-auto does not disable it again.
rem Undo: hfp-off. Exit: 0 done. 3 place or admin. 15 Start is not 3.
setlocal EnableExtensions DisableDelayedExpansion
set "A=C:\pipa\auto"
set "AO=C:\pipa\auto\out"
set "TN=\pipa\radio-auto"
set "BN=\pipa\bt-coldfix"
set "BTID=ACPI\QCOM0471\0"
set "WID=PCI\VEN_17CB&DEV_1101&SUBSYS_010817CB&REV_01\4&354DC085&0&0000"
set "WIDB=4&354DC085&0&0000"
set "RK=HKLM\SOFTWARE\pipa\radio-auto"
set "PFK=HKLM\SYSTEM\CurrentControlSet\Control\Session Manager\Memory Management\PrefetchParameters"
if /i not "%~dp0"=="C:\pipa\auto\" echo STOP: the files must be in C:\pipa\auto& exit /b 3
net session >nul 2>&1
if errorlevel 1 echo STOP: run from an elevated cmd, right click, Run as administrator& exit /b 3
if not exist "%AO%" mkdir "%AO%"
set "CB="
for /f "tokens=1,2,3" %%a in ('reg query "%PFK%" /v BootId 2^>nul') do if /i "%%a"=="BootId" set "CB=%%c"
if not defined CB echo STOP: no BootId in the registry& exit /b 3
set "KL=%AO%\hfp-%CB%.log"
set "BTK=HKLM\SYSTEM\CurrentControlSet\Services\BTAGService"
>"%A%\HFP_KEEP" echo HFP_KEEP by hfp-on.cmd in boot %CB%. radio-auto does not disable BTAGService while this file exists.
sc config BTAGService start= demand >> "%KL%" 2>&1
set "B="
for /f "tokens=1,2,3" %%a in ('reg query "%BTK%" /v Start 2^>nul') do if /i "%%a"=="Start" set "B=%%c"
>"%AO%\hfp.st" echo BOOTID=%CB%
>>"%AO%\hfp.st" echo STATE=ON
>>"%AO%\hfp.st" echo START=%B%
if /i not "%B%"=="0x3" call :say "hfp-on: FAIL, BTAGService Start is %B% and not 0x3" & exit /b 15
call :say "hfp-on OK: BTAGService Start 0x3 Manual, HFP_KEEP written. Reconnect the headphones. Back: hfp-off"
exit /b 0
:say
>>"%KL%" echo %date% %time% %~1
echo %~1
exit /b 0

rem rdst FILE : OB = BOOTID, OS = STATE, OM = MODE
:rdst
set "OB="
set "OS="
set "OM="
if not exist "%~1" exit /b 0
for /f "usebackq tokens=1,2 delims==" %%a in ("%~1") do call :rd1 "%%a" "%%b"
exit /b 0
:rd1
if "%~1"=="BOOTID" set "OB=%~2"
if "%~1"=="STATE" set "OS=%~2"
if "%~1"=="MODE" set "OM=%~2"
exit /b 0

rem tstate : TSS = Running, Ready, Disabled or NONE for the task TN
:tstate
set "TSS=NONE"
schtasks /query /tn "%TN%" /fo csv /nh > "%AO%\tq.txt" 2>&1
set "RC=%errorlevel%"
if not "%RC%"=="0" exit /b 0
set "TSS=Ready"
findstr /i /c:"Disabled" "%AO%\tq.txt" >nul
if not errorlevel 1 set "TSS=Disabled"
findstr /i /c:"Running" "%AO%\tq.txt" >nul
if not errorlevel 1 set "TSS=Running"
exit /b 0

rem cstate : CSS = Ready, Disabled, Running or NONE for bt-coldfix
:cstate
set "CSS=NONE"
schtasks /query /tn "%BN%" /fo csv /nh > "%AO%\cq.txt" 2>&1
set "RC=%errorlevel%"
if not "%RC%"=="0" exit /b 0
set "CSS=Ready"
findstr /i /c:"Disabled" "%AO%\cq.txt" >nul
if not errorlevel 1 set "CSS=Disabled"
findstr /i /c:"Running" "%AO%\cq.txt" >nul
if not errorlevel 1 set "CSS=Running"
exit /b 0

rem d2 : D2 = 1 when the Wi-Fi PCIe device is not there
:d2
set "D2=0"
pnputil /enum-devices /connected /instanceid "%WID%" > "%AO%\kdev.txt" 2>&1
findstr /i /l /c:"%WIDB%" "%AO%\kdev.txt" >nul
if errorlevel 1 set "D2=1"
exit /b 0

rem hash FILE SHA : 0 = the file has this sha256
:hash
set "H="
for /f "skip=1 tokens=*" %%h in ('certutil -hashfile "%~1" SHA256 2^>nul') do if not defined H set "H=%%h"
if defined H set "H=%H: =%"
if /i "%H%"=="%~2" exit /b 0
exit /b 1
