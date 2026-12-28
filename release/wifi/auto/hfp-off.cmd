@echo off
rem hfp-off.cmd - owner TG 2481: HFP off for all BT devices, A2DP stays. Deletes HFP_KEEP, BTAGService Start=4 and stopped.
rem Undo: hfp-on. Exit: 0 done. 3 place or admin. 15 Start is not 4.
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
if exist "%A%\HFP_KEEP" del /f /q "%A%\HFP_KEEP"
sc config BTAGService start= disabled >> "%KL%" 2>&1
sc stop BTAGService >> "%KL%" 2>&1
set "SRC=%errorlevel%"
set "B="
for /f "tokens=1,2,3" %%a in ('reg query "%BTK%" /v Start 2^>nul') do if /i "%%a"=="Start" set "B=%%c"
>"%AO%\hfp.st" echo BOOTID=%CB%
>>"%AO%\hfp.st" echo STATE=OFF
>>"%AO%\hfp.st" echo START=%B%
if exist "%A%\HFP_KEEP" call :say "hfp-off: FAIL, HFP_KEEP cannot be deleted" & exit /b 15
if /i not "%B%"=="0x4" call :say "hfp-off: FAIL, BTAGService Start is %B% and not 0x4" & exit /b 15
call :say "hfp-off OK: BTAGService Start 0x4, sc stop exit code %SRC% (1062 = was not running). Reconnect the headphones. Back: hfp-on"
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
