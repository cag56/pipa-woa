@echo off
rem k3.cmd - starts after k1 (r13 or D2, TG 2521): read what the task did in THIS boot, by hand nothing else. Reads only, writes out\cold-BOOTID.st and out\cold.txt.
rem PASS = task ran in this boot, BT OK or CHILD, radio child there now, Wi-Fi SKIP with WIFI_OFF (and G1 only on D2), Start=4, Fails 0, no DISABLED, bt-coldfix disabled,
rem   no WHEA-Logger and no 41, 6008, 1001 event logged in this boot (out\ev-BOOTID.txt). No WHEA allowlist.
rem   Armed (no WIFI_OFF, wifi-arm TG 2521): Wi-Fi must be ON (task WIFI=DONE); PASSIVE, SKIP or FAIL = FAIL with the reason (G code) of last.st.
rem   BTAG (TG 2481): BTAGService Start 4 and STOPPED (with HFP_KEEP only shown). Then the owner answers: headphones, sound and volume at once? Y N S.
rem Exit: 0 PASS. 3 place or admin. 10 install start, k3 is for the next starts. 14 not ready, the task still runs. 15 FAIL.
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
set "KL=%AO%\k3-%CB%.log"
set "SVC=HKLM\SYSTEM\CurrentControlSet\Services\qcwlan"
call :say "k3: cold start check, BootId %CB%"
call :rdst "%AO%\k1.st"
if "%OB%"=="%CB%" call :say "NOT FOR THIS START: k1 installed the task in this boot. shutdown /s /t 0, fastboot boot r13 again, 3 minutes nothing, then k2 and k3" & exit /b 10
for /l %%n in (1,1,40) do call :idle
if "%TSS%"=="Running" call :say "NOT READY: the task still runs, k3 again in 2 minutes" & exit /b 14
set "BAD="
set "LB="
set "LBT="
set "LBP="
set "LWI="
set "LWR=-"
set "LBTAG=-"
if exist "%AO%\last.st" for /f "usebackq tokens=1,* delims==" %%a in ("%AO%\last.st") do call :ls1 "%%a" "%%b"
if not "%LB%"=="%CB%" set "BAD=%BAD% task_not_run_this_boot"
if not "%LBT%"=="OK" if not "%LBT%"=="CHILD" set "BAD=%BAD% BT_%LBT%"
pnputil /enum-devices /instanceid "%BTID%" /relations > "%AO%\k3-rel.txt" 2>&1
findstr /i /c:"UART_H4" "%AO%\k3-rel.txt" >nul
if errorlevel 1 set "BAD=%BAD% no_radio_child_now"
set "WEXP=SKIP"
if not exist "%A%\WIFI_OFF" set "WEXP=ON"
if "%WEXP%"=="SKIP" if not "%LWI%"=="SKIP" set "BAD=%BAD% WIFI_%LWI%"
if "%WEXP%"=="SKIP" if "%LWR:WIFI_OFF=%"=="%LWR%" set "BAD=%BAD% no_WIFI_OFF_reason"
call :d2
if "%WEXP%"=="SKIP" if "%D2%"=="1" if "%LWR:G1_NO_PCIE=%"=="%LWR%" set "BAD=%BAD% no_G1_reason"
if "%WEXP%"=="ON" if not "%LWI%"=="DONE" set "BAD=%BAD% WIFI_expected_ON_got_%LWI%"
if "%WEXP%"=="ON" if not "%LWI%"=="DONE" call :say "k3: Wi-Fi armed but %LWI%, reason:%LWR%"
if "%WEXP%"=="ON" if "%LWI%"=="DONE" call :say "k3: Wi-Fi ON by the task (DONE%LWR%). radio-ok if not done yet: the 30 minute timer. Then kchg with the cable"
set "QC="
set "QR="
for /f "tokens=1,2 delims=: " %%a in ('sc qc qcwlan 2^>nul') do if /i "%%a"=="START_TYPE" set "QC=%%b"
for /f "tokens=1,2,3" %%a in ('reg query "%SVC%" /v Start 2^>nul') do if /i "%%a"=="Start" set "QR=%%c"
if not "%QC%"=="4" set "BAD=%BAD% sc_qc_%QC%"
if /i not "%QR%"=="0x4" set "BAD=%BAD% reg_start_%QR%"
set "FL=0x0"
for /f "tokens=1,2,3" %%a in ('reg query "%RK%" /v Fails 2^>nul') do if /i "%%a"=="Fails" set "FL=%%c"
if /i not "%FL%"=="0x0" set "BAD=%BAD% Fails_%FL%"
if exist "%A%\DISABLED" set "BAD=%BAD% DISABLED"
if exist "%A%\OFF" set "BAD=%BAD% OFF"
call :cstate
if not "%CSS%"=="Disabled" if not "%CSS%"=="NONE" set "BAD=%BAD% coldfix_%CSS%"
call :tstate
if not "%TSS%"=="Ready" set "BAD=%BAD% task_%TSS%"
set "BQ="
set "BQS="
for /f "tokens=1,2,3" %%a in ('reg query "HKLM\SYSTEM\CurrentControlSet\Services\BTAGService" /v Start 2^>nul') do if /i "%%a"=="Start" set "BQ=%%c"
for /f "tokens=1,2 delims=: " %%a in ('sc query BTAGService 2^>nul') do if /i "%%a"=="STATE" set "BQS=%%b"
if not exist "%A%\HFP_KEEP" if defined BQ if /i not "%BQ%"=="0x4" set "BAD=%BAD% BTAG_Start_%BQ%"
if not exist "%A%\HFP_KEEP" if defined BQ if not "%BQS%"=="1" set "BAD=%BAD% BTAG_state_%BQS%"
rem HFP test (owner TG 2484): before k3 the owner put back the Hands-free box of his headphones by hand, so only BTAGService Disabled is tested.
rem Time from the key press to a NEW connected AudioEndpoint (pnputil, no WMI), 1 s steps up to 120 s, then the owner: volume slider at once? Y N.
set "EPS=SKIP"
set "SLD=-"
if exist "%AO%\cold-%CB%.st" goto :noask
echo.
echo HFP test. The Hands-free box of the headphones must be ON again (put back by hand), the headphones DISCONNECTED now.
choice /c YS /t 300 /d S /m "Run the headphone test now (Y) or skip it (S)"
set "AC=%errorlevel%"
if not "%AC%"=="1" goto :noask
pnputil /enum-devices /class AudioEndpoint /connected > "%AO%\ep-before.txt" 2>&1
set "EPB=0"
for /f "tokens=1" %%a in ('findstr /i /c:"Instance ID" "%AO%\ep-before.txt"') do set /a EPB+=1
echo Press a key, then at once connect the headphones. Up to 120 s are measured.
pause
set "EPS=TIMEOUT"
for /l %%n in (1,1,120) do call :epw %%n
call :say "k3: HFPTEST endpoint_s=%EPS% (connected AudioEndpoint before %EPB%, out\ep-%CB%.txt)"
choice /c YN /m "Was the volume slider there at once when the sound came (Y) or only after a wait (N)"
set "AC=%errorlevel%"
set "SLD=NO"
if "%AC%"=="1" set "SLD=YES"
call :say "k3: HFPTEST slider_at_once=%SLD%"
:noask
set "UPMS="
for /f %%u in ('powershell -NoProfile -Command "[long][Environment]::TickCount -band 4294967295" 2^>nul') do set "UPMS=%%u"
if not defined UPMS set "UPMS=86400000"
wevtutil qe System "/q:*[System[(Provider[@Name='Microsoft-Windows-WHEA-Logger'] or (Provider[@Name='Microsoft-Windows-Kernel-Power'] and EventID=41) or (Provider[@Name='EventLog'] and EventID=6008) or (Provider[@Name='Microsoft-Windows-WER-SystemErrorReporting'] and EventID=1001)) and TimeCreated[timediff(@SystemTime) <= %UPMS%]]]" /f:text > "%AO%\ev-%CB%.txt" 2>&1
set "EVN=0"
for /f "tokens=1,2,*" %%a in ('findstr /i /c:"Event ID:" "%AO%\ev-%CB%.txt"') do set /a EVN+=1
if not "%EVN%"=="0" set "BAD=%BAD% events_this_boot_%EVN%"
set "K3=PASS"
if defined BAD set "K3=FAIL"
if exist "%AO%\cold-%CB%.st" goto :count
>"%AO%\cold-%CB%.st" echo BOOTID=%CB%
>>"%AO%\cold-%CB%.st" echo STATE=%K3%
>>"%AO%\cold-%CB%.st" echo BT=%LBT%
>>"%AO%\cold-%CB%.st" echo BTPOLLS=%LBP%
>>"%AO%\cold-%CB%.st" echo WR=%LWR%
>>"%AO%\cold-%CB%.st" echo WIFIEXP=%WEXP%
>>"%AO%\cold-%CB%.st" echo EVN=%EVN%
>>"%AO%\cold-%CB%.st" echo BTAG=%LBTAG% Start %BQ% state %BQS%
>>"%AO%\cold-%CB%.st" echo HFPTEST=endpoint_s=%EPS%
>>"%AO%\cold-%CB%.st" echo SLIDER=%SLD%
>>"%AO%\cold-%CB%.st" echo BAD=%BAD%
>>"%AO%\cold.txt" echo %CB% %K3% BT=%LBT% BTPOLLS=%LBP%
:count
set "RUN=0"
for /f "usebackq tokens=1,2" %%a in ("%AO%\cold.txt") do call :cnt "%%b"
call :say "k3 %K3%: BT %LBT% after %LBP% polls of 2 s, Wi-Fi %LWI%%LWR%, Start %QC% %QR%, Fails %FL%, bt-coldfix %CSS%"
if defined BAD call :say "k3: problems:%BAD%"
call :say "k3: BTAG %LBTAG%, BTAGService Start %BQ% state %BQS%, HFPTEST endpoint_s=%EPS% slider %SLD%"
call :say "k3: PASS in a row: %RUN% of 3"
if %RUN% GTR 2 call :say "k3: 3 cold starts PASS in a row. bt-coldfix may be deleted later, a separate decision"
call :say "Next: photo of this window. Then kchg with the cable, or the next cold start: shutdown /s /t 0, fastboot boot r13 again, 3 minutes nothing, k3"
if defined BAD exit /b 15
exit /b 0

