@echo off
rem pipadod.cmd -- install / status / stage / hz / disable / enable / rollback of pipadod 0.1
rem (display-only WDDM driver, KMDOD fork, for pipa / Xiaomi Pad 6, Win11 ARM64).
rem Run from an ELEVATED cmd in the folder that holds pipadod.cmd and pipadod\ (pipadod.inf .sys .cat).
rem
rem   pipadod.cmd install        pnputil /add-driver pipadod\pipadod.inf /install, service Start = 3, then status.
rem                              Stops if System32\acpitabl.dat already has PIPA0D0D (ACPI v31 variant b): variant b
rem                              plus the DOD UEFI image (variant a) defines PDOD twice. With variant b only (normal
rem                              boot, no DOD image): pipadod.cmd install b
rem                              Needs the PDOD device (ACPI\PIPA0D0D): boot pipa_uefi-DOD-D2.img with fastboot boot.
rem                              Without the device the package is only staged.
rem   pipadod.cmd status         device and adapters, service Start, all of Services\pipadod\Parameters.
rem   pipadod.cmd stage N        Parameters\Stage = N (1..4), takes effect after a reboot (DriverEntry reads it).
rem                              1 = D1 stock + log, 2 = EDID + 60 Hz + VSync timer, 3 = + 120 Hz, 4 = + scaled modes.
rem   pipadod.cmd hz 60          Parameters\PreferHz (60 or 120) = preferred mode at stage 3+, after a reboot.
rem   pipadod.cmd manualfb 1     Parameters\ManualFb = 1 (gate G1b, D2: drive the _CRS frame buffer when POST
rem                              ownership is refused; two adapters). manualfb 0 = off (default). After a reboot.
rem                              Refused when acpitabl.dat has PIPA0D0D (variant b has no DXE GOP gate).
rem   pipadod.cmd disable        service Start = 4 (driver not loaded after the next reboot; BasicDisplay only).
rem   pipadod.cmd enable         service Start = 3 again.
rem   pipadod.cmd rollback       Start = 4 first, then pnputil /delete-driver of every pipadod package (/uninstall,
rem                              then /force). Reboot afterwards. The PDOD device stays as Unknown device (harmless).
rem
rem Every run writes C:\pipa\dod\out\pipadod-TIMESTAMP.log (console text + registry dumps). No WMI, no power reports.
rem Driver log values (Parameters): StartStep 5 = started, 0x83 = no POST ownership (Post* = what dxgkrnl answered).

setlocal EnableExtensions EnableDelayedExpansion
set "HERE=%~dp0"
set "MODE=%~1"
set "ARG2=%~2"
set "SVC=HKLM\SYSTEM\CurrentControlSet\Services\pipadod"
set "SVCPAR=HKLM\SYSTEM\CurrentControlSet\Services\pipadod\Parameters"
set "HWID=ACPI\PIPA0D0D"
set "ACPITABL=%SystemRoot%\System32\acpitabl.dat"

net session >nul 2>&1
if errorlevel 1 (
  echo [x] Run this from an elevated Administrator cmd.
  exit /b 1
)

set "OUT=C:\pipa\dod\out"
if not exist "%OUT%" mkdir "%OUT%"
if not exist "%OUT%" (
  echo [x] cannot create %OUT%
  exit /b 1
)
set "TS="
for /f %%t in ('powershell -NoProfile -Command "Get-Date -Format yyyyMMdd-HHmmss" 2^>nul') do set "TS=%%t"
if not defined TS set "TS=notime%RANDOM%"
set "LOG=%OUT%\pipadod-%TS%.log"
set "TMPO=%OUT%\pipadod-%TS%.tmp"
>>"%LOG%" echo pipadod.cmd %MODE% %ARG2% start %TS% from %HERE%
call :say Log file: %LOG%

if /i "%MODE%"=="install" goto :install
if /i "%MODE%"=="status" goto :status
if /i "%MODE%"=="stage" goto :stage
if /i "%MODE%"=="hz" goto :hz
if /i "%MODE%"=="manualfb" goto :manualfb
if /i "%MODE%"=="disable" goto :disable
if /i "%MODE%"=="enable" goto :enable
if /i "%MODE%"=="rollback" goto :rollback
call :say Usage: pipadod.cmd install / install b / status / stage N / hz 60 / hz 120 / manualfb 0 / manualfb 1 / disable / enable / rollback
exit /b 1

