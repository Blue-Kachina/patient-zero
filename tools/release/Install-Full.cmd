@echo off
rem Patient Zero: Install with both optional OBS modules: the patient-zero-follow companion
rem (OBS recording follows the Cubase transport; docs/12) and the patient-zero-panel dock
rem (View > Docks > Patient Zero; docs/13). Runs Setup-PatientZero.ps1 with Windows PowerShell.
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0Setup-PatientZero.ps1" -Action Install -Follow -Panel %*
echo.
pause
