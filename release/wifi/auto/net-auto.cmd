@echo off
rem net-auto.cmd on, status or off - one command of the owner, once: the second start of radio-auto at logon, and the netpriv and bisect tasks allowed on battery.
rem on: registers \pipa\radio-auto-logon (45 s after the logon of an administrator, runs radio-auto.cmd logon), reads it back, makes \pipa\radio-auto again if it is gone,
rem   then live\taskbat.cmd. It starts nothing now: no Wi-Fi, no BT, no restart. WIFI_OFF, DISABLED, Fails, the baseline and bt-coldfix are not touched.
rem off: deletes only \pipa\radio-auto-logon. status: reads only. Any boot (D2 or r13a). It works from the next logon.
rem Exit: 0 done. 2 usage. 3 place or admin. 4 a file is not the reviewed one. 10 refused. 11 a task could not be made. 12 done, but taskbat failed or is missing.
setlocal EnableExtensions DisableDelayedExpansion
set "A=C:\pipa\auto"
set "AO=C:\pipa\auto\out"
set "TN=\pipa\radio-auto"
set "LN=\pipa\radio-auto-logon"
set "PFK=HKLM\SYSTEM\CurrentControlSet\Control\Session Manager\Memory Management\PrefetchParameters"
set "RASHA=30134840200f8b6afda5078ac9de98b770c3abbc23dde7d40474876bf6241171"
set "XSHA=95370c71e1e1780b4463f32c9567e0aab6f3543c04a1d62d58924c9a793bf9b1"
set "LSHA=79a9f15c77db603674a0f1aca1f09c99da516e0456caa730c2002e84e7eddbe1"
set "WHAT=%~1"
set "OKW="
if /i "%WHAT%"=="on" set "OKW=1"
if /i "%WHAT%"=="off" set "OKW=1"
if /i "%WHAT%"=="status" set "OKW=1"
if not defined OKW echo usage: net-auto on, net-auto status, net-auto off& exit /b 2
if /i not "%~dp0"=="C:\pipa\auto\" echo STOP: the files must be in C:\pipa\auto& exit /b 3
net session >nul 2>&1
if errorlevel 1 echo STOP: run from an elevated cmd, right click, Run as administrator& exit /b 3
if not exist "%AO%" mkdir "%AO%"
set "CB="
for /f "tokens=1,2,3" %%a in ('reg query "%PFK%" /v BootId 2^>nul') do if /i "%%a"=="BootId" set "CB=%%c"
if not defined CB echo STOP: no BootId in the registry& exit /b 3
set "KL=%AO%\net-auto-%CB%.log"
call :say "net-auto %WHAT%: BootId %CB%"
call :tstate "%TN%"
set "TS1=%TSS%"
call :tstate "%LN%"
set "TS2=%TSS%"
call :say "now: %TN% %TS1%, %LN% %TS2%"
rem the state of the main task before any change: Status, Last Run Time, Last Result
schtasks /query /tn "%TN%" /fo list /v > "%AO%\net-auto-main-%CB%.txt" 2>&1
set "RAN=no"
if exist "%AO%\run\%CB%" set "RAN=yes"
call :say "now: radio-auto started in this boot: %RAN%"
if /i "%WHAT%"=="status" exit /b 0
if /i "%WHAT%"=="off" goto :off
if exist "%A%\OFF" call :say "STOP: C:\pipa\auto\OFF exists, the autostart was switched off by the owner. Nothing changed" & exit /b 10
call :hash "%A%\radio-auto.cmd" %RASHA%
if errorlevel 1 call :say "STOP: radio-auto.cmd is not the reviewed file, nothing changed" & exit /b 4
call :hash "%A%\radio-auto-task.xml" %XSHA%
if errorlevel 1 call :say "STOP: radio-auto-task.xml is not the reviewed file, nothing changed" & exit /b 4
call :hash "%A%\radio-auto-logon-task.xml" %LSHA%
if errorlevel 1 call :say "STOP: radio-auto-logon-task.xml is not the reviewed file, nothing changed" & exit /b 4
if not exist "%AO%\k1.st" call :say "STOP: k1 was never run here (no out\k1.st). k1 first" & exit /b 10
if "%TS1%"=="Disabled" call :say "STOP: %TN% is Disabled, nothing changed. Only if the owner wants it: schtasks /change /tn %TN% /enable, then net-auto on again" & exit /b 10
if not "%TS1%"=="NONE" goto :logon
call :say "%TN% is GONE: made again from the reviewed file (photo this line, it is the cause of the missing start)"
schtasks /create /tn "%TN%" /xml "%A%\radio-auto-task.xml" >> "%KL%" 2>&1
call :tstate "%TN%"
if "%TSS%"=="NONE" call :say "STOP: %TN% could not be made" & exit /b 11
:logon
schtasks /create /tn "%LN%" /xml "%A%\radio-auto-logon-task.xml" /f >> "%KL%" 2>&1
set "RC=%errorlevel%"
if not "%RC%"=="0" call :say "STOP: schtasks /create of %LN% exit code %RC%" & exit /b 11
schtasks /query /tn "%LN%" /fo list /v > "%AO%\net-auto-logon.txt" 2>&1
findstr /i /c:"radio-auto.cmd logon" "%AO%\net-auto-logon.txt" >nul
if errorlevel 1 call :say "STOP: %LN% does not run radio-auto.cmd logon" & exit /b 11
call :tstate "%LN%"
if not "%TSS%"=="Ready" call :say "STOP: %LN% is %TSS% and not Ready" & exit /b 11
call :say "READ BACK OK: %LN% Ready"
if not exist "C:\pipa\live\taskbat.cmd" call :say "WARNING: no C:\pipa\live\taskbat.cmd, netpriv stays limited to the cable" & exit /b 12
call "C:\pipa\live\taskbat.cmd"
set "RC=%errorlevel%"
if not "%RC%"=="0" call :say "WARNING: taskbat exit code %RC%, see C:\pipa\live\out\taskbat.log. The second start is registered" & exit /b 12
call :say "net-auto DONE. Nothing was started now, it works from the next start of Windows. Undo: net-auto off"
exit /b 0

:off
if not "%TS2%"=="NONE" schtasks /delete /tn "%LN%" /f >> "%KL%" 2>&1
call :tstate "%LN%"
if not "%TSS%"=="NONE" call :say "FAIL: %LN% is still there, %TSS%" & exit /b 11
call :say "net-auto off DONE: %LN% is gone, %TN% as it was, %TS1%"
exit /b 0

:say
>>"%KL%" echo %date% %time% %~1
echo %~1
exit /b 0

rem tstate NAME : TSS = Running, Ready, Disabled or NONE
:tstate
set "TSS=NONE"
schtasks /query /tn "%~1" /fo csv /nh > "%AO%\tqn.txt" 2>&1
set "RC=%errorlevel%"
if not "%RC%"=="0" exit /b 0
set "TSS=Ready"
findstr /i /c:"Disabled" "%AO%\tqn.txt" >nul
if not errorlevel 1 set "TSS=Disabled"
findstr /i /c:"Running" "%AO%\tqn.txt" >nul
if not errorlevel 1 set "TSS=Running"
exit /b 0

rem hash FILE SHA : 0 = the file has this sha256
:hash
set "H="
for /f "skip=1 tokens=*" %%h in ('certutil -hashfile "%~1" SHA256 2^>nul') do if not defined H set "H=%%h"
if defined H set "H=%H: =%"
if /i "%H%"=="%~2" exit /b 0
exit /b 1
