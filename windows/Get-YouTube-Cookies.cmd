@echo off
REM Double-click this to copy your YouTube sign-in to cookies.txt for ReplayOS.
REM It just launches get-cookies.ps1 in the same folder.
title YouTube sign-in for ReplayOS
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0get-cookies.ps1" %*
echo.
pause
