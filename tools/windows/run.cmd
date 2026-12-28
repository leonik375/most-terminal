@echo off
setlocal EnableExtensions DisableDelayedExpansion
set "WORK=%LOCALAPPDATA%\MOST-dev"
if not exist "%WORK%\desktop-build\most-terminal.exe" set "WORK=E:\MOST-dev-mostbuild"
if not exist "%WORK%\desktop-build\most-terminal.exe" (
    echo MOST Terminal is missing. Run tools\windows\build.cmd first.
    exit /b 1
)
set "PATH=%WORK%\msys64\ucrt64\bin;%PATH%"
cd /d "%WORK%\desktop-build" || exit /b 1
start "" "%WORK%\desktop-build\most-terminal.exe"
