@echo off
rem pipa-woa release v0.1 DRAFT: removes what install.cmd added (reads C:\pipa-release\state.json). Run as administrator.
net session >nul 2>&1
if errorlevel 1 echo Run this as administrator.& exit /b 3
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0install.ps1" -Uninstall %*
exit /b %errorlevel%
