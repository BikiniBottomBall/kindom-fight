@echo off
rem Usage: run-demo.cmd [port]
rem --region remains an alias for the same game.
setlocal
if /I "%~1"=="--region" shift
if /I "%~1"=="--standard" goto retired
if /I "%~1"=="--prototype" goto retired
set "PORT=%~1"
if "%PORT%"=="" set "PORT=9700"

powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0demo.ps1" -Port "%PORT%"
if errorlevel 1 (
    echo.
    echo [run-demo] demo.ps1 exited with an error. See the messages above.
    pause
    exit /b 1
)
exit /b 0

:retired
echo [run-demo] This mode was retired. Use run-demo.cmd to start Hex Region Battle.
pause
exit /b 1
