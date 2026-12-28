@echo off
rem radio-auto.cmd - task \pipa\radio-auto (SYSTEM, start of Windows plus 20 s). Plan: research/big-20261203/wifi-sleep-autostart-plan.md parts 3 to 5.
rem Order: switches OFF and DISABLED, Fails, clean end of the last boot with autostart, then the BT branch, then the Wi-Fi branch.
rem Owner decision TG 2370: the consent word for the Wi-Fi branch is permanent, ONLY with: SMMU RESULT=OK and BDF_OK of THIS boot,
rem   an unclean last boot with autostart (41, 6008, 1001, WHEA, new dump, no 6006 after it) turns the autostart off as the file DISABLED until rearm,
rem   C:\pipa\auto\OFF = all off (BT and Wi-Fi), C:\pipa\auto\WIFI_OFF = Wi-Fi only off, Start=4 on disk always (guard and off-wifi.cmd of s9).
rem Modes: no argument = the task run. sigs = save the baseline of events and dumps now (k1 and rearm).
rem   logon = the run of the second task \pipa\radio-auto-logon (net-auto.cmd): same code and gates, elevated owner session, 45 s after logon.
rem ONCE PER BOOT (18.12): the first run of a BootId makes the folder out\run\BOOTID (mkdir is atomic). Any later run of the same boot, of either task or by hand,
rem   only adds a line to again.txt there: no log, no last.st, no gate, no BT and no Wi-Fi. A run killed midway is not repeated in this boot either.
rem   Test mode: the file GTEST of this boot (k2).
rem ASCII, CRLF. No WMI. reg, pnputil, findstr, ping, wevtutil, fc, certutil; powershell only for the time and the flushed registry write.
rem Every way out is exit 0 for the task (3 = wrong folder or no BootId), the result is in out\last.st.
setlocal EnableExtensions DisableDelayedExpansion
set "A=C:\pipa\auto"
set "AO=C:\pipa\auto\out"
set "RK=HKLM\SOFTWARE\pipa\radio-auto"
set "PEPK=HKLM\SYSTEM\CurrentControlSet\Enum\ACPI\PIPA0002\0\Device Parameters"
set "BTID=ACPI\QCOM0471\0"
set "PFK=HKLM\SYSTEM\CurrentControlSet\Control\Session Manager\Memory Management\PrefetchParameters"
set "WID=PCI\VEN_17CB&DEV_1101&SUBSYS_010817CB&REV_01\4&354DC085&0&0000"
set "WIDB=4&354DC085&0&0000"
set "S9D=C:\pipa\s9"
set "C=C:\pipa\s9\common.cmd"
set "COMSHA=e32e9bcfc5c224b3d64b88727c47d14b0ea8bef5e2c14bf4084c9b43f8b09d52"
set "GUASHA=fde213e4a15fa23e432c20f9c2c2d1e33e1ed6653c4e80d6bd8f369308ce0241"
set "OFFSHA=b593e1599e7fd14499fe0758fb954b1f9452928bf9dc85e71c5ebc882ab4ad74"
set "NETP=C:\pipa\ssh\netpriv.ps1"
set "NETSHA=e71d88ec397e6dcad5bf11284fada1b0107d88cfb84f12c9cfd18a6007745871"
set "AWORD=VA64_UNKNOWN_OK"
if /i not "%~dp0"=="C:\pipa\auto\" exit /b 3
set "RL=task"
if /i "%~1"=="logon" set "RL=logon"
if not exist "%AO%" mkdir "%AO%"
if not exist "%AO%\sig" mkdir "%AO%\sig"
set "TS="
for /f %%t in ('powershell -NoProfile -Command "Get-Date -Format yyyyMMdd-HHmmss" 2^>nul') do set "TS=%%t"
if not defined TS set "TS=notime%RANDOM%"
set "LOG=%AO%\radio-%TS%.log"
set "CB="
for /f "tokens=1,2,3" %%a in ('reg query "%PFK%" /v BootId 2^>nul') do if /i "%%a"=="BootId" set "CB=%%c"
if not defined CB call :log "radio-auto: no BootId, nothing done" & exit /b 3
if /i "%~1"=="sigs" goto :sigmode
set "LGOK=1"
if "%RL%"=="logon" call :logongate
if not "%LGOK%"=="1" exit /b 0
rem ---- GTEST of this boot (k2) is no normal run and needs no lock; everything else runs once per BootId
set "GTHIS="
if "%RL%"=="task" if exist "%A%\GTEST" call :gtread
set "WON=1"
if not "%GTHIS%"=="1" call :once
if not "%WON%"=="1" exit /b 0
call :log "radio-auto start, BootId %CB%"
call :log "started by %RL%"
set "BTR=SKIP"
set "BTN=0"
set "WIFR=SKIP"
set "WR="
set "BTAG=SKIP"
rem ---- switches: OFF first (also before the test mode), then DISABLED, Fails
if exist "%A%\OFF" set "BTR=OFF" & set "WIFR=OFF" & call :log "OFF file: the autostart does nothing" & goto :theend
if "%GTHIS%"=="1" goto :gtest
if exist "%A%\DISABLED" set "BTR=DISABLED" & set "WIFR=DISABLED" & call :log "DISABLED file: the autostart is off until rearm by the owner" & goto :theend
call :rdfails
if not "%FAILS%"=="0" call :disable "Fails=%FAILS% %FWHAT%, a risky step of an earlier run did not finish" & goto :theend

