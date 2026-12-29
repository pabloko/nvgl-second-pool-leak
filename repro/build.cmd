@echo off
rem Builds build\second_pool_repro.exe with the newest installed Visual Studio (C++ tools, x64).
setlocal
for /f "usebackq delims=" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -property installationPath`) do set VS=%%i
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
cd /d "%~dp0"
if not exist build mkdir build
cl /nologo /std:c++17 /O1 /W4 /MT /D_CRT_SECURE_NO_WARNINGS second_pool_repro.cpp /Fo:build\ /Fe:build\second_pool_repro.exe
