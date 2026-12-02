@echo off
rem run-demo.cmd -- start the C++ server + Godot client without fighting
rem PowerShell's execution policy.
rem
rem Why this exists: demo.ps1 is a .ps1 file, and on a default Windows box
rem "restricted" execution policy blocks unsigned scripts:
rem     "demo.ps1 is not digitally signed ... cannot be run on this system"
rem This wrapper calls PowerShell with -ExecutionPolicy Bypass for this one
rem process only, so nothing machine-wide is changed.
rem
rem Usage:  double-click, or  run-demo.cmd [--standard ^| --prototype ^| --region] [port]
rem         Default (no mode): region battle, i.e. the same as --region.

setlocal
rem Default to region battle so double-clicking does not silently enter the old
rem 40-card standard mode. Pass --standard explicitly for the old mode.
set MODE=-Region
if /I "%~1"=="--standard" (
    set MODE=
    shift
)
if /I "%~1"=="--prototype" (
    set MODE=-Prototype
    shift
)
if /I "%~1"=="--region" (
    set MODE=-Region
    shift
)
set PORT=%~1
if "%PORT%"=="" set PORT=9700

powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0demo.ps1" -Port %PORT% %MODE%
if errorlevel 1 (
    echo.
    echo [run-demo] demo.ps1 exited with an error. See the messages above.
    pause
)
endlocal
