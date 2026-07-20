@echo off
setlocal

cd /d "%~dp0"
powershell -ExecutionPolicy Bypass -File "%~dp0start_clients.ps1" %*

echo.
echo Client launcher finished with exit code %ERRORLEVEL%.
if errorlevel 1 pause

