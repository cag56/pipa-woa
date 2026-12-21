@echo off
rem off.cmd - put qcwlan back to Start=4 and prove it in two ways. Safe at any time, also in D2. Does not stop a running driver, does not shut down.
rem Exit 0 = Start 4 proven or no service at all. 20 = Start is NOT 4: do not shut down.
setlocal EnableExtensions DisableDelayedExpansion
if not defined S9LOG call "%~dp0common.cmd" init off
if not defined S9LOG exit /b 20
set "C=%~dp0common.cmd"
call "%C%" say "off: writing Start=4 for qcwlan and reading it back"
set "OK4=0"
for /l %%n in (1,1,5) do call :try %%n
if not "%OK4%"=="1" goto :bad
call "%C%" say "off: OK, %WHY%"
exit /b 0

:try
if "%OK4%"=="1" exit /b 0
sc qc qcwlan >nul 2>&1
set "RC=%errorlevel%"
reg query "%SVC%" >nul 2>&1
if errorlevel 1 if "%RC%"=="1060" set "WHY=there is no qcwlan service" & set "OK4=1" & exit /b 0
if "%~1"=="1" if exist "%WI%" call "%WI%" disable
if not "%~1"=="1" reg add "%SVC%" /v Start /t REG_DWORD /d 4 /f
call "%C%" qstart
if "%QC%"=="4" if /i "%QR%"=="0x4" set "WHY=Start=4 in sc qc and in the registry" & set "OK4=1"
if not "%OK4%"=="1" ping -n 3 127.0.0.1 >nul
exit /b 0

:bad
color 4F
call "%C%" say "off: ERROR, Start is NOT 4. sc qc %QC%, registry %QR%"
echo.
echo ################################################################
echo ##                                                            ##
echo ##   START IS NOT 4.  DO NOT SHUT DOWN.  DO NOT PRESS POWER   ##
echo ##                                                            ##
echo ################################################################
echo If k4 ran in the last 30 minutes, type first: shutdown /a
echo Type off again. Then by hand, until sc qc shows 4:
echo   reg add %SVC% /v Start /t REG_DWORD /d 4 /f
echo   sc qc qcwlan
echo Still not 4 after 15 minutes: shutdown /a, shutdown /s /t 0. The next boot is ONLY D2, first command off.
exit /b 20
