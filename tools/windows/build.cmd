@echo off
setlocal EnableExtensions DisableDelayedExpansion
if not defined LOCALAPPDATA (
    echo Windows user profile is unavailable. Sign in once as the build account.
    exit /b 1
)
for %%I in ("%~dp0..\..") do set "PROJECT=%%~fI"
set "WORK=%LOCALAPPDATA%\MOST-dev"
if /i "%USERNAME%"=="mostbuild" if exist E:\ set "WORK=E:\MOST-dev-mostbuild"
set "ROOT=%WORK%\msys64"
set "OUT=%PROJECT%\build\windows-setup"
set "MSYSTEM=MSYS"
set "CHERE_INVOKING=1"
set "ARCHIVE=msys2-base-x86_64-20261216.sfx.exe"
set "EXPECTED=a05733f07e50a41649316ed7d850f50ecaf1750b2a1bfba3fd31f9d9dfe41024"
if not exist "%WORK%\" mkdir "%WORK%" || exit /b 1
if not exist "%OUT%\" mkdir "%OUT%" || exit /b 1
cd /d "%WORK%" || exit /b 1
if not exist "tmp\" mkdir tmp || exit /b 1
set "TEMP=%WORK%\tmp"
set "TMP=%TEMP%"
set "LOG=%OUT%\windows-build.log"
echo MOST Windows build. The first run downloads the compiler and Qt.
echo Build log: %LOG%
echo Running > "%OUT%\status.txt" || exit /b 1
call :build > "%LOG%" 2>&1
set "RESULT=%ERRORLEVEL%"
type "%LOG%"
echo Exit code %RESULT% > "%OUT%\status.txt"
if /i not "%~1"=="--unattended" pause
exit /b %RESULT%

:build
echo [1/4] Preparing the private MSYS2 installation
if exist "%ROOT%\usr\bin\bash.exe" goto packages
if exist "%ROOT%\" (
    echo Incomplete installation at "%ROOT%". Please check this folder.
    exit /b 1
)
if exist "%OUT%\%ARCHIVE%" copy /y "%OUT%\%ARCHIVE%" "%WORK%\%ARCHIVE%" >nul
powershell.exe -NoProfile -NonInteractive -Command "$ErrorActionPreference='Stop'; $p=Join-Path $env:WORK $env:ARCHIVE; if (!(Test-Path -LiteralPath $p) -or (Get-FileHash -LiteralPath $p -Algorithm SHA256).Hash -ne $env:EXPECTED) { $ProgressPreference='SilentlyContinue'; [Net.ServicePointManager]::SecurityProtocol=[Net.SecurityProtocolType]::Tls12; Invoke-WebRequest -UseBasicParsing -Uri ('https://repo.msys2.org/distrib/x86_64/'+$env:ARCHIVE) -OutFile $p }; if ((Get-FileHash -LiteralPath $p -Algorithm SHA256).Hash -ne $env:EXPECTED) { throw 'MSYS2 archive checksum mismatch' }"
if errorlevel 1 exit /b 1
"%WORK%\%ARCHIVE%" -y "-o%WORK%" || exit /b 1

:packages
set "BASH=%ROOT%\usr\bin\bash.exe"
set "BIN=%ROOT%\ucrt64\bin"
set "PACKAGES=openssh mingw-w64-ucrt-x86_64-{gcc,cmake,ninja,qt6-base,libssh,yaml-cpp,libvterm}"
if exist "%BIN%\cmake.exe" (
    "%BASH%" -lc "pacman -Q %PACKAGES%" && goto sources
)
echo [2/4] Installing UCRT64 dependencies
"%BASH%" -lc "exit 0" || exit /b 1
rem A core update can terminate the first shell. Always repeat it in a fresh shell.
"%BASH%" -lc "pacman -Syu --noconfirm"
if errorlevel 1 (
    "%BASH%" -lc "pacman -Syu --noconfirm" || exit /b 1
) else (
    "%BASH%" -lc "pacman -Su --noconfirm" || exit /b 1
)
"%BASH%" -lc "pacman -S --needed --noconfirm %PACKAGES%" || exit /b 1

:sources
echo [3/4] Copying project sources to the guest disk
if not exist "source\" mkdir source || exit /b 1
copy /y "%PROJECT%\CMakeLists.txt" "source\CMakeLists.txt" >nul || exit /b 1
robocopy "%PROJECT%\assets" "source\assets" *.png *.qrc /S /XJ /R:2 /W:1 /NP /NFL /NDL
if errorlevel 8 exit /b 1
for %%D in (src tests) do (
    robocopy "%PROJECT%\%%D" "source\%%D" *.h *.cpp *.cmake CMakeLists.txt /S /XJ /R:2 /W:1 /NP /NFL /NDL
    if errorlevel 8 exit /b 1
)
echo [4/4] Building and testing MOST on Windows
set "PATH=%BIN%;%PATH%"
"%BIN%\cmake.exe" --version || exit /b 1
"%BIN%\g++.exe" --version || exit /b 1
"%BIN%\cmake.exe" -S source -B desktop-build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_COMPILER=g++.exe -DMOST_PORTABLE_TESTS_ONLY=OFF -DMOST_BUILD_DESKTOP=ON -DBUILD_TESTING=ON || exit /b 1
"%BIN%\cmake.exe" --build desktop-build --parallel 2 || exit /b 1
rem Use the toolchain OpenSSH for offline ssh -G checks.
set "PATH=%BIN%;%ROOT%\usr\bin;%PATH%"
"%BIN%\ctest.exe" --test-dir desktop-build --no-tests=error --output-on-failure
exit /b %ERRORLEVEL%
