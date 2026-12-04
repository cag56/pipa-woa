@echo off
rem smmu-run.cmd - pipasmmu 1.0.0.5: readback of the apps SMMU (PCIe0, SID 0x1C00 and 0x1C01) and the marker C:\pipa\smmu\smmu-ok.txt.
rem Run from an ELEVATED cmd in C:\pipa\smmu\ (this script and pipasmmu.sys side by side).
rem
rem   smmu-run.cmd install            create the service pipasmmu (kernel, demand start), all switches 0. Touches no hardware.
rem   smmu-run.cmd check              default. Changes nothing: service, switches, last run, marker.
rem   smmu-run.cmd readmin            read only run. The only registers: ID0, ID1, the SMR and S2CR tables, SCTLR of the bank of the display stream 0x820.
rem   smmu-run.cmd read               the same run as readmin since 1.0.0.5. Nothing else of the SMMU is read in any mode, also not in write.
rem   smmu-run.cmd readmin VA64_UNKNOWN_OK   (or read) the same run. The word means: you know that VA64, FSR and CBAR of the display bank are NOT read
rem                                   and accept it. Without the word a good mapping ends with code 0x30 and NO marker.
rem   smmu-run.cmd write PCIE_ONLY DISPLAY_CB VA64_UNKNOWN_OK   route 0x1C00 and 0x1C01 to the bank of the display stream (S2CR, then SMR, mask 0),
rem                                   then the readback and the marker. All three words are required, the last one is the same confirmation.
rem                                   Once per boot. REFUSED if a qcwlan service exists and its Start is not 4 (wlan-install.cmd disable first).
rem                                   The last run in this boot must be readmin or read of the same pipasmmu.sys (SHA256) with DispCode 0x1:
rem                                   one SMR for 0x820, TRANS, SCTLR M=0. Any other run in between, or uninstall, needs a new readmin.
rem                                   No bypass; the driver checks the same except the file hash.
rem   smmu-run.cmd write PCIE_ONLY    (new context bank) is gone since 1.0.0.5: it had to read foreign context banks. Refused, nothing is touched.
rem   smmu-run.cmd bdfread            BDF to SID table of the PCIe0 wrapper (PARF): gates (power, 4 clocks, link L0), dump, verdict. No SMMU access, no
rem                                   writes, the marker stays. BDF_OK = what Linux programs. BDF_ZERO and BDF_OTHER are answers, not errors.
rem   smmu-run.cmd bdfwrite BDF_TABLE write that table (256 entries, only entry 0x15 is not 0), readback, old values back if it differs. Nothing in the
rem                                   SMMU. The last run in this boot must be bdfread of the same pipasmmu.sys. Own counter, once per boot. The
rem                                   qcwlan gate is the same as for write. Deletes the marker: run readmin afterwards. CFG bit 0 is never changed.
rem   smmu-run.cmd again              clear the stop left by a run that never came back (hang, 0x124). Only after a review.
rem   smmu-run.cmd uninstall          stop and delete the service. A mapping made by write stays until the reboot.
rem
rem Marker (contract v2, read by wlan-install.cmd): deleted before every run, written as a new file only after RESULT OK.
rem   FORMAT=2, BOOTID=0x.., BASETIME=0x.., RESULT=OK, SID1C00=idx,smr,s2cr, SID1C01=idx,smr,s2cr, CB=n   one per line, ASCII, CRLF.
rem Any doubt: no smmu-ok.txt, the reason is in smmu-last.txt. Log: C:\pipa\smmu\out\. Exit codes: 0 OK, 1 not OK, 2 usage, 3 failed.
setlocal EnableExtensions EnableDelayedExpansion
set "HERE=%~dp0"
set "MODE=%~1"
if not defined MODE set "MODE=check"
set "DIR=C:\pipa\smmu"
set "OUT=%DIR%\out"
set "MK=%DIR%\smmu-ok.txt"
set "MKT=%DIR%\smmu-ok.tmp"
set "LAST=%DIR%\smmu-last.txt"
set "SVC=HKLM\SYSTEM\CurrentControlSet\Services\pipasmmu"
set "PAR=%SVC%\Parameters"
set "RUN=%SVC%\Run"
set "PF=HKLM\SYSTEM\CurrentControlSet\Control\Session Manager\Memory Management\PrefetchParameters"
net session >nul 2>&1
if errorlevel 1 echo [x] Run this from an elevated Administrator cmd.& exit /b 3
if not exist "%OUT%" mkdir "%OUT%"
if not exist "%OUT%" echo [x] cannot create %OUT%& exit /b 3
set "TS="
for /f %%t in ('powershell -NoProfile -Command "Get-Date -Format yyyyMMdd-HHmmss" 2^>nul') do set "TS=%%t"
if not defined TS set "TS=notime%RANDOM%"
set "LOG=%OUT%\smmu-%TS%-%MODE%.log"
call :say "smmu-run %MODE% %~2 %~3 start %TS%"
if /i "%MODE%"=="check" goto :check
if /i "%MODE%"=="install" goto :install
if /i "%MODE%"=="uninstall" goto :uninstall
if /i "%MODE%"=="again" goto :again
set "RDM="
set "WRM=0"
set "CBM=0"
set "VAO=0"
set "BDR=0"
set "BDW=0"
set "WSHA="
if /i "%MODE%"=="read" set "RDM=2"
if /i "%MODE%"=="readmin" set "RDM=2"
if /i "%MODE%"=="write" set "RDM=2"& set "WRM=1"
if /i "%MODE%"=="bdfread" set "RDM=0"& set "BDR=1"
if /i "%MODE%"=="bdfwrite" set "RDM=0"& set "WRM=1"& set "BDW=1"
if not defined RDM goto :usage
if "%BDR%%BDW%"=="00" goto :nolast
rem a BDF run never leaves the result of an older one
set "LAST=%OUT%\bdf-last.txt"
if exist "!LAST!" del /f /q "!LAST!" >nul 2>&1
if exist "!LAST!" call :say "[x] the old bdf-last.txt cannot be deleted, nothing done" & exit /b 3
:nolast
if "%BDW%"=="1" if not "%~2"=="BDF_TABLE" call :say "bdfwrite needs the second word BDF_TABLE" & goto :usage
if "%BDW%"=="1" goto :run
if not "%BDR%"=="0" goto :run
if "%WRM%"=="1" goto :wwords
if "%~2"=="" goto :run
if not "%~2"=="VA64_UNKNOWN_OK" call :say "the second word can only be VA64_UNKNOWN_OK" & goto :usage
set "VAO=1"
goto :run
:wwords
if not "%~2"=="PCIE_ONLY" call :say "write needs the second word PCIE_ONLY" & goto :usage
if "%~3"=="" call :say "[x] a new context bank is not possible since 1.0.0.5: it needs reads of foreign context banks. Nothing done. Use DISPLAY_CB." & exit /b 2
if not "%~3"=="DISPLAY_CB" call :say "the third word can only be DISPLAY_CB" & goto :usage
if not "%~4"=="VA64_UNKNOWN_OK" call :say "[x] VA64 of the display bank is UNKNOWN, it is not read. If it is 0, DMA above 4 GB faults. Nothing done. To accept it: 4th word VA64_UNKNOWN_OK" & exit /b 2
set "CBM=1"
set "VAO=1"
goto :run

