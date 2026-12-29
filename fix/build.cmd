@echo off
rem Builds build\version.dll with the newest installed Visual Studio (C++ tools, x64).
setlocal
for /f "usebackq delims=" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -property installationPath`) do set VS=%%i
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
cd /d "%~dp0"
if not exist build mkdir build
rem The C library comes from Windows itself (Windows 10 and later): small file, nothing to install.
set C=cl /nologo /std:c++17 /O1 /GL /Gy /Gw /W4 /MT /DNDEBUG /D_CRT_SECURE_NO_WARNINGS /Fo:build\
set L=/link /LTCG /RELEASE /OPT:REF /OPT:ICF /NODEFAULTLIB:libucrt.lib /DEFAULTLIB:ucrt.lib
%C% /LD second_pool_fix.cpp version_exports.cpp /Fe:build\version.dll %L% /DEF:version.def || exit /b 1