rem ---- owner condition 2: the last boot with autostart ended clean
call :signow
call :clean
if defined UNCLEAN call :disable "unclean end of the last boot with autostart:%UNCLEAN%" & goto :theend
call :log "clean end of the last boot with autostart: ok %CLEANI%"
if not defined SAMEBOOT call :sigsave

rem ---- BT branch, plan 4.3
call :bt
call :log "BT=%BTR% after %BTN% polls"

rem ---- BTAG: HFP off for all BT devices (owner TG 2481), check every run
call :btag

rem ---- Wi-Fi branch, plan 3.2 to 3.4
call :wifi
call :log "WIFI=%WIFR% %WR%"
goto :theend

:theend
>"%AO%\last.st" echo BOOTID=%CB%
>>"%AO%\last.st" echo BT=%BTR%
>>"%AO%\last.st" echo BTPOLLS=%BTN%
>>"%AO%\last.st" echo BTAG=%BTAG%
>>"%AO%\last.st" echo WIFI=%WIFR%
>>"%AO%\last.st" echo WR=%WR%
>>"%AO%\last.st" echo LOG=%LOG%
call :log "radio-auto end, BootId %CB%"
for /f "skip=20" %%f in ('dir /b /o-d "%AO%\radio-*.log"') do del /f /q "%AO%\%%f"
rem after last.st, changes no result: the listed networks become Private (the netpriv tasks may be held back on battery)
if "%WIFR%"=="DONE" call :netpriv
exit /b 0

rem ================= helpers =================
:log
>>"%LOG%" echo %date% %time% %~1
exit /b 0

rem logongate : LGOK=1 only elevated and with the main task there and not disabled. koff deletes the main task, so after koff this run does nothing.
:logongate
set "LGOK=0"
net session >nul 2>&1
if errorlevel 1 exit /b 0
set "LGW=the main task is absent"
schtasks /query /tn "\pipa\radio-auto" /fo csv /nh > "%AO%\tql.txt" 2>&1
if errorlevel 1 goto :logonno
set "LGW=the main task is Disabled"
findstr /i /c:"Disabled" "%AO%\tql.txt" >nul
if not errorlevel 1 goto :logonno
set "LGOK=1"
exit /b 0
:logonno
>"%AO%\logon.st" echo BOOTID=%CB%
>>"%AO%\logon.st" echo STATE=REFUSED
>>"%AO%\logon.st" echo WHY=%LGW%
exit /b 0

rem once : WON=1 only for the first run of this BootId. The folder cannot be made and is not there = nothing is done (the safe side).
:once
set "WON=0"
set "RUNL=%AO%\run\%CB%"
if not exist "%AO%\run" mkdir "%AO%\run" 2>nul
mkdir "%RUNL%" 2>nul && set "WON=1"
if "%WON%"=="1" goto :oncewon
if not exist "%RUNL%" call :log "once: the lock folder of this boot cannot be made, nothing done" & exit /b 0
>>"%RUNL%\again.txt" echo %date% %time% again by %RL%, nothing done
exit /b 0
:oncewon
>"%RUNL%\by.txt" echo BY=%RL%
for /f "delims=" %%d in ('dir /b /ad "%AO%\run" 2^>nul') do if /i not "%%d"=="%CB%" rd /s /q "%AO%\run\%%d"
if "%RL%"=="logon" title pipa radio-auto - do not close this window, it closes itself
if "%RL%"=="logon" echo pipa radio-auto: Wi-Fi and Bluetooth of this boot. Do not close this window, it closes itself in 1 to 4 minutes.
exit /b 0

