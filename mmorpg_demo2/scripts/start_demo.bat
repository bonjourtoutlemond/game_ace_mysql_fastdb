@echo off
setlocal

cd /d "%~dp0"
powershell -ExecutionPolicy Bypass -File "%~dp0start_demo.ps1" %*

echo.
echo Demo server script finished with exit code %ERRORLEVEL%.
if errorlevel 1 pause

