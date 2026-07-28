@echo off
setlocal EnableExtensions

set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" (
    echo [compile_commands] vswhere.exe not found.
    exit /b 1
)

for /f "usebackq delims=" %%I in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do (
    set "VS_ROOT=%%I"
)

if not defined VS_ROOT (
    echo [compile_commands] Visual Studio C++ tools not found.
    exit /b 1
)

call "%VS_ROOT%\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 (
    echo [compile_commands] Failed to load MSVC environment.
    exit /b 1
)

cmake -S "%~dp0..\mmorpg_demo" -B "%~dp0..\mmorpg_demo\build-clangd-llvm" -G Ninja -DCMAKE_BUILD_TYPE=Debug -DCMAKE_EXPORT_COMPILE_COMMANDS=ON -DCMAKE_CXX_COMPILER="C:/Program Files/LLVM/bin/clang-cl.exe"
if errorlevel 1 (
    echo [compile_commands] CMake configure failed.
    exit /b 1
)

node "%~dp0patch_compile_commands.cjs" "%~dp0..\mmorpg_demo\build-clangd-llvm\compile_commands.json"
if errorlevel 1 (
    echo [compile_commands] Failed to patch compile_commands.json.
    exit /b 1
)

echo [compile_commands] Wrote %~dp0..\mmorpg_demo\build-clangd-llvm\compile_commands.json