rem netpriv : only the reviewed file; it waits up to 90 s for the network
:netpriv
if not exist "%NETP%" call :log "netpriv: no %NETP%, skipped" & exit /b 0
call :hash "%NETP%" %NETSHA%
if errorlevel 1 call :log "netpriv: not the reviewed file, skipped" & exit /b 0
powershell -NoProfile -ExecutionPolicy Bypass -File "%NETP%" -WaitSeconds 90 >nul 2>&1
set "RC=%errorlevel%"
call :log "netpriv: exit code %RC% (0 = no listed network is Public), see live\out\netpriv.log"
exit /b 0

rem rv KEY NAME : RV = the third token of reg query (0x.. for a DWORD), empty when absent
:rv
set "RV="
for /f "tokens=1,2,3" %%a in ('reg query "%~1" /v %~2 2^>nul') do if /i "%%a"=="%~2" set "RV=%%c"
exit /b 0

rem rdfails : FAILS = number (0 when absent), FWHAT = what was marked
:rdfails
set "FAILS=0"
set "FWHAT="
call :rv "%RK%" Fails
if defined RV set /a "FAILS=%RV%"
for /f "tokens=1,2,*" %%a in ('reg query "%RK%" /v FailWhat 2^>nul') do if /i "%%a"=="FailWhat" set "FWHAT=%%c"
exit /b 0

rem fails N WHAT : write Fails and FailWhat, RegistryKey.Flush, read back. 0 = written
:fails
powershell -NoProfile -Command "$k=[Microsoft.Win32.Registry]::LocalMachine.CreateSubKey('SOFTWARE\pipa\radio-auto'); $k.SetValue('Fails',%~1,[Microsoft.Win32.RegistryValueKind]::DWord); $k.SetValue('FailWhat','%~2'); $k.Flush(); $k.Close()" >nul 2>&1
call :rdfails
if "%FAILS%"=="%~1" exit /b 0
exit /b 1

rem disable WHY : the file DISABLED, only rearm.cmd of the owner removes it
:disable
>"%A%\DISABLED" echo BOOTID=%CB%
>>"%A%\DISABLED" echo WHY=%~1
>>"%A%\DISABLED" echo The owner decides. rearm.cmd REARM or delete this file.
rem TG 2532: DISABLED also takes back wifi-arm: WIFI_OFF again (copy of wifi-arm, else a new file); Wi-Fi only after rearm and a new wifi-arm
if not exist "%A%\WIFI_OFF" if exist "%AO%\wifi_off.bak" copy /y "%AO%\wifi_off.bak" "%A%\WIFI_OFF" >nul
if not exist "%A%\WIFI_OFF" >"%A%\WIFI_OFF" echo The Wi-Fi branch of radio-auto is off again: DISABLED. wifi-arm only after rearm.
if not exist "%A%\WIFI_OFF" call :log "DISABLED: WIFI_OFF could not be written back"
if exist "%A%\WIFI_OFF" call :log "DISABLED: WIFI_OFF is there, Wi-Fi not armed"
set "BTR=DISABLED"
set "WIFR=DISABLED"
set "WR=%~1"
call :log "DISABLED now: %~1"
exit /b 0

rem signow : newest crash event (41 Kernel-Power, 6008 EventLog, 1001 WER-SystemErrorReporting), newest WHEA event, newest 6006 EventLog, list of dumps
rem Known limit: the word Date: of wevtutil /f:text and the schtasks status words are English. On a localized Windows: DISABLED, the safe side.
:signow
wevtutil qe System "/q:*[System[(Provider[@Name='Microsoft-Windows-Kernel-Power'] and EventID=41) or (Provider[@Name='EventLog'] and EventID=6008) or (Provider[@Name='Microsoft-Windows-WER-SystemErrorReporting'] and EventID=1001)]]" /c:1 /rd:true /f:text > "%AO%\sig\crash.raw" 2>&1
findstr /i /c:"Date:" "%AO%\sig\crash.raw" > "%AO%\sig\crash.now"
wevtutil qe System "/q:*[System[Provider[@Name='Microsoft-Windows-WHEA-Logger']]]" /c:1 /rd:true /f:text > "%AO%\sig\whea.raw" 2>&1
findstr /i /c:"Date:" "%AO%\sig\whea.raw" > "%AO%\sig\whea.now"
wevtutil qe System "/q:*[System[Provider[@Name='EventLog'] and EventID=6006]]" /c:1 /rd:true /f:text > "%AO%\sig\e6006.raw" 2>&1
findstr /i /c:"Date:" "%AO%\sig\e6006.raw" > "%AO%\sig\e6006.now"
rem dumps: one path per line with / for \ (findstr /g treats \ as an escape)
type nul > "%AO%\sig\dumps.now"
for /f "delims=" %%f in ('dir /b /s C:\Windows\Minidump 2^>nul') do call :dl "%%f"
for /f "delims=" %%f in ('dir /b /s C:\Windows\LiveKernelReports 2^>nul') do call :dl "%%f"
for /f "delims=" %%f in ('dir /b C:\Windows\*.DMP 2^>nul') do call :dl "%%f"
exit /b 0
:dl
set "DL=%~1"
>>"%AO%\sig\dumps.now" echo %DL:\=/%
exit /b 0