:usage
echo usage: smmu-run.cmd check or install or readmin or read or readmin VA64_UNKNOWN_OK or write PCIE_ONLY DISPLAY_CB VA64_UNKNOWN_OK or bdfread or bdfwrite BDF_TABLE or again or uninstall
exit /b 2

:install
if /i not "%HERE%"=="%DIR%\" call :say "[x] copy this folder to %DIR% and run it there" & exit /b 3
if not exist "%DIR%\pipasmmu.sys" call :say "[x] pipasmmu.sys is missing" & exit /b 3
sc query pipasmmu >nul 2>&1
if not errorlevel 1 call :say "[x] the service exists: smmu-run.cmd uninstall first" & exit /b 3
sc create pipasmmu type= kernel start= demand error= normal binPath= "%DIR%\pipasmmu.sys" DisplayName= "pipa SMMU readback" >>"%LOG%" 2>&1
if errorlevel 1 call :say "[x] sc create failed" & exit /b 3
call :disarm
reg add "%PAR%" /v Open /t REG_DWORD /d 0 /f >>"%LOG%" 2>&1
call :say "[ok] service created, demand start, switches 0. Next: smmu-run.cmd readmin"
exit /b 0

:uninstall
call :delmarker
if errorlevel 1 exit /b 3
call :disarm
sc stop pipasmmu >>"%LOG%" 2>&1
call :settle
sc delete pipasmmu >>"%LOG%" 2>&1
call :say "[ok] sc delete errorlevel !errorlevel!, marker deleted"
exit /b 0