rem ================================================================== install
:install
for %%F in (pipadod.inf pipadod.sys pipadod.cat) do (
  if not exist "%HERE%pipadod\%%F" (
    call :say [x] Missing pipadod\%%F
    exit /b 1
  )
)
call :acpitabl
if "!ATB!"=="1" if /i not "%ARG2%"=="b" (
  call :say [x] acpitabl.dat already defines PIPA0D0D, ACPI v31 variant b. Install stopped.
  call :say [x] Never boot the DOD UEFI image with it: PDOD would be defined twice.
  call :say [x] Variant b only, normal boot without the DOD image: pipadod.cmd install b
  exit /b 4
)
call :say == Before install
call :devices
call :snap before-install
call :say == pnputil /add-driver pipadod\pipadod.inf /install
call :pnp /add-driver "%HERE%pipadod\pipadod.inf" /install
call :say [i] pnputil exit code !PRC! - 0 OK, 3010 OK but reboot required, 259 no device updated
call :findpkg
if not defined PKG (
  call :say [x] pipadod is NOT in the driver store. Nothing changed.
  exit /b 2
)
call :say [ok] pipadod is in the driver store as !PKG!
reg query "%SVC%" /v Start >nul 2>&1
if errorlevel 1 (
  call :say [i] Service key not created yet - the PDOD device is not present. Package staged only.
  call :say [i] Boot the UEFI image with PipaDodSsdtDxe, then run pipadod.cmd status.
  exit /b 0
)
reg add "%SVC%" /v Start /t REG_DWORD /d 3 /f >>"%LOG%" 2>&1
call :settle
call :status_body
call :say Next: pipadod.cmd status after a reboot. Rollback: pipadod.cmd rollback, or pipadod.cmd disable.
exit /b 0

rem ================================================================== status
:status
call :status_body
exit /b 0

:status_body
call :acpitabl
if "!ATB!"=="1" call :say [w] acpitabl.dat defines PIPA0D0D, variant b. Do NOT boot the DOD UEFI image, variant a, with it.
call :devices
call :getd "%SVC%" Start START
call :say [i] Service Start = !START!   0x3 = demand start, 0x4 = disabled
call :getd "%SVCPAR%" StartStep STEP
call :getd "%SVCPAR%" PostStatus PST
call :getd "%SVCPAR%" PostWidth PW
call :getd "%SVCPAR%" PostHeight PH
call :getd "%SVCPAR%" PostPitch PP
call :getd "%SVCPAR%" PostAddrLo PA
call :getd "%SVCPAR%" StageEff SE
call :getd "%SVCPAR%" CommitHz HZ
call :getd "%SVCPAR%" FpsX10 FPS
call :getd "%SVCPAR%" VsyncCount VC
call :say [i] StartStep !STEP!   PostStatus !PST!   Post !PW! x !PH! pitch !PP! at !PA!
call :say [i] StageEff !SE!   CommitHz !HZ!   FpsX10 !FPS!   VsyncCount !VC!
call :say == Services\pipadod\Parameters
reg query "%SVCPAR%" >"%TMPO%" 2>&1
type "%TMPO%"
>>"%LOG%" type "%TMPO%"
del "%TMPO%" >nul 2>&1
call :findpkg
call :say [i] Driver store package: !PKG!
exit /b 0

rem ================================================================== stage N / hz N
:stage
set "OK=0"
for %%N in (1 2 3 4) do if "%ARG2%"=="%%N" set "OK=1"
if not "!OK!"=="1" (
  call :say [x] Stage must be 1, 2, 3 or 4.
  exit /b 1
)
call :snap before-stage
reg add "%SVCPAR%" /v Stage /t REG_DWORD /d %ARG2% /f >>"%LOG%" 2>&1
if errorlevel 1 (
  call :say [x] reg add Stage failed.
  exit /b 2
)
call :getd "%SVCPAR%" Stage ST
call :say [ok] Parameters Stage = !ST!. Reboot to apply. Back to D1: pipadod.cmd stage 1
exit /b 0

:hz
if not "%ARG2%"=="60" if not "%ARG2%"=="120" (
  call :say [x] hz must be 60 or 120.
  exit /b 1
)
reg add "%SVCPAR%" /v PreferHz /t REG_DWORD /d %ARG2% /f >>"%LOG%" 2>&1
call :getd "%SVCPAR%" PreferHz PH
call :say [ok] Parameters PreferHz = !PH!. Reboot to apply. Settings - Display - Advanced display switches live.
exit /b 0

:manualfb
if not "%ARG2%"=="0" if not "%ARG2%"=="1" (
  call :say [x] manualfb must be 0 or 1.
  exit /b 1
)
if "%ARG2%"=="1" (
  call :acpitabl
  if "!ATB!"=="1" (
    call :say [x] acpitabl.dat defines PIPA0D0D, variant b: no DXE gate checked the GOP layout. ManualFb refused.
    call :say [x] Gate G1b is for variant a only, the DOD UEFI image.
    exit /b 4
  )
)
call :snap before-manualfb
reg add "%SVCPAR%" /v ManualFb /t REG_DWORD /d %ARG2% /f >>"%LOG%" 2>&1
if errorlevel 1 (
  call :say [x] reg add ManualFb failed - is pipadod installed?
  exit /b 2
)
call :getd "%SVCPAR%" ManualFb MF
call :say [ok] Parameters ManualFb = !MF!. Reboot to apply. Off again: pipadod.cmd manualfb 0
exit /b 0