rem clean : UNCLEAN = list of reasons against the baseline of the last run; no baseline = first run, CLEANI says so
:clean
set "UNCLEAN="
set "CLEANI="
set "SAMEBOOT="
set "NOBASE="
set "SBL="
set "NBB="
if exist "%AO%\sig\nobase.boot" for /f "usebackq tokens=1" %%b in ("%AO%\sig\nobase.boot") do set "NBB=%%b"
if /i "%NBB%"=="%CB%" set "NOBASE=1"
if exist "%AO%\sig\boot.last" for /f "usebackq tokens=1" %%b in ("%AO%\sig\boot.last") do set "SBL=%%b"
if /i "%SBL%"=="%CB%" set "SAMEBOOT=1" & set "CLEANI=(baseline of this boot, checked at its first run, not saved again)" & exit /b 0
if not exist "%AO%\sig\e6006.last" set "NOBASE=1" & set "CLEANI=(first run, baseline only, the Wi-Fi branch stays PASSIVE)" & >"%AO%\sig\nobase.boot" echo %CB%& exit /b 0
for %%x in (crash whea) do call :sigcmp %%x
call :dumpcmp
fc /b "%AO%\sig\e6006.now" "%AO%\sig\e6006.last" >nul 2>&1
set "RC=%errorlevel%"
if "%RC%"=="0" set "UNCLEAN=%UNCLEAN% no_6006_after_it"
for %%z in ("%AO%\sig\e6006.now") do if "%%~zz"=="0" set "UNCLEAN=%UNCLEAN% no_6006_at_all"
exit /b 0
:sigcmp
if not exist "%AO%\sig\%~1.last" set "UNCLEAN=%UNCLEAN% no_baseline_%~1" & exit /b 0
fc /b "%AO%\sig\%~1.now" "%AO%\sig\%~1.last" >nul 2>&1
set "RC=%errorlevel%"
if not "%RC%"=="0" set "UNCLEAN=%UNCLEAN% new_%~1"
exit /b 0

:dumpcmp
if not exist "%AO%\sig\dumps.last" set "UNCLEAN=%UNCLEAN% no_baseline_dumps" & exit /b 0
rem only ADDED lines count: a deleted WER report or dump is not unclean
findstr /v /x /l /g:"%AO%\sig\dumps.last" "%AO%\sig\dumps.now" > "%AO%\sig\dumps.new"
for %%z in ("%AO%\sig\dumps.new") do if not "%%~zz"=="0" set "UNCLEAN=%UNCLEAN% new_dumps"
exit /b 0

:sigsave
for %%x in (crash whea dumps e6006) do copy /y "%AO%\sig\%%x.now" "%AO%\sig\%%x.last" >nul
>"%AO%\sig\boot.last" echo %CB%
exit /b 0

:sigmode
call :signow
call :sigsave
>"%AO%\sig\nobase.boot" echo %CB%
call :log "sigs: baseline of events and dumps saved, BootId %CB%"
exit /b 0