:ls1
if "%~1"=="BOOTID" set "LB=%~2"
if "%~1"=="BT" set "LBT=%~2"
if "%~1"=="BTPOLLS" set "LBP=%~2"
if "%~1"=="WIFI" set "LWI=%~2"
if "%~1"=="WR" set "LWR=%~2"
if "%~1"=="BTAG" set "LBTAG=%~2"
exit /b 0
rem epw N : step N = about N s after the key (1 s wait, then pnputil); more connected AudioEndpoint than before the key press = the endpoint of the headphones came
:epw
if not "%EPS%"=="TIMEOUT" exit /b 0
ping -n 2 127.0.0.1 >nul
pnputil /enum-devices /class AudioEndpoint /connected > "%AO%\ep-now.txt" 2>&1
set "EPC=0"
for /f "tokens=1" %%a in ('findstr /i /c:"Instance ID" "%AO%\ep-now.txt"') do set /a EPC+=1
if %EPC% GTR %EPB% set "EPS=%~1"
if not "%EPS%"=="TIMEOUT" copy /y "%AO%\ep-now.txt" "%AO%\ep-%CB%.txt" >nul
exit /b 0

:cnt
if "%~1"=="PASS" set /a RUN+=1
if not "%~1"=="PASS" set "RUN=0"
exit /b 0
:idle
call :tstate
if "%TSS%"=="Running" ping -n 4 127.0.0.1 >nul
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
