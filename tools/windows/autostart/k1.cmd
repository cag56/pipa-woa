@echo off
rem k1.cmd - install start (r13 with the Wi-Fi PCIe device, or D2;: install the task \pipa\radio-auto from radio-auto-task.xml, WIFI_OFF on, bt-coldfix disabled with a backup.
rem Order: checks, create radio-auto, check it, backup and disable bt-coldfix, check it, baseline of events and dumps. Nothing of qcwlan is touched.
rem Exit: 0 installed. 3 place or admin. 4 a file is not the reviewed one. 10 refused. 11 create failed. 12 bt-coldfix could not be disabled, radio-auto removed again. 13 ACL of C:\pipa\auto not as wanted.
rem   16 installed, but BTAGService Start is not 4 (HFP not off). Owner: BTAGService disabled once here, backup out\btag-start.bak.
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
set "RASHA=7c9ca406abae0154a1cf402626c63e73b9765c9fe6f18553c584cd5739fee461"
set "XSHA=95370c71e1e1780b4463f32c9567e0aab6f3543c04a1d62d58924c9a793bf9b1"
set "KL=%AO%\k1-%CB%.log"
call :say "k1: install of radio-auto, BootId %CB%"
call :hash "%A%\radio-auto.cmd" %RASHA%
if errorlevel 1 call :say "STOP: radio-auto.cmd is not the reviewed file" & exit /b 4
call :hash "%A%\radio-auto-task.xml" %XSHA%
if errorlevel 1 call :say "STOP: radio-auto-task.xml is not the reviewed file" & exit /b 4
call :d2
if not "%D2%"=="1" call :say "k1: the Wi-Fi PCIe device is there (r13): install allowed, WIFI_OFF below keeps the Wi-Fi branch off"
if "%D2%"=="1" call :say "k1: D2 boot, no Wi-Fi PCIe device"
if exist "%A%\OFF" call :say "STOP: C:\pipa\auto\OFF exists, the autostart was switched off. A new install only after a new decision, then delete OFF by hand" & exit /b 10
if not exist "%A%\WIFI_OFF" >"%A%\WIFI_OFF" echo The Wi-Fi branch of radio-auto is off. Delete this file only for boot B.
if not exist "%A%\WIFI_OFF" call :say "STOP: WIFI_OFF cannot be written" & exit /b 10
call :say "k1: WIFI_OFF is there, the Wi-Fi branch does nothing until boot B"
rem ACL: SYSTEM and Administrators full, Users read and run, nothing inherited from C:\pipa; the files inside inherit it. SIDs, no names.
icacls "%A%" /inheritance:r /grant:r "*S-1-5-18:(OI)(CI)F" "*S-1-5-32-544:(OI)(CI)F" "*S-1-5-32-545:(OI)(CI)RX" >> "%KL%" 2>&1
set "RC=%errorlevel%"
if not "%RC%"=="0" call :say "STOP: icacls on C:\pipa\auto exit code %RC%, nothing installed" & exit /b 13
icacls "%A%\*" /reset /T /C >> "%KL%" 2>&1
icacls "%A%" > "%AO%\acl.txt" 2>&1
icacls "%A%\radio-auto.cmd" >> "%AO%\acl.txt" 2>&1
findstr /c:"(M)" /c:"(W)" "%AO%\acl.txt" >nul
if not errorlevel 1 call :say "STOP: C:\pipa\auto still has a write or modify right for somebody, see out\acl.txt" & exit /b 13
findstr /c:"(OI)(CI)(RX)" "%AO%\acl.txt" >nul
if errorlevel 1 call :say "STOP: the read right of Users is not on C:\pipa\auto, see out\acl.txt" & exit /b 13
call :say "k1: ACL of C:\pipa\auto set: SYSTEM and Administrators full, Users read"
call :tstate
if "%TSS%"=="NONE" goto :create
call :say "k1: the task %TN% is already there, state %TSS%, it is checked only"
goto :check
:create
schtasks /create /tn "%TN%" /xml "%A%\radio-auto-task.xml" >> "%KL%" 2>&1
set "RC=%errorlevel%"
if not "%RC%"=="0" call :say "STOP: schtasks /create exit code %RC%, nothing else changed" & exit /b 11
:check
schtasks /query /tn "%TN%" /fo list /v > "%AO%\radio-auto-query.txt" 2>&1
findstr /i /c:"radio-auto.cmd" "%AO%\radio-auto-query.txt" >nul
if errorlevel 1 call :say "STOP: the task does not run radio-auto.cmd" & exit /b 11
findstr /i /c:"SYSTEM" "%AO%\radio-auto-query.txt" >nul
if errorlevel 1 call :say "STOP: the task does not run as SYSTEM" & exit /b 11
call :tstate
if not "%TSS%"=="Ready" call :say "STOP: the task state is %TSS% and not Ready" & exit /b 11
copy /y "C:\Windows\System32\Tasks\pipa\radio-auto" "%AO%\radio-auto-registered.xml" >nul 2>&1
call :say "k1: task %TN% ready, SYSTEM, start of Windows plus 20 s"
call :cstate
if "%CSS%"=="NONE" call :say "k1: there is no task %BN%, nothing to disable" & goto :base
copy /y "C:\Windows\System32\Tasks\pipa\bt-coldfix" "%AO%\bt-coldfix-task.bak.xml" >nul 2>&1
if not exist "%AO%\bt-coldfix-task.bak.xml" call :undo "the backup of the bt-coldfix task file was not made" & exit /b 12
rem owner 0x59: a Running bt-coldfix stays Running after /disable. /end first, then /disable, then up to 15 s until it is not Running
schtasks /end /tn "%BN%" >> "%KL%" 2>&1
schtasks /change /tn "%BN%" /disable >> "%KL%" 2>&1
set "RC=%errorlevel%"
set "CDONE="
for /l %%n in (1,1,15) do call :cwait
if not "%CSS%"=="Disabled" call :undo "bt-coldfix is %CSS% after schtasks /change /disable, exit code %RC%" & exit /b 12
call :say "k1: bt-coldfix disabled, its task file is in out\bt-coldfix-task.bak.xml. Roll back: koff.cmd"
:base
call "%A%\radio-auto.cmd" sigs
if not exist "%AO%\sig\e6006.last" call :say "k1: WARNING the baseline of events was not written, the first run of the task makes it" & goto :st
call :say "k1: baseline of events and dumps saved. The next start needs a clean shutdown, event 6006"
:st
rem BTAG: HFP off for all BT devices, A2DP stays. Backup only once (a second k1 keeps the first value). HFP_KEEP = not changed.
set "BTK=HKLM\SYSTEM\CurrentControlSet\Services\BTAGService"
set "BTS="
for /f "tokens=1,2,3" %%a in ('reg query "%BTK%" /v Start 2^>nul') do if /i "%%a"=="Start" set "BTS=%%c"
set "BTAG=NOSVC"
if not defined BTS call :say "k1: there is no BTAGService, nothing to do for HFP" & goto :st2
if not exist "%AO%\btag-start.bak" reg query "%BTK%" /v Start > "%AO%\btag-start.bak" 2>&1
set "BTAG=KEEP_%BTS%"
if exist "%A%\HFP_KEEP" call :say "k1: HFP_KEEP file, BTAGService Start %BTS% not changed" & goto :st2
sc config BTAGService start= disabled >> "%KL%" 2>&1
sc stop BTAGService >> "%KL%" 2>&1
set "SRC=%errorlevel%"
call :say "k1: sc stop BTAGService exit code %SRC% (1062 = it was not running, not an error)"
set "BTS2="
for /f "tokens=1,2,3" %%a in ('reg query "%BTK%" /v Start 2^>nul') do if /i "%%a"=="Start" set "BTS2=%%c"
set "BTAG=FAIL_%BTS2%"
if /i "%BTS2%"=="0x4" set "BTAG=DISABLED"
call :say "k1: BTAGService Start was %BTS%, now %BTS2%. Backup out\btag-start.bak. Undo for HFP: hfp-on"
:st2
>"%AO%\k1.st" echo BOOTID=%CB%
>>"%AO%\k1.st" echo STATE=INSTALLED
>>"%AO%\k1.st" echo COLDFIX=%CSS%
>>"%AO%\k1.st" echo BTAG=%BTAG%
if /i "%BTAG:~0,5%"=="FAIL_" call :say "k1: WARNING BTAGService is not disabled, the task is installed. HFP: run hfp-off" & exit /b 16
call :say "k1 OK. Next: shutdown /s /t 0, fastboot boot r13 again, 3 minutes nothing, then k2 and k3"
exit /b 0

:undo
call :say "STOP: %~1"
schtasks /delete /tn "%TN%" /f >> "%KL%" 2>&1
call :tstate
call :say "k1: radio-auto removed again, state %TSS%. bt-coldfix stays as it was, %CSS%"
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

rem cwait : one step of 1 s until bt-coldfix is not Running (CSS from cstate)
:cwait
if defined CDONE exit /b 0
call :cstate
if not "%CSS%"=="Running" set "CDONE=1" & exit /b 0
ping -n 2 127.0.0.1 >nul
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
