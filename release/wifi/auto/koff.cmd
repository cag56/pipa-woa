@echo off
rem koff.cmd - auto off, online: the file OFF, task \pipa\radio-auto deleted, bt-coldfix enabled again, Start=4 by the s9 off.cmd. Safe in any boot.
rem Offline from Fedora only the file C:\pipa\auto\OFF is possible, see README-auto.md. Exit: 0 done. 3 place or admin. 15 something is not as wanted.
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
set "KL=%AO%\koff-%CB%.log"
set "OFFSHA=4bd983c81737842f31f5add3e6a4c61a495c9de5cce8e54c275f9e753383df84"
call :say "koff: auto off, BootId %CB%"
>"%A%\OFF" echo BOOTID=%CB%
>>"%A%\OFF" echo OFF by koff.cmd. radio-auto does nothing while this file exists.
if not exist "%A%\OFF" call :say "koff: WARNING the file OFF cannot be written"
call :tstate
if not "%TSS%"=="NONE" schtasks /delete /tn "%TN%" /f >> "%KL%" 2>&1
call :tstate
call :cstate
if not "%CSS%"=="NONE" schtasks /change /tn "%BN%" /enable >> "%KL%" 2>&1
call :cstate
set "OFFR=no_s9_off"
call :hash "C:\pipa\s9\off.cmd" %OFFSHA%
if errorlevel 1 goto :st
call "C:\pipa\s9\off.cmd"
set "OFFR=%errorlevel%"
:st
rem BTAGService back to the value of the backup of k1 (2 auto, 3 demand, 4 disabled), HFP_KEEP deleted
set "BV="
if exist "%AO%\btag-start.bak" for /f "usebackq tokens=1,2,3" %%a in ("%AO%\btag-start.bak") do if /i "%%a"=="Start" set "BV=%%c"
set "BM="
if /i "%BV%"=="0x2" set "BM=auto"
if /i "%BV%"=="0x3" set "BM=demand"
if /i "%BV%"=="0x4" set "BM=disabled"
set "BTR=NOBACKUP"
if defined BM sc config BTAGService start= %BM% >> "%KL%" 2>&1
set "BNOW="
for /f "tokens=1,2,3" %%a in ('reg query "HKLM\SYSTEM\CurrentControlSet\Services\BTAGService" /v Start 2^>nul') do if /i "%%a"=="Start" set "BNOW=%%c"
if defined BM set "BTR=FAIL_%BNOW%"
if defined BM if /i "%BNOW%"=="%BV%" set "BTR=RESTORED_%BV%"
if exist "%A%\HFP_KEEP" del /f /q "%A%\HFP_KEEP"
set "K=DONE"
if not "%TSS%"=="NONE" set "K=FAIL"
if "%CSS%"=="Disabled" set "K=FAIL"
if /i "%BTR:~0,5%"=="FAIL_" set "K=FAIL"
if not exist "%A%\OFF" set "K=FAIL"
>"%AO%\koff.st" echo BOOTID=%CB%
>>"%AO%\koff.st" echo STATE=%K%
>>"%AO%\koff.st" echo TASK=%TSS%
>>"%AO%\koff.st" echo COLDFIX=%CSS%
>>"%AO%\koff.st" echo S9OFF=%OFFR%
>>"%AO%\koff.st" echo BTAG=%BTR%
call :say "koff %K%: radio-auto %TSS%, bt-coldfix %CSS%, s9 off.cmd %OFFR%, BTAGService %BTR%, OFF file there"
if not "%K%"=="DONE" exit /b 15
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
