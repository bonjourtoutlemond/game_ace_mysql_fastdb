@echo off
setlocal

cd /d "%~dp0"
powershell -ExecutionPolicy Bypass -File "%~dp0stop_demo.ps1" %*

echo.
echo Demo stop script finished with exit code %ERRORLEVEL%.
pause