:again
call :get "%PAR%" Open OP
call :get "%PAR%" Step SP
call :get "%PAR%" At AP
call :say "Open !OP! Step !SP! At !AP! before"
reg add "%PAR%" /v Open /t REG_DWORD /d 0 /f >>"%LOG%" 2>&1
call :say "[ok] Open cleared"
exit /b 0

:check
sc query pipasmmu >nul 2>&1
if errorlevel 1 call :say "[i] service pipasmmu is not installed" & exit /b 0
for %%v in (SmmuRead SmmuWrite PcieOnly SmmuCbMode SmmuVaOk BdfRead BdfWrite Open Step At LastCode) do call :get "%PAR%" %%v X& call :say "[i] Parameters %%v = !X!"
call :get "%SVC%" Start X
call :say "[i] Start = !X! (0x3 = demand, expected)"
for %%v in (Build BootId Code Reason WriteResult SID1C00 SID1C01 CB CbNote DisplayCb Va64 DispCode FreeFirst FreeIdx Flushes FlushMs BdfVerdict Bdf00 Bdf15 BdfCfg) do call :get "%RUN%" %%v X& call :say "[i] Run %%v = !X!"
if exist "%MK%" (call :say "[i] marker exists:" & type "%MK%") else call :say "[i] no marker"
exit /b 0

