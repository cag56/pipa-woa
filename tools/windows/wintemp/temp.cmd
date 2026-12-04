@echo off
rem temp.cmd - runs temp.ps1 next to it. Args are passed on, e.g. temp.cmd -Interval 10 -Log C:\pipa\temp.log
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0temp.ps1" %*
