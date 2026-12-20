@echo off
rem Patient Zero: Restore. Runs Setup-PatientZero.ps1 next to this file with Windows PowerShell.
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0Setup-PatientZero.ps1" -Action Restore %*
echo.
pause
