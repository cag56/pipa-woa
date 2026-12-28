@echo off
rem k2.cmd - start 2 after k1: test that the s9 guard lives on when the task process ends (plan 3.3, review 6). On D2 the guard only writes Start=4.
rem   With the Wi-Fi PCIe device there (r13, TG 2521) the guard test is D2 only and skipped: k2 then only reads last.st of this boot
rem   (task ran in this boot, BT OK or CHILD, Wi-Fi not FAIL) and writes k2.st STATE=SKIPPED_D2ONLY. Nothing is run then.
rem Round 1 MODE exit: the task starts the guard and ends at once. Round 2 MODE end: the task waits, k2 runs schtasks /end.
rem PASS of a round = guard.done of this boot with RC0. Round end: if the task still runs after schtasks /end (AllowHardTerminate=false) = UNPROVEN, not PASS.
rem Exit: 0 PASS both (D2) or the r13 checks good. 3 place or admin. 10 refused. 14 not ready. 15 a round or an r13 check failed. 16 round exit PASS, round end UNPROVEN.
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
set "KL=%AO%\k2-%CB%.log"
set "GO=C:\pipa\s9\out"
set "AFTER=-"
set "ERC=-"
call :say "k2: guard test, BootId %CB%"
if exist "%A%\OFF" call :say "STOP: C:\pipa\auto\OFF exists, the task does nothing" & exit /b 10
call :d2
if not exist "C:\pipa\s9\guard.cmd" call :say "STOP: C:\pipa\s9\guard.cmd is missing" & exit /b 10
call :tstate
if "%TSS%"=="NONE" call :say "STOP: the task %TN% is not there, run k1 first" & exit /b 10
for /l %%n in (1,1,60) do call :idle
if "%TSS%"=="Running" call :say "NOT READY: the task still runs after 5 minutes. k2 again later" & exit /b 14
if not "%D2%"=="1" goto :nod2
call :round exit
set "R1=%RR%"
call :round end
set "R2=%RR%"
call :tstate
call :say "k2: task after round 2: %TSS%, end exit code %ERC%"
for /l %%n in (1,1,40) do call :idle
set "K2=FAIL"
if "%R1%"=="PASS" if "%R2%"=="PASS" set "K2=PASS"
if "%R1%"=="PASS" if "%R2%"=="UNPROVEN" set "K2=UNPROVEN"
>"%AO%\k2.st" echo BOOTID=%CB%
>>"%AO%\k2.st" echo STATE=%K2%
>>"%AO%\k2.st" echo R1=%R1%
>>"%AO%\k2.st" echo R2=%R2%
>>"%AO%\k2.st" echo ENDRC=%ERC%
>>"%AO%\k2.st" echo AFTEREND=%AFTER%
call :say "k2 %K2%: round exit %R1%, round end %R2%, after schtasks /end the task was %AFTER%"
if "%K2%"=="UNPROVEN" call :say "k2: the guard lives on after the task ended; that schtasks /end kills it is NOT proven, the task was still %AFTER%"
if "%K2%"=="UNPROVEN" exit /b 16
if not "%K2%"=="PASS" exit /b 15
call :say "Next: k3 in this window (HFP test of the owner)"
exit /b 0

rem nod2 : the Wi-Fi PCIe device is there (r13): guard test D2 only, skipped. Reads last.st of this boot only.
:nod2
call :say "k2: the Wi-Fi PCIe device is there (r13): guard test D2 only - skipped"
set "LB="
set "LBT=-"
set "LWI=-"
set "LWR=-"
if exist "%AO%\last.st" for /f "usebackq tokens=1,* delims==" %%a in ("%AO%\last.st") do call :lk "%%a" "%%b"
set "CHK="
if not "%LB%"=="%CB%" set "CHK=%CHK% task_not_run_this_boot"
if not "%LBT%"=="OK" if not "%LBT%"=="CHILD" set "CHK=%CHK% BT_%LBT%"
if "%LWI%"=="FAIL" set "CHK=%CHK% WIFI_FAIL"
if "%LWI%"=="-" set "CHK=%CHK% WIFI_none"
set "K2=SKIPPED_D2ONLY"
>"%AO%\k2.st" echo BOOTID=%CB%
>>"%AO%\k2.st" echo STATE=%K2%
>>"%AO%\k2.st" echo BT=%LBT%
>>"%AO%\k2.st" echo WIFI=%LWI%
>>"%AO%\k2.st" echo WR=%LWR%
>>"%AO%\k2.st" echo CHK=%CHK%
call :say "k2 %K2%: task of this boot BT %LBT%, Wi-Fi %LWI% (%LWR% ), problems:%CHK%"
if defined CHK exit /b 15
call :say "Next: k3 in this window (HFP test of the owner)"
exit /b 0
:lk
if "%~1"=="BOOTID" set "LB=%~2"
if "%~1"=="BT" set "LBT=%~2"
if "%~1"=="WIFI" set "LWI=%~2"
if "%~1"=="WR" set "LWR=%~2"
exit /b 0

:idle
call :tstate
if "%TSS%"=="Running" ping -n 6 127.0.0.1 >nul
exit /b 0

rem round MODE : RR = PASS or the reason
:round
set "RR=FAIL"
set "ERC=-"
if exist "%AO%\gtest.st" del /f /q "%AO%\gtest.st"
>"%A%\GTEST" echo BOOTID=%CB%
>>"%A%\GTEST" echo MODE=%~1
call :say "k2: round %~1, schtasks /run"
schtasks /run /tn "%TN%" >> "%KL%" 2>&1
set "RC=%errorlevel%"
if not "%RC%"=="0" set "RR=RUN_RC_%RC%" & exit /b 0
for /l %%n in (1,1,30) do if not exist "%AO%\gtest.st" ping -n 3 127.0.0.1 >nul
call :rdst "%AO%\gtest.st"
if not "%OB%"=="%CB%" set "RR=NO_GTEST_ST" & exit /b 0
if not "%OS%"=="STARTED" set "RR=TASK_%OS%" & exit /b 0
if /i "%~1"=="end" call :end
for /l %%n in (1,1,75) do if not exist "%GO%\guard.done" ping -n 3 127.0.0.1 >nul
call :rdst "%GO%\guard.done"
if not "%OB%"=="%CB%" set "RR=NO_GUARD_DONE" & exit /b 0
if not "%OS%"=="RC0" set "RR=GUARD_%OS%" & exit /b 0
set "RR=PASS"
if /i "%~1"=="end" if "%AFTER%"=="Running" set "RR=UNPROVEN"
call :say "k2: round %~1 %RR%, guard.done RC0 of this boot"
exit /b 0
:end
schtasks /end /tn "%TN%" >> "%KL%" 2>&1
set "ERC=%errorlevel%"
ping -n 4 127.0.0.1 >nul
call :tstate
set "AFTER=%TSS%"
call :say "k2: schtasks /end exit code %ERC%, task now %TSS%"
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
