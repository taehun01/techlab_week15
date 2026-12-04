@echo off
setlocal
REM shift also moves %0, so keep the script folder before parsing arguments.
set "ScriptDir=%~dp0"
set "NoPause="

:ParseArgs
if "%~1"=="" goto ArgsDone
if /I "%~1"=="--no-pause" set "NoPause=1"
shift
goto ParseArgs
:ArgsDone

powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%ScriptDir%Setup\Build\GenerateProjects.ps1"
set "GenerateExitCode=%ERRORLEVEL%"

echo.
if not defined NoPause pause
exit /b %GenerateExitCode%
