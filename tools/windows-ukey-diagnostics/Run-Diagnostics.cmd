@echo off
setlocal
title U-key read-only device diagnostics
echo U-key VID 096E / PID A010 device diagnostics
echo Leave the token connected. No administrator rights are required.
echo This only reads device status and writes reports beside this tool.
echo.
choice /C BDU /N /M "Connection: [B] bridge, [D] direct USB, [U] unsure: "
set "CONNECTION_MODE=Unspecified"
if errorlevel 3 goto mode_selected
if errorlevel 2 set "CONNECTION_MODE=Direct"
if errorlevel 2 goto mode_selected
if errorlevel 1 set "CONNECTION_MODE=Bridge"
:mode_selected
set "PS_EXE=%SystemRoot%\System32\WindowsPowerShell\v1.0\powershell.exe"
rem A 32-bit caller on 64-bit Windows must bypass System32 redirection.
if exist "%SystemRoot%\Sysnative\WindowsPowerShell\v1.0\powershell.exe" set "PS_EXE=%SystemRoot%\Sysnative\WindowsPowerShell\v1.0\powershell.exe"
if not exist "%PS_EXE%" (
    echo ERROR: Windows PowerShell was not found.
    pause
    exit /b 1
)
"%PS_EXE%" -NoLogo -NoProfile -ExecutionPolicy Bypass -File "%~dp0Collect-UKeyDiagnostics.ps1" -ConnectionMode "%CONNECTION_MODE%"
set "RESULT=%ERRORLEVEL%"
echo.
if not "%RESULT%"=="0" echo Collection failed. Keep this window's error message for troubleshooting.
echo Press any key to close this window.
pause >nul
exit /b %RESULT%
