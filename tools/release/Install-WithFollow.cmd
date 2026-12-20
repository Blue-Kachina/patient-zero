@echo off
rem Patient Zero: Install, including the optional patient-zero-follow companion (OBS recording
rem follows the Cubase transport; docs/12). Runs Setup-PatientZero.ps1 with Windows PowerShell.
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0Setup-PatientZero.ps1" -Action Install -Follow %*
echo.
pause