:run
if not "%BDR%"=="1" call :delmarker
if exist "%MK%" if not "%BDR%"=="1" exit /b 3
sc query pipasmmu >nul 2>&1
if errorlevel 1 call :say "[x] service not installed: smmu-run.cmd install" & exit /b 3
if not "%WRM%"=="1" goto :run2
call :wlangate
if errorlevel 1 call :fail "qcwlan service exists and Start is not 0x4: wlan-install.cmd disable first" & exit /b 3
if not "%BDW%"=="1" goto :nobdf
call :bdfgate
if errorlevel 1 call :fail "bdfwrite refused, nothing started: !DWHY!" & exit /b 3
goto :run2
:nobdf
if not "%CBM%"=="1" goto :run2
call :dispgate
if errorlevel 1 call :fail "DISPLAY_CB refused, nothing started: !DWHY!" & exit /b 3
:run2
sc stop pipasmmu >>"%LOG%" 2>&1
call :settle
reg delete "%RUN%" /f >>"%LOG%" 2>&1
call :get "%RUN%" Code CODE
if defined CODE call :fail "the old result could not be deleted" & exit /b 3
call :disarm
call :get "%PAR%" SmmuWrite X
if not "!X!"=="0x0" call :fail "the switches cannot be set" & exit /b 3
reg add "%PAR%" /v SmmuRead /t REG_DWORD /d %RDM% /f >>"%LOG%" 2>&1
if "%VAO%"=="1" reg add "%PAR%" /v SmmuVaOk /t REG_DWORD /d 1 /f >>"%LOG%" 2>&1
if "%BDR%"=="1" reg add "%PAR%" /v BdfRead /t REG_DWORD /d 1 /f >>"%LOG%" 2>&1
rem BdfWrite first and read back: without it SmmuWrite would mean an SMMU write
reg add "%PAR%" /v BdfWrite /t REG_DWORD /d %BDW% /f >>"%LOG%" 2>&1
call :get "%PAR%" BdfWrite X
if not "!X!"=="0x%BDW%" call :disarm & call :fail "BdfWrite cannot be set" & exit /b 3
if "%WRM%"=="1" (
  reg add "%PAR%" /v SmmuCbMode /t REG_DWORD /d %CBM% /f >>"%LOG%" 2>&1
  call :get "%PAR%" SmmuCbMode X
  if not "!X!"=="0x%CBM%" call :disarm & call :fail "SmmuCbMode cannot be set" & exit /b 3
  call :get "%PAR%" SmmuVaOk X
  if not "!X!"=="0x%VAO%" call :disarm & call :fail "SmmuVaOk cannot be set" & exit /b 3
  reg add "%PAR%" /v PcieOnly /t REG_DWORD /d 1 /f >>"%LOG%" 2>&1
  reg add "%PAR%" /v SmmuWrite /t REG_DWORD /d 1 /f >>"%LOG%" 2>&1
)
call :hash
if defined WSHA if not "!H!"=="!WSHA!" call :disarm & call :fail "pipasmmu.sys changed during this run, nothing started" & exit /b 3
sc start pipasmmu >>"%LOG%" 2>&1
if errorlevel 1 (
  call :disarm
  call :fail "sc start failed, see the log: signature or test signing"
  exit /b 3
)
set "CODE="
set "SHA=!H!"
for /l %%i in (1,1,15) do if not defined CODE (
  call :get "%RUN%" Code CODE
  if not defined CODE ping -n 2 127.0.0.1 >nul
)
rem the file behind a readmin, read or bdfread, kept in the volatile Run key: the gates of DISPLAY_CB and bdfwrite compare it
set "KEEP=%BDR%"
if "%RDM%%WRM%"=="20" set "KEEP=1"
if "!KEEP!"=="1" if defined CODE if defined SHA reg add "%RUN%" /v SysSha /t REG_SZ /d !SHA! /f >>"%LOG%" 2>&1
reg query "%RUN%" >>"%LOG%" 2>&1
reg query "%PAR%" >>"%LOG%" 2>&1
reg query "%RUN%"
sc stop pipasmmu >>"%LOG%" 2>&1
call :disarm
if not defined CODE call :fail "no result from the driver" & exit /b 3
call :get "%RUN%" Reason WHY
call :get "%RUN%" WriteResult WRES
if "%WRM%"=="1" call :wrstate
if not "%BDR%%BDW%"=="00" goto :bdfend
call :notes
if "!CODE!"=="0x30" call :say "[i] the mapping is there and M=0, but VA64 is UNKNOWN: no marker. To accept that: smmu-run.cmd readmin VA64_UNKNOWN_OK"
if "!CODE!"=="0x32" call :say "[i] the SIDs use a bank that is not the display one. It is never read here, so there is no verdict and no marker."
if "!CODE!"=="0x8e" call :say "[x] a new context bank is not possible since 1.0.0.5"
if "!CODE!"=="0x8f" call :say "[x] the confirmation SmmuVaOk was missing"
if not "!CODE!"=="0x1" call :fail "driver code !CODE! !WHY! !WRES!" & exit /b 1

