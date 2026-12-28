@echo off
rem pipa-woa release v0.1 DRAFT installer. Run on the tablet (Windows, test signing ON) as administrator.
rem Everything is done by install.ps1 (plan, Y/N, log). Usage: install.cmd [-Components audio,touch-pen,brightness,charging] [-DryRun]
net session >nul 2>&1
if errorlevel 1 echo Run this as administrator.& exit /b 3
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0install.ps1" %*
exit /b %errorlevel%