rem ================= BT branch =================
:bt
set "SSEQ="
set "SBOOT="
if exist "%AO%\btseq.txt" for /f "usebackq tokens=1,2 delims==" %%a in ("%AO%\btseq.txt") do call :btseq1 "%%a" "%%b"
call :log "BT: waiting for PEP of this boot, saved Pep_BootSeq %SSEQ% of boot %SBOOT%"
set "BTREADY="
set "BTSTOP="
for /l %%n in (1,1,60) do call :btpoll
if defined BTSTOP set "BTR=NOTREADY_%BTSTOP%" & call :log "BT: Se6_Par %PAR% has no BtEnMode 1, no restart" & exit /b 0
if not defined BTREADY set "BTR=NOTREADY" & call :log "BT: PEP not ready in 120 s, Pep_BootSeq %SEQ% Se6_Durable %DUR% Se6_BtEn %BEN%, no restart" & exit /b 0
>"%AO%\btseq.txt" echo BOOT=%CB%
>>"%AO%\btseq.txt" echo SEQ=%SEQ%
call :log "BT: PEP ready, Pep_BootSeq %SEQ% Se6_Durable %DUR% Se6_BtEn %BEN% Se6_Par %PAR%"
call :btchild "%AO%\bt-rel-before.txt"
if "%CH%"=="1" set "BTR=CHILD" & call :log "BT: radio child UART_H4 present, no restart" & exit /b 0
if "%CH%"=="2" set "BTR=NOPARENT" & call :log "BT: pnputil gave no QCOM0471 record, no restart" & exit /b 0
call :log "BT: no radio child, 20 s more for a late FwInit"
ping -n 21 127.0.0.1 >nul
call :btchild "%AO%\bt-rel-before.txt"
if "%CH%"=="1" set "BTR=CHILD" & call :log "BT: radio child UART_H4 present after 20 s, no restart" & exit /b 0
if "%CH%"=="2" set "BTR=NOPARENT" & call :log "BT: pnputil gave no QCOM0471 record, no restart" & exit /b 0
call :fails 1 BT
if errorlevel 1 set "BTR=NOFLUSH" & call :log "BT: Fails could not be written, no restart" & exit /b 0
copy /y C:\Windows\ServiceState\QcBluetooth\Data\btlog.log "%AO%\btlog-boot.log" >nul 2>&1
reg export "%PEPK%" "%AO%\pep-boot.reg" /y >nul 2>&1
call :log "BT: Fails=1 flushed, pnputil restart-device %BTID%"
pnputil /restart-device "%BTID%" >> "%LOG%" 2>&1
set "RC=%errorlevel%"
ping -n 31 127.0.0.1 >nul
call :btchild "%AO%\bt-rel-after.txt"
set "BTR=FAIL"
if "%CH%"=="1" set "BTR=OK"
call :fails 0 none
call :log "BT: restart-device rc %RC%, after 30 s %BTR%, Fails=%FAILS%"
exit /b 0
:btseq1
if "%~1"=="BOOT" set "SBOOT=%~2"
if "%~1"=="SEQ" set "SSEQ=%~2"
exit /b 0
:btpoll
if defined BTREADY exit /b 0
if defined BTSTOP exit /b 0
set /a BTN+=1
call :rv "%PEPK%" Pep_BootSeq
set "SEQ=%RV%"
call :rv "%PEPK%" Se6_Durable
set "DUR=%RV%"
call :rv "%PEPK%" Se6_BtEn
set "BEN=%RV%"
call :rv "%PEPK%" Se6_Par
set "PAR=%RV%"
set "FRESH=0"
if defined SSEQ if /i not "%SEQ%"=="%SSEQ%" set "FRESH=1"
if defined SSEQ if /i "%SBOOT%"=="%CB%" set "FRESH=1"
if not defined SSEQ if %BTN% GTR 15 set "FRESH=1"
if not defined SEQ set "FRESH=0"
if not defined PAR set "PAR=0x0"
if "%FRESH%"=="1" if not "%PAR:~-2,1%"=="1" set "BTSTOP=BtEnMode" & exit /b 0
if "%FRESH%"=="1" if /i "%DUR%"=="0x1" if /i "%BEN%"=="0x2" set "BTREADY=1" & exit /b 0
ping -n 3 127.0.0.1 >nul
exit /b 0
rem btchild FILE : CH 1 = child UART_H4, 0 = parent without child, 2 = no parent record
:btchild
pnputil /enum-devices /instanceid "%BTID%" /relations > "%~1" 2>&1
set "CH=0"
findstr /i /c:"QCOM0471" "%~1" >nul
if errorlevel 1 set "CH=2"
findstr /i /c:"UART_H4" "%~1" >nul
if not errorlevel 1 set "CH=1"
exit /b 0

rem ================= BTAG (owner TG 2481) =================
rem HFP is off for ALL BT devices through the service Bluetooth Audio Gateway BTAGService Start=4 (k1 sets it once, with a backup).
rem Every run only checks it and logs BTAG=. Windows Update may set it back: then Disabled again, but never with the file HFP_KEEP (hfp-on.cmd).
:btag
call :rv "HKLM\SYSTEM\CurrentControlSet\Services\BTAGService" Start
set "BTS=%RV%"
if not defined BTS set "BTAG=NOSVC" & call :log "BTAG=NOSVC: no BTAGService in the registry" & exit /b 0
if exist "%A%\HFP_KEEP" set "BTAG=KEEP_%BTS%" & call :log "BTAG=KEEP_%BTS%: HFP_KEEP file, Start not changed" & exit /b 0
if /i "%BTS%"=="0x4" set "BTAG=DISABLED" & call :log "BTAG=DISABLED: Start 0x4, HFP off" & exit /b 0
sc config BTAGService start= disabled >> "%LOG%" 2>&1
sc stop BTAGService >> "%LOG%" 2>&1
call :rv "HKLM\SYSTEM\CurrentControlSet\Services\BTAGService" Start
set "BTAG=FAIL_%RV%"
if /i "%RV%"=="0x4" set "BTAG=RESTORED_FROM_%BTS%"
call :log "BTAG=%BTAG%: Start was %BTS%, now %RV%"
exit /b 0