rem the driver says OK: check every field again before the marker
call :get "%RUN%" SID1C00 S0
call :get "%RUN%" SID1C01 S1
call :get "%RUN%" CB CB
call :get "%RUN%" BootId RB
call :get "%RUN%" BaseTime RT
call :get "%PF%" BootId BB
call :get "%PF%" BaseTime BT
if not defined BB call :fail "no BootId" & exit /b 1
if not defined BT call :fail "no BaseTime" & exit /b 1
if not "!BB!"=="!RB!" call :fail "BootId of the driver differs" & exit /b 1
if not "!BT!"=="!RT!" call :fail "BaseTime of the driver differs" & exit /b 1
call :num "!CB!"
if errorlevel 1 call :fail "CB is not a number" & exit /b 1
call :sid "!S0!" 0x80001C00
if errorlevel 1 call :fail "SID1C00 field !S0!" & exit /b 1
set "I0=!IDX!"
call :sid "!S1!" 0x80001C01
if errorlevel 1 call :fail "SID1C01 field !S1!" & exit /b 1
if not "!S0:*,0x80001C00,=!"=="!S1:*,0x80001C01,=!" call :fail "the two S2CR differ" & exit /b 1
if "!IDX!"=="!I0!" call :fail "both SIDs have the same index" & exit /b 1
del /f /q "%MKT%" >nul 2>&1
if exist "%MKT%" call :fail "the temp marker cannot be deleted" & exit /b 3
>"%MKT%" (
  echo FORMAT=2
  echo BOOTID=!BB!
  echo BASETIME=!BT!
  echo RESULT=OK
  echo SID1C00=!S0!
  echo SID1C01=!S1!
  echo CB=!CB!
)
set "LN=0"
for /f "usebackq delims=" %%l in ("%MKT%") do set /a LN+=1
if not "!LN!"=="7" del /f /q "%MKT%" >nul 2>&1 & call :fail "marker has !LN! lines" & exit /b 3
move /y "%MKT%" "%MK%" >nul
if not exist "%MK%" call :fail "marker not created" & exit /b 3
copy /y "%MK%" "%LAST%" >nul
rem only in smmu-last.txt: the marker keeps exactly the 7 lines of contract v2
>>"%LAST%" echo VA64=UNKNOWN
>>"%LAST%" echo VA64_UNKNOWN_ACCEPTED=%VAO%
call :say "[ok] RESULT OK, marker written:"
type "%MK%"
type "%MK%" >>"%LOG%"
exit /b 0

rem bdfend : report of bdfread and bdfwrite. Own file out\bdf-last.txt, the marker smmu-ok.txt is not touched here
:bdfend
for %%v in (BdfVerdict BdfBefore BdfCfg BdfNonZero Bdf00 Bdf15 BdfLtssm BdfGcc) do call :get "%RUN%" %%v X& call :say "[i] %%v = !X!"
if "!CODE!"=="0x60" call :say "[x] PCIe0 power domain off or controller in reset. PARF was not touched."
if "!CODE!"=="0x61" call :say "[x] a PCIe0 clock is off or has no vote, see BdfGcc: GDSCR BCR VOTE CFG_AHB AUX SLV_AXI MSTR_AXI. PARF was not touched."
if "!CODE!"=="0x62" call :say "[x] the PCIe link is not in L0. The table was not touched."
if "!CODE!"=="0x64" call :say "[x] CFG bit 0 BYPASS is 1: the table is not used. Not cleared, only the table is allowed. Nothing written."
if "!CODE!"=="0x6b" call :say "[x] the old table could not be saved to the registry. Nothing written."
if "!CODE!"=="0x6c" call :say "[x] HW_CTL is 1 in CFG_AHB or SLV_AXI: the clock can stop in the middle. Nothing written. Do not write in this state."
if "!CODE!"=="0x69" call :say "[STOP] the old table is NOT back. Do not enable qcwlan: shut down completely."
>"%LAST%" echo MODE=%MODE%
>>"%LAST%" echo WHEN=%TS%
call :get "%RUN%" BootId X
>>"%LAST%" echo BOOTID=!X!
call :get "%RUN%" BaseTime X
>>"%LAST%" echo BASETIME=!X!
call :get "%RUN%" BdfVerdict X
>>"%LAST%" echo VERDICT=!X!
>>"%LAST%" echo CODE=!CODE!
call :say "BDF result: !X! code !CODE!"
if not "!CODE!"=="0x1" exit /b 1
if "%BDW%"=="1" call :say "[i] the marker was deleted before the run: smmu-run.cmd readmin makes a new one"
exit /b 0

rem wlangate : 0 = no qcwlan service, or every one has Start 0x4. Anything else, also an unreadable Start = 1
:wlangate
set "WG=0"
for /f "delims=" %%k in ('reg query "HKLM\SYSTEM\CurrentControlSet\Services" /k /f "qcwlan" 2^>nul ^| findstr /i /l /c:"\Services\qcwlan"') do call :wg1 "%%k"
reg query "HKLM\SYSTEM\CurrentControlSet\Services\qcwlan" >nul 2>&1
if not errorlevel 1 call :wg1 "HKLM\SYSTEM\CurrentControlSet\Services\qcwlan"
exit /b %WG%
:wg1
call :get "%~1" Start X
call :say "[i] %~1 Start = !X!"
if not "!X!"=="0x4" set "WG=1"
exit /b 0

