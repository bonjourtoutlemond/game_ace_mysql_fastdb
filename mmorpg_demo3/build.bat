@echo off
setlocal EnableExtensions EnableDelayedExpansion

for %%I in ("%~dp0.") do set "DEMO_ROOT=%%~fI"
set "BUILD_DIR=%DEMO_ROOT%\build"
set "BIN_DIR=%DEMO_ROOT%\bin"

set "BUILD_TYPE=Release"
set "GENERATOR="
set "EXTRA_CMAKE="
set "GENERATOR_PLATFORM="
set "CLEAN=0"
set "VS_ROOT="
set "DEMO_LOG_USE_KFIFO=OFF"
set "DEMO_LOG_KFIFO_CAPACITY=8192"
set "DEMO_LOG_FLUSH_INTERVAL_MS=1000"

:parse_args
if "%~1"=="" goto done_args
if /I "%~1"=="-Debug" (
    set "BUILD_TYPE=Debug"
    shift
    goto parse_args
)
if /I "%~1"=="-Release" (
    set "BUILD_TYPE=Release"
    shift
    goto parse_args
)
if /I "%~1"=="--gen" (
    set "GENERATOR=%~2"
    shift
    shift
    goto parse_args
)
if /I "%~1"=="--mysql-root" (
    set "EXTRA_CMAKE=%EXTRA_CMAKE% -DMYSQL_ROOT:PATH=%~2"
    shift
    shift
    goto parse_args
)
if /I "%~1"=="--log-kfifo" (
    set "DEMO_LOG_USE_KFIFO=ON"
    shift
    goto parse_args
)
if /I "%~1"=="--log-kfifo-capacity" (
    set "DEMO_LOG_KFIFO_CAPACITY=%~2"
    shift
    shift
    goto parse_args
)
if /I "%~1"=="--log-flush-ms" (
    set "DEMO_LOG_FLUSH_INTERVAL_MS=%~2"
    shift
    shift
    goto parse_args
)
if /I "%~1"=="--clean" (
    set "CLEAN=1"
    shift
    goto parse_args
)
if /I "%~1"=="-h" goto usage
if /I "%~1"=="--help" goto usage
echo [build] Unknown argument: %~1
goto usage

:done_args
where cl >nul 2>nul
if errorlevel 1 (
    if exist "%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" (
        for /f "usebackq delims=" %%I in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do (
            set "VS_ROOT=%%I"
        )
        if defined VS_ROOT (
            if exist "!VS_ROOT!\VC\Auxiliary\Build\vcvars64.bat" (
                echo [build] Loading MSVC environment: !VS_ROOT!
                call "!VS_ROOT!\VC\Auxiliary\Build\vcvars64.bat" >nul
            )
        )
    )
)

if "%GENERATOR%"=="" (
    where ninja >nul 2>nul
    if errorlevel 1 (
        where nmake >nul 2>nul
        if errorlevel 1 (
            cmake --help | findstr /C:"Visual Studio 17 2022" >nul
            if errorlevel 1 (
                cmake --help | findstr /C:"Visual Studio 16 2019" >nul
                if errorlevel 1 (
                    set "GENERATOR=NMake Makefiles"
                ) else (
                    set "GENERATOR=Visual Studio 16 2019"
                )
            ) else (
                set "GENERATOR=Visual Studio 17 2022"
            )
        ) else (
            set "GENERATOR=NMake Makefiles"
        )
    ) else (
        set "GENERATOR=Ninja"
    )
)

echo %GENERATOR% | findstr /C:"Visual Studio" >nul
if not errorlevel 1 set "GENERATOR_PLATFORM=-A x64"

if "%CLEAN%"=="1" (
    echo [build] Cleaning %BUILD_DIR%
    if exist "%BUILD_DIR%" rmdir /s /q "%BUILD_DIR%"
)

if not exist "%BUILD_DIR%" mkdir "%BUILD_DIR%"

echo [build] Generator: %GENERATOR%
echo [build] Configure: %DEMO_ROOT% -^> %BUILD_DIR%
cmake -S "%DEMO_ROOT%" -B "%BUILD_DIR%" -G "%GENERATOR%" %GENERATOR_PLATFORM% -DCMAKE_BUILD_TYPE=%BUILD_TYPE% -DDEMO_ENABLE_IO_URING=OFF -DDEMO_LOG_USE_KFIFO=%DEMO_LOG_USE_KFIFO% -DDEMO_LOG_KFIFO_CAPACITY=%DEMO_LOG_KFIFO_CAPACITY% -DDEMO_LOG_FLUSH_INTERVAL_MS=%DEMO_LOG_FLUSH_INTERVAL_MS% %EXTRA_CMAKE%
if errorlevel 1 (
    echo [build] CMake configure failed. Check Boost / MYSQL_ROOT / third_party\mysql / third_party\hiredis_install.
    exit /b 1
)

echo [build] Building %BUILD_TYPE%...
cmake --build "%BUILD_DIR%" --config %BUILD_TYPE%
if errorlevel 1 (
    echo [build] Build failed.
    exit /b 1
)

echo.
echo [build] Done. Binaries are in: %BIN_DIR%
echo [build] Start demo: scripts\start_demo.bat
echo [build] Start one client: bin\game_client.exe --port 5001 --login alice
exit /b 0

:usage
echo Usage: build.bat [options]
echo Options:
echo   -Debug / -Release         Build type, default Release
echo   --gen "Generator Name"    Example: "Ninja" or "Visual Studio 17 2022"
echo   --mysql-root PATH         MySQL root, default C:/Program Files/MySQL/MySQL Server 8.4
echo                            If omitted, CMake also checks third_party\mysql first.
echo   --log-kfifo              Use bounded kfifo-style ring queue for async logs
echo   --log-kfifo-capacity N    Queue capacity for --log-kfifo, default 8192
echo   --log-flush-ms N          Batch log flush interval, default 1000; 0 wakes on every log
echo   --clean                   Remove build directory before configure
echo   -h / --help               Show help
echo.
echo MySQL client bundle:
echo   scripts\install_mysql_client_third_party.ps1 -MysqlRoot "C:\Path\To\MySQL Or MariaDB" -Force
echo.
echo hiredis Redis client bundle:
echo   scripts\install_hiredis_third_party.ps1 -Force
exit /b 0