rem ================= Wi-Fi branch =================
rem All gates are read first and logged. WIFI_OFF and G1 give SKIP, the others PASSIVE. Only with no reason the risky part runs.
:wifi
set "WR="
if exist "%A%\WIFI_OFF" set "WR=%WR% WIFI_OFF"
call :rv "HKLM\SYSTEM\CurrentControlSet\Control\Session Manager\Power" HiberbootEnabled
set "HBE=%RV%"
call :rv "HKLM\SYSTEM\CurrentControlSet\Control\Power" HibernateEnabled
set "HIE=%RV%"
set "HFS=no"
if exist C:\hiberfil.sys set "HFS=yes"
call :log "G0: HiberbootEnabled %HBE% HibernateEnabled %HIE% hiberfil.sys %HFS%"
if /i not "%HBE%"=="0x0" set "WR=%WR% G0_HIBERBOOT"
if /i not "%HIE%"=="0x0" set "WR=%WR% G0_HIBERNATE"
if "%HFS%"=="yes" set "WR=%WR% G0_HIBERFIL"
call :log "G0b and G3: clean end of the last boot with autostart and no new dumps were checked before the BT branch"
pnputil /enum-devices /connected /instanceid "%WID%" > "%AO%\wdev.txt" 2>&1
findstr /i /l /c:"%WIDB%" "%AO%\wdev.txt" >nul
if errorlevel 1 set "WR=%WR% G1_NO_PCIE"
if defined NOBASE set "WR=%WR% G0b_NO_BASELINE"
if not defined WR call :wifion & exit /b 0
set "WIFR=PASSIVE"
if not "%WR:WIFI_OFF=%"=="%WR%" set "WIFR=SKIP"
if not "%WR:G1_NO_PCIE=%"=="%WR%" set "WIFR=SKIP"
exit /b 0