rem dispgate : 0 = the last run of this boot is a readmin or read of this very pipasmmu.sys that found the display bank good. DWHY = reason
:dispgate
set "DWHY=the last run in this boot is not readmin or read, run smmu-run.cmd readmin"
call :get "%RUN%" Code X
if not defined X exit /b 1
call :get "%RUN%" ReadSeen X
if not "!X!"=="0x2" exit /b 1
call :get "%RUN%" WriteSeen X
if not "!X!"=="0x0" exit /b 1
call :get "%RUN%" DispCode X
call :get "%RUN%" DisplayCb Y
set "DWHY=the display bank is not usable, DispCode !X!, !Y!"
if not "!X!"=="0x1" exit /b 1
call :samedrv
exit /b !errorlevel!

rem bdfgate : 0 = the last run of this boot is a bdfread of this very pipasmmu.sys that dumped the table
:bdfgate
set "DWHY=the last run in this boot is not bdfread, run smmu-run.cmd bdfread"
call :get "%RUN%" Code C1
if not defined C1 exit /b 1
call :get "%RUN%" BdfReadSeen X
if not "!X!"=="0x1" exit /b 1
call :get "%RUN%" WriteSeen X
if not "!X!"=="0x0" exit /b 1
set "DWHY=bdfread did not end with BDF_OK, BDF_ZERO or BDF_OTHER, code !C1!"
set "OKC="
for %%c in (0x1 0x65 0x66) do if "!C1!"=="%%c" set "OKC=1"
if not defined OKC exit /b 1
call :samedrv
exit /b !errorlevel!

rem samedrv : the last run is from this boot, by driver 1.0.0.5, and pipasmmu.sys on the disk is still that file
:samedrv
set "DWHY=the last run is not from this boot"
call :get "%RUN%" BootId X
call :get "%PF%" BootId Y
if not defined X exit /b 1
if not "!X!"=="!Y!" exit /b 1
call :get "%RUN%" Build X
set "DWHY=the driver of the last run is not 1.0.0.5, Build !X!"
if not "!X!"=="0x1000005" exit /b 1
set "DWHY=pipasmmu.sys is not the file of the last run, run readmin or bdfread again"
call :get "%RUN%" SysSha X
call :hash
if not defined X exit /b 1
if not defined H exit /b 1
if /i not "!X!"=="!H!" exit /b 1
set "WSHA=!H!"
exit /b 0

rem hash : H = SHA256 of pipasmmu.sys, exactly 64 hex digits, else empty
:hash
set "H="
for /f "skip=1 tokens=*" %%h in ('certutil -hashfile "%DIR%\pipasmmu.sys" SHA256 2^>nul') do if not defined H set "H=%%h"
if not defined H exit /b 0
set "H=!H: =!"
if "!H:~63,1!"=="" set "H="& exit /b 0
if not "!H:~64!"=="" set "H="& exit /b 0
for /f "delims=0123456789abcdefABCDEF" %%x in ("!H!") do set "H="
exit /b 0

rem wrstate : result of a write and the stop conditions
:wrstate
call :say "write result: !WRES!"
set "BADW="
for %%v in (NotRestored CbKept Blocked) do call :get "%RUN%" %%v X& call :wr1 %%v "!X!"
if defined BADW call :say "[STOP] not fully rolled back:!BADW!. Do not continue, do not enable qcwlan: shut down completely."
if defined BADW exit /b 0
if "!WRES!"=="BDF_OK" exit /b 0
call :get "%RUN%" Writes X
set "TRV=WriteTried"
if "%BDW%"=="1" set "TRV=BdfTried"
call :get "%SVC%\Boot" !TRV! Y
if "!X!"=="0x0" if "!Y!"=="0x0" call :say "[i] refused before the first write, the attempt of this boot is not used"
if "!X!"=="0x0" if "!Y!"=="0x0" exit /b 0
if defined WRES if not "!WRES!"=="OK" if not "!WRES!"=="EXISTS" call :say "[STOP] the write failed. No second try in this boot: shut down completely first."
exit /b 0
:wr1
if "%~2"=="" exit /b 0
if not "%~2"=="0x0" set "BADW=!BADW! %~1=%~2"
exit /b 0

