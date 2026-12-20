@echo off
rem Patient Zero: Uninstall. Runs Setup-PatientZero.ps1 next to this file with Windows PowerShell.
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0Setup-PatientZero.ps1" -Action Uninstall %*
echo.
pause