rem ---- the risky part, like W7 lines 76 to 137, without a person. Runs only when no gate said no.
:wifion
set "WIFR=PASSIVE"
if not exist "%C%" set "WR= no_s9_common" & exit /b 0
call :hash "%C%" %COMSHA%
if errorlevel 1 set "WR= s9_common_sha" & exit /b 0
call :hash "%S9D%\guard-wifi.cmd" %GUASHA%
if errorlevel 1 set "WR= s9_guard_sha" & exit /b 0
call :hash "%S9D%\off-wifi.cmd" %OFFSHA%
if errorlevel 1 set "WR= s9_off_sha" & exit /b 0
set "MYCB=%CB%"
call "%C%" init radio-auto
if errorlevel 1 set "WR= s9_init" & exit /b 0
if /i not "%CB%"=="%MYCB%" set "WR= s9_bootid" & exit /b 0
set "S9LOG=%LOG%"
set "ST=%AO%\radio-auto.state"
rem lock: one run per boot, and never in a boot where the manual wifi-on was used
call "%C%" rdst "%ST%"
if /i "%OB%"=="%CB%" set "WR= already_ran_this_boot_%OS%" & exit /b 0
call "%C%" rdst "%OUT%\wifi-on.state"
if /i "%OB%"=="%CB%" set "WR= LOCK_manual_wifi_on_this_boot" & exit /b 0
call "%C%" rdst "%A%\radio.lock"
if /i "%OB%"=="%CB%" set "WR= LOCK_radio_lock_this_boot" & exit /b 0
call "%C%" mark "%A%\radio.lock" LOCKED
call "%C%" rdst "%A%\radio.lock"
if /i not "%OB%"=="%CB%" set "WR= LOCK_not_written" & exit /b 0
rem G2: files reviewed, qcwlan STOPPED, Start=4 on disk
call "%C%" wisha
if errorlevel 1 set "WR= G2_wlan_install_sha" & exit /b 0
call "%C%" srsha
if errorlevel 1 set "WR= G2_smmu_run_sha" & exit /b 0
call "%C%" qstate
if not "%QS%"=="1" set "WR= G2_qcwlan_state_%QS%" & exit /b 0
call "%C%" qstart
if not "%QC%"=="4" call :g2bad & exit /b 0
if /i not "%QR%"=="0x4" call :g2bad & exit /b 0
call "%C%" dev
if errorlevel 1 set "WR= G2_device_id" & exit /b 0
rem charge 15 percent or unknown, no cable gate in the autostart
call "%C%" power
if not "%PCT%"=="-1" if %PCT% LSS 15 set "WR= battery_%PCT%" & exit /b 0
rem G4: BDF table of this boot, reads only
call "%C%" say "radio-auto: smmu-run bdfread"
call "%SR%" bdfread
set "RC=%errorlevel%"
if not "%RC%"=="0" set "WR= G4_bdfread_rc_%RC%" & exit /b 0
findstr /x /c:"VERDICT=BDF_OK" "%BL%" >nul
if errorlevel 1 set "WR= G4_no_BDF_OK" & exit /b 0
findstr /x /c:"BOOTID=%CB%" "%BL%" >nul
if errorlevel 1 set "WR= G4_bdf_other_boot" & exit /b 0
copy /y "%BL%" "%AO%\bdf-last.txt" >nul
rem the mark: BEGIN and Fails=1 flushed, from here every way out goes through :wfail or ends with DONE
call "%C%" mark "%ST%" BEGIN
call "%C%" rdst "%ST%"
if /i not "%OB%"=="%CB%" set "WR= BEGIN_not_written" & exit /b 0
if not "%OS%"=="BEGIN" set "WR= BEGIN_not_written" & exit /b 0
call :fails 1 WIFI
if errorlevel 1 set "WHY=Fails could not be written" & goto :wfail
set "WIFR=FAIL"
call "%C%" say "radio-auto: BEGIN and Fails=1, G5 smmu-run readmin with the consent word of TG 2370"
call "%SR%" readmin %AWORD%
set "RC=%errorlevel%"
if not "%RC%"=="0" set "WHY=readmin exit code %RC%" & goto :wfail
findstr /x /c:"RESULT=OK" "%MK%" >nul
if errorlevel 1 set "WHY=the SMMU marker has no RESULT OK" & goto :wfail
findstr /x /c:"BOOTID=%CB%" "%MK%" >nul
if errorlevel 1 set "WHY=the SMMU marker is from another boot" & goto :wfail
copy /y "%MK%" "%AO%\smmu-ok.txt" >nul
call "%C%" qstate
if not "%QS%"=="1" set "WHY=qcwlan is not STOPPED after readmin, state %QS%" & goto :wfail
set "DN=0"
if exist "%AO%\done.cnt" for /f "usebackq tokens=1" %%d in ("%AO%\done.cnt") do set "DN=%%d"
if exist "%A%\NOTIMER" set "DN=99"
set "SDRC=0"
if %DN% LSS 3 call :timer
if not "%SDRC%"=="0" set "WHY=the safety timer was not set, shutdown exit code %SDRC%" & goto :wfail
call "%C%" say "radio-auto: pnputil disable-device"
pnputil /disable-device "%ID%" >> "%LOG%" 2>&1
set "RC=%errorlevel%"
if not "%RC%"=="0" set "WHY=disable-device exit code %RC%" & goto :wfail
call "%C%" qstate
if not "%QS%"=="1" set "WHY=qcwlan is not STOPPED after disable-device" & goto :wfail
call "%C%" say "radio-auto: wlan-install enable, Start=3 for some seconds"
call "%WI%" enable
set "RC=%errorlevel%"
if not "%RC%"=="0" set "WHY=wlan-install enable exit code %RC%" & goto :wfail
call "%C%" qstart
if not "%QC%"=="3" set "WHY=sc qc shows %QC% and not 3 after enable" & goto :wfail
if /i not "%QR%"=="0x3" set "WHY=the registry shows %QR% and not 0x3 after enable" & goto :wfail
if exist "%OUT%\guard.armed" del /f /q "%OUT%\guard.armed"
if exist "%OUT%\guard.armed" set "WHY=the old guard file cannot be deleted" & goto :wfail
if exist "%OUT%\guard.done" del /f /q "%OUT%\guard.done"
if exist "%OUT%\guard.done" set "WHY=the old guard.done cannot be deleted" & goto :wfail
start "radio guard" /min cmd /c C:\pipa\s9\guard-wifi.cmd
for /l %%n in (1,1,20) do if not exist "%OUT%\guard.armed" ping -n 2 127.0.0.1 >nul
if not exist "%OUT%\guard.armed" set "WHY=the guard did not start" & goto :wfail
call "%C%" say "radio-auto: pnputil enable-device, the driver starts now"
pnputil /enable-device "%ID%" >> "%LOG%" 2>&1
set "RC=%errorlevel%"
if not "%RC%"=="0" set "WHY=enable-device exit code %RC%" & goto :wfail
for /l %%n in (1,1,20) do call :wait4
if not "%QS%"=="4" set "WHY=qcwlan is not RUNNING after 20 tries" & goto :wfail
call "%C%" say "radio-auto: qcwlan is RUNNING"
ping -n 4 127.0.0.1 >nul
call "%S9D%\off-wifi.cmd"
if errorlevel 1 set "WHY=off-wifi.cmd: Start is NOT 4" & goto :wfail
for /l %%n in (1,1,60) do if not exist "%OUT%\guard.done" ping -n 3 127.0.0.1 >nul
call "%C%" rdst "%OUT%\guard.done"
if not "%OB%"=="%CB%" set "WHY=the guard did not finish in this boot" & goto :wfail
if not "%OS%"=="RC0" set "WHY=the guard ended with %OS%" & goto :wfail
call "%C%" mark "%ST%" DONE
call :fails 0 none
set /a DN+=1
>"%AO%\done.cnt" echo %DN%
set "WIFR=DONE"
set "WR= Fails=%FAILS% done=%DN%"
call "%C%" say "radio-auto: DONE, RUNNING and Start=4, guard RC0"
exit /b 0

