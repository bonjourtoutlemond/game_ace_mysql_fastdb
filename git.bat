@echo off
setlocal EnableExtensions EnableDelayedExpansion

cd /d "%~dp0"

if not exist "logs" mkdir "logs"

if not defined GIT_BAT_LOGGING (
    for /f %%I in ('powershell -NoProfile -Command "Get-Date -Format yyyyMMdd_HHmmss"') do set "LOG_STAMP=%%I"
    if not defined LOG_STAMP set "LOG_STAMP=%RANDOM%"
    set "LOG_FILE=%CD%\logs\git_!LOG_STAMP!.log"
    set "GIT_BAT_LOGGING=1"

    echo [INFO] Writing log to "!LOG_FILE!"
    call "%~f0" %* > "!LOG_FILE!" 2>&1
    set "EXIT_CODE=!ERRORLEVEL!"

    type "!LOG_FILE!"
    echo.
    echo [INFO] Persistent log: "!LOG_FILE!"
    exit /b !EXIT_CODE!
)

set "REMOTE_URL=https://github.com/bonjourtoutlemond/game_ace_mysql_fastdb.git"
set "BRANCH=main"

echo ============================================================
echo git.bat started at %DATE% %TIME%
echo Workdir: %CD%
echo Remote : %REMOTE_URL%
echo Branch : %BRANCH%
echo ============================================================
echo.

set "GIT_EXE="
for /f "delims=" %%G in ('where git.exe 2^>nul') do if not defined GIT_EXE set "GIT_EXE=%%G"
if not defined GIT_EXE if exist "C:\Program Files\Git\cmd\git.exe" set "GIT_EXE=C:\Program Files\Git\cmd\git.exe"
if not defined GIT_EXE if exist "C:\Program Files\Git\bin\git.exe" set "GIT_EXE=C:\Program Files\Git\bin\git.exe"

if not defined GIT_EXE (
    echo [ERROR] git.exe was not found in PATH.
    echo Install Git for Windows first: https://git-scm.com/download/win
    exit /b 1
)

echo [INFO] Using git executable:
echo   !GIT_EXE!
echo [INFO] Git version:
"!GIT_EXE!" --version
echo.

if not exist ".git" (
    echo [INFO] Initializing git repository...
    "!GIT_EXE!" init
    if errorlevel 1 goto :fail
) else (
    echo [INFO] Existing git repository found.
)

echo [INFO] Setting branch to %BRANCH%...
"!GIT_EXE!" branch -M %BRANCH%
if errorlevel 1 goto :fail

"!GIT_EXE!" remote get-url origin >nul 2>nul
if errorlevel 1 (
    echo [INFO] Adding remote origin...
    "!GIT_EXE!" remote add origin %REMOTE_URL%
    if errorlevel 1 goto :fail
) else (
    echo [INFO] Updating remote origin...
    "!GIT_EXE!" remote set-url origin %REMOTE_URL%
    if errorlevel 1 goto :fail
)

echo [INFO] Remote configuration:
"!GIT_EXE!" remote -v
echo.

echo [INFO] Checking whether origin/%BRANCH% exists...
"!GIT_EXE!" ls-remote --exit-code --heads origin %BRANCH%
if not errorlevel 1 (
    echo [INFO] Pulling existing remote branch origin/%BRANCH%...
    "!GIT_EXE!" pull origin %BRANCH% --allow-unrelated-histories --no-edit
    if errorlevel 1 (
        echo.
        echo [ERROR] Pull failed. Resolve conflicts, then run git.bat again.
        goto :diagnose_fail
    )
) else (
    echo [INFO] Remote branch origin/%BRANCH% was not found or could not be checked.
    echo [INFO] Continuing; push will report auth/network/repository errors if any.
)
echo.

echo [INFO] Staging files...
"!GIT_EXE!" add .
if errorlevel 1 goto :diagnose_fail

echo [INFO] Current status:
"!GIT_EXE!" status --short
echo.

set "MSG=Initial commit: ACE MySQL FastDB MMORPG demo"
if not "%~1"=="" set "MSG=%~1"

"!GIT_EXE!" diff --cached --quiet
if errorlevel 1 (
    echo [INFO] Creating commit: %MSG%
    "!GIT_EXE!" commit -m "%MSG%"
    if errorlevel 1 (
        echo.
        echo [ERROR] Commit failed. If git asks for identity, run:
        echo   git config --global user.name "your-name"
        echo   git config --global user.email "your-email@example.com"
        goto :diagnose_fail
    )
) else (
    echo [INFO] Nothing staged to commit.
)
echo.

echo [INFO] Local commits:
"!GIT_EXE!" log --oneline --decorate -5
echo.

echo [INFO] Pushing to GitHub...
"!GIT_EXE!" push -u origin %BRANCH%
if errorlevel 1 (
    echo.
    echo [ERROR] Push failed. Check GitHub login/permission for:
    echo   %REMOTE_URL%
    echo.
    echo Common fixes:
    echo   1. Make sure this GitHub repository exists.
    echo   2. Make sure your account can push to it.
    echo   3. Run: gh auth login
    echo   4. Or push once from Git Bash and finish browser authentication.
    goto :diagnose_fail
)

echo.
echo [OK] Done.
exit /b 0

:diagnose_fail
echo.
echo ============================================================
echo Diagnostics
echo ============================================================
echo [DIAG] git status --short --branch
"!GIT_EXE!" status --short --branch
echo.
echo [DIAG] git remote -v
"!GIT_EXE!" remote -v
echo.
echo [DIAG] git config user.name/user.email
"!GIT_EXE!" config --get user.name
"!GIT_EXE!" config --get user.email
echo.
echo [DIAG] credential helper
"!GIT_EXE!" config --show-origin --get-all credential.helper
echo.
echo [DIAG] latest local commits
"!GIT_EXE!" log --oneline --decorate -5
echo.
echo [DIAG] remote heads
"!GIT_EXE!" ls-remote --heads origin
echo.
exit /b 1

:fail
echo.
echo [ERROR] Command failed before diagnostics could complete.
exit /b 1