rem notes : facts about the display bank (CbNote, smmu_core.h SM_N_). Text only, changes no result and no marker
:notes
call :get "%RUN%" DisplayCb X
if defined X call :say "[i] display CB: !X!"
set "NT="
call :get "%RUN%" CbNote NT
if not defined NT exit /b 0
set /a "N1=NT & 1, N2=NT & 2, N16=NT & 16, N32=NT & 32" 2>nul
if "!N1!"=="0" exit /b 0
call :say "[i] the PCIe SIDs use the context bank of the display stream 0x820, CbNote !NT!"
if not "!N2!"=="0" call :say "[WARN] CFCFG=1: a DMA fault stalls PCIe and, with HUPCF=0, the display too. The screen can freeze, possible hang."
call :say "[WARN] VA64, FSR and CBAR of this bank are UNKNOWN, they are not read. If VA64 is 0, every DMA above 4 GB faults and stalls."
if not "!N16!"=="0" call :say "[WARN] SCTLR has attribute bits, they act also with M=0"
if not "!N32!"=="0" call :say "[WARN] other streams use this bank too, a stall would stop them"
exit /b 0

rem sid "idx,smr,s2cr" wanted-smr : exactly three fields, smr exact, S2CR TRANS to the bank CB. IDX = index
:sid
set "IDX="
set "F2="
set "F3="
set "F4="
for /f "tokens=1-4 delims=," %%a in ("%~1") do (
  set "IDX=%%a"
  set "F2=%%b"
  set "F3=%%c"
  set "F4=%%d"
)
if defined F4 exit /b 1
if not defined F3 exit /b 1
call :num "!IDX!"
if errorlevel 1 exit /b 1
if not "!F2!"=="%~2" exit /b 1
if not "!F3:~0,8!"=="0x000000" exit /b 1
if "!F3:~9,1!"=="" exit /b 1
if not "!F3:~10!"=="" exit /b 1
set "CX="
set /a "CX=!F3!" 2>nul
if not "!CX!"=="!CB!" exit /b 1
exit /b 0

rem num text : 0 if it is 0..999 decimal digits only
:num
set "N=%~1"
if not defined N exit /b 1
if not "!N:~3!"=="" exit /b 1
for /f "delims=0123456789" %%x in ("!N!") do exit /b 1
exit /b 0

rem get key value var : data of a registry value as reg query shows it, empty if there is none
:get
set "%~3="
for /f "tokens=1,2,*" %%a in ('reg query "%~1" /v %~2 2^>nul') do if /i "%%a"=="%~2" set "%~3=%%c"
exit /b 0

:disarm
for %%v in (SmmuWrite PcieOnly SmmuCbMode SmmuVaOk BdfWrite BdfRead SmmuRead) do reg add "%PAR%" /v %%v /t REG_DWORD /d 0 /f >>"%LOG%" 2>&1
exit /b 0

:delmarker
if exist "%MK%" del /f /q "%MK%" >nul 2>&1
if exist "%MKT%" del /f /q "%MKT%" >nul 2>&1
if exist "%MK%" echo [x] the old marker cannot be deleted, nothing done& exit /b 1
exit /b 0

:fail
>"%LAST%" echo RESULT=FAIL
>>"%LAST%" echo WHEN=%TS% %MODE%
>>"%LAST%" echo WHY=%~1
if "%BDR%"=="1" call :say "[x] RESULT FAIL, marker not touched: %~1" & exit /b 0
call :say "[x] RESULT FAIL, no marker: %~1"
exit /b 0

:settle
ping -n 3 127.0.0.1 >nul
exit /b 0

:say
echo %~1
>>"%LOG%" echo %~1
exit /b 0
