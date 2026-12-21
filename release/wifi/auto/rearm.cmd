@echo off
rem rearm.cmd REARM - only the owner: the autostart was DISABLED by itself (Fails or unclean end). Look at the reason first, then rearm.
rem Sets Fails 0 with a flushed write, deletes DISABLED, saves a new baseline of events and dumps. OFF and WIFI_OFF stay as they are.
rem Exit: 0 rearmed. 2 usage. 3 place or admin. 15 not done.
if not "%~1"=="REARM" echo usage: rearm REARM   only after the owner looked at the reason in C:\pipa\auto\DISABLED& exit /b 2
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
set "KL=%AO%\rearm-%CB%.log"
call :say "rearm: BootId %CB%"
if exist "%A%\DISABLED" copy /y "%A%\DISABLED" "%AO%\disabled-%CB%.txt" >nul
if exist "%A%\DISABLED" type "%A%\DISABLED"
powershell -NoProfile -Command "$k=[Microsoft.Win32.Registry]::LocalMachine.CreateSubKey('SOFTWARE\pipa\radio-auto'); $k.SetValue('Fails',0,[Microsoft.Win32.RegistryValueKind]::DWord); $k.SetValue('FailWhat','rearm'); $k.Flush(); $k.Close()" >nul 2>&1
set "FL="
for /f "tokens=1,2,3" %%a in ('reg query "%RK%" /v Fails 2^>nul') do if /i "%%a"=="Fails" set "FL=%%c"
if /i not "%FL%"=="0x0" call :say "STOP: Fails is %FL% and not 0, DISABLED stays" & exit /b 15
if exist "%A%\DISABLED" del /f /q "%A%\DISABLED"
if exist "%A%\DISABLED" call :say "STOP: DISABLED cannot be deleted" & exit /b 15
call "%A%\radio-auto.cmd" sigs
>"%AO%\rearm.st" echo BOOTID=%CB%
>>"%AO%\rearm.st" echo STATE=REARMED
call :say "rearm OK: Fails 0, DISABLED deleted, new baseline. The task runs at the next start"
if exist "%A%\OFF" call :say "rearm: note, the file OFF is still there, the autostart stays off"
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
