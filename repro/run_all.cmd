@echo off
rem Runs every case, about a minute in total. Small windows may flash.
cd /d "%~dp0"
set T=build\second_pool_repro.exe
if not exist %T% set T=..\bin\repro\second_pool_repro.exe
if not exist %T% (echo Run build.cmd first & exit /b 2)
echo --- control: same work, no new threads
%T% --no-threads
echo --- thread cleans up everything
%T%
echo --- textures deleted by another thread
%T% --delete-outside
echo --- one context handed from thread to thread
%T% --reuse-context
echo --- both
%T% --reuse-context --delete-outside