rem ================================================================== disable / enable
:disable
call :snap before-disable
reg add "%SVC%" /v Start /t REG_DWORD /d 4 /f >>"%LOG%" 2>&1
if errorlevel 1 (
  call :say [x] reg add Start 4 failed - is pipadod installed?
  exit /b 2
)
call :getd "%SVC%" Start START
call :say [ok] Service Start = !START!. Reboot: pipadod is not loaded, BasicDisplay drives the panel.
exit /b 0

:enable
reg add "%SVC%" /v Start /t REG_DWORD /d 3 /f >>"%LOG%" 2>&1
if errorlevel 1 (
  call :say [x] reg add Start 3 failed - is pipadod installed?
  exit /b 2
)
call :getd "%SVC%" Start START
call :say [ok] Service Start = !START!. Reboot to load pipadod again.
exit /b 0

rem ================================================================== rollback
:rollback
call :snap before-rollback
reg export "%SVCPAR%" "%OUT%\params-before-rollback-%TS%.reg" /y >>"%LOG%" 2>&1
reg add "%SVC%" /v Start /t REG_DWORD /d 4 /f >>"%LOG%" 2>&1
if errorlevel 1 (
  call :say [w] Start 4 not set - service key missing. Continuing with the driver store.
) else (
  call :say [ok] Service Start = 4. pipadod is not loaded after the next reboot.
)
set "LOOPS=0"
:rb_next
call :findpkg
if not defined PKG goto :rb_done
set /a LOOPS+=1
if !LOOPS! gtr 5 (
  call :say [x] Package !PKG! cannot be deleted. Start = 4 still keeps pipadod unloaded after a reboot.
  exit /b 3
)
call :say == pnputil /delete-driver !PKG! /uninstall
call :pnp /delete-driver !PKG! /uninstall
call :findpkg
if not defined PKG goto :rb_done
call :say == pnputil /delete-driver !PKG! /uninstall /force
call :pnp /delete-driver !PKG! /uninstall /force
goto :rb_next
:rb_done
call :say [ok] No pipadod package in the driver store.
call :devices
call :say Reboot now. After the reboot only Microsoft Basic Display Adapter drives the panel.
exit /b 0

rem ================================================================== helpers
:acpitabl
set "ATB=0"
if exist "%ACPITABL%" (
  findstr /m /c:"PIPA0D0D" "%ACPITABL%" >nul 2>&1
  if not errorlevel 1 set "ATB=1"
)
>>"%LOG%" echo [i] acpitabl.dat has PIPA0D0D: %ATB%
exit /b 0

:devices
call :say == PDOD device
pnputil /enum-devices /deviceid "%HWID%" >"%TMPO%" 2>&1
type "%TMPO%"
>>"%LOG%" type "%TMPO%"
findstr /i /c:"PIPA0D0D" "%TMPO%" >nul 2>&1
if errorlevel 1 call :say [w] No PDOD device - the SSDT PIPADOD0 is not in this boot. Boot pipa_uefi-DOD-D2.img.
call :say == Display adapters
pnputil /enum-devices /class Display >"%TMPO%" 2>&1
type "%TMPO%"
>>"%LOG%" type "%TMPO%"
del "%TMPO%" >nul 2>&1
exit /b 0

:snap
>>"%LOG%" echo ---- snapshot %~1
reg query "%SVC%" >>"%LOG%" 2>&1
reg query "%SVCPAR%" >>"%LOG%" 2>&1
exit /b 0

:settle
powershell -NoProfile -Command "Start-Sleep -Seconds 3" >nul 2>&1
exit /b 0

:say
echo(%*
>>"%LOG%" echo(%*
exit /b 0

:pnp
pnputil %* >"%TMPO%" 2>&1
set "PRC=!errorlevel!"
type "%TMPO%"
>>"%LOG%" type "%TMPO%"
del "%TMPO%" >nul 2>&1
exit /b 0

:getd
set "%~3=none"
for /f "tokens=1,2,3" %%a in ('reg query "%~1" /v %~2 2^>nul ^| findstr /i /c:"%~2 "') do set "%~3=%%c"
exit /b 0

:findpkg
set "PKG="
set "CUR="
for /f "usebackq tokens=1,* delims=:" %%A in (`pnputil /enum-drivers`) do (
  for /f "tokens=*" %%V in ("%%B") do (
    set "V=%%V"
    if /i "!V:~0,3!"=="oem" if /i "!V:~-4!"==".inf" set "CUR=!V!"
    if /i "!V!"=="pipadod.inf" set "PKG=!CUR!"
  )
)
>>"%LOG%" echo [i] findpkg: PKG = %PKG%
exit /b 0