:timer
call "%C%" say "radio-auto: warm-up run, safety timer 30 minutes, radio-ok.cmd cancels it"
shutdown /s /t 1800
set "SDRC=%errorlevel%"
exit /b 0

:wfail
call "%C%" mark "%ST%" FAIL
call "%S9D%\off-wifi.cmd"
set "WIFR=FAIL"
set "WR= %WHY%"
call "%C%" say "radio-auto: FAIL, %WHY%. Fails stays 1, the next run makes DISABLED. Next boot ONLY D2, first off.cmd"
exit /b 0

:g2bad
call "%S9D%\off-wifi.cmd"
call :fails 1 G2
call :disable "G2: Start was not 4 on disk at the start, sc qc %QC% registry %QR%"
set "WIFR=PASSIVE"
exit /b 0

:wait4
if "%QS%"=="4" exit /b 0
call "%C%" qstate
if not "%QS%"=="4" ping -n 2 127.0.0.1 >nul
exit /b 0

rem hash FILE SHA : 0 = the file has this sha256
:hash
set "H="
for /f "skip=1 tokens=*" %%h in ('certutil -hashfile "%~1" SHA256 2^>nul') do if not defined H set "H=%%h"
if defined H set "H=%H: =%"
if /i "%H%"=="%~2" exit /b 0
exit /b 1

rem ================= test mode (k2, D2 only) =================
rem GTEST of this boot: start the s9 guard like the Wi-Fi branch, write gtest.st, then MODE exit = end at once, MODE end = wait 150 s for schtasks /end.
:gtread
set "GB="
set "GM="
for /f "usebackq tokens=1,2 delims==" %%a in ("%A%\GTEST") do call :gt1 "%%a" "%%b"
del /f /q "%A%\GTEST"
if /i "%GB%"=="%CB%" set "GTHIS=1" & exit /b 0
call :log "GTEST of another boot %GB% deleted, normal run"
exit /b 0
:gtest
pnputil /enum-devices /connected /instanceid "%WID%" > "%AO%\wdev.txt" 2>&1
findstr /i /l /c:"%WIDB%" "%AO%\wdev.txt" >nul
if not errorlevel 1 call :gtst NOT_D2 & exit /b 0
call :hash "%C%" %COMSHA%
if errorlevel 1 call :gtst NO_S9 & exit /b 0
call :hash "%S9D%\guard-wifi.cmd" %GUASHA%
if errorlevel 1 call :gtst NO_S9 & exit /b 0
call :hash "%S9D%\off-wifi.cmd" %OFFSHA%
if errorlevel 1 call :gtst NO_S9 & exit /b 0
if exist "%S9D%\out\guard.armed" del /f /q "%S9D%\out\guard.armed"
if exist "%S9D%\out\guard.done" del /f /q "%S9D%\out\guard.done"
call :log "GTEST %GM%: start the s9 guard from the task"
start "radio guard" /min cmd /c C:\pipa\s9\guard-wifi.cmd
for /l %%n in (1,1,20) do if not exist "%S9D%\out\guard.armed" ping -n 2 127.0.0.1 >nul
if not exist "%S9D%\out\guard.armed" call :gtst NOGUARD & exit /b 0
call :gtst STARTED
if /i "%GM%"=="end" ping -n 151 127.0.0.1 >nul
call :log "GTEST %GM%: the task process ends now"
exit /b 0
:gt1
if "%~1"=="BOOTID" set "GB=%~2"
if "%~1"=="MODE" set "GM=%~2"
exit /b 0
:gtst
>"%AO%\gtest.st" echo BOOTID=%CB%
>>"%AO%\gtest.st" echo MODE=%GM%
>>"%AO%\gtest.st" echo STATE=%~1
call :log "GTEST %GM%: %~1"
exit /b 0
