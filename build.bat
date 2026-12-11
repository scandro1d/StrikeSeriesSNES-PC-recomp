@echo off
rem Build the Strike Series SNES Collection: recompile each game's ROM to C, compile everything into
rem one program, and put StrikeCollection.exe in this folder. builder.exe runs this for you.
rem usage: build.bat [Release|Debug] [targets...]
rem ROMs: the paths in roms.txt (lines "ds=C:\path\file.sfc", written by builder.exe), otherwise the
rem usual file names in this folder. A game whose ROM is missing is built without it (greyed out).
setlocal
cd /d "%~dp0" || exit /b 1
set "CONFIG=%~1"
if "%CONFIG%"=="" set "CONFIG=Release"

set "ROM_ds=Desert Strike - Return to the Gulf (USA).sfc"
set "ROM_js=Jungle Strike (USA).sfc"
set "ROM_us=Urban Strike (USA).sfc"
if exist roms.txt for /f "usebackq tokens=1,* delims==" %%a in ("roms.txt") do set "ROM_%%a=%%b"

rem ---- Python 3 (runs the recompiler)
if defined PYTHON goto have_python
py -3 --version >nul 2>&1
if not errorlevel 1 (set "PYTHON=py -3" & goto have_python)
python --version >nul 2>&1
if not errorlevel 1 (set "PYTHON=python" & goto have_python)
echo Python 3 not found. Install it from https://www.python.org/downloads/ and try again.
exit /b 1
:have_python

rem ---- Visual Studio C++ build tools
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" goto no_vs
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSDIR=%%i"
if "%VSDIR%"=="" goto no_vs
call "%VSDIR%\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
set "PATH=%ProgramFiles%\LLVM\bin;%VSDIR%\VC\Tools\Llvm\x64\bin;%VSDIR%\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin;%VSDIR%\Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja;%PATH%"

rem clang-cl when installed (Visual Studio "C++ Clang tools" or LLVM), otherwise MSVC
set "CC=cl"
set "RCC=rc"
set "BUILD=build\%CONFIG%-msvc"
where clang-cl >nul 2>&1
if not errorlevel 1 (set "CC=clang-cl" & set "RCC=llvm-rc" & set "BUILD=build\%CONFIG%")
echo Compiler: %CC%

rem ---- recompile each game. Entry points discovered while playing (entries_found_ID.txt, written
rem next to the exe) are folded into config\entries_ID.txt, so every rebuild recompiles more code.
if not exist config mkdir config
echo STEP 1/5: Recompiling Desert Strike
call :recomp ds || exit /b 1
echo STEP 2/5: Recompiling Jungle Strike
call :recomp js || exit /b 1
echo STEP 3/5: Recompiling Urban Strike
call :recomp us || exit /b 1
echo STEP 4/5: Compiling

if not exist "%BUILD%\build.ninja" cmake -S . -B "%BUILD%" -G Ninja -DCMAKE_BUILD_TYPE=%CONFIG% -DCMAKE_C_COMPILER=%CC% -DCMAKE_RC_COMPILER=%RCC% || exit /b 1
rem pick up new / removed generated files
cmake "%BUILD%" >nul || exit /b 1
shift
set "TARGETS="
:collect
if "%~1"=="" goto build
set "TARGETS=%TARGETS% %1"
shift
goto collect
:build
ninja -C "%BUILD%" %TARGETS% || exit /b 1

rem the collection lives in this folder (settings, save states and screenshots go here too)
if exist "%BUILD%\StrikeCollection.exe" (
  copy /y "%BUILD%\StrikeCollection.exe" . >nul || exit /b 1
  copy /y "%BUILD%\SDL2.dll" . >nul || exit /b 1
)
rem the launcher / menu font and click, taken from your ROMs (nothing from the games is in the source)
echo STEP 5/5: Taking the menu font and click from the ROMs
if exist StrikeCollection.exe call :make_ui
echo BUILD OK
exit /b 0

:recomp
setlocal enabledelayedexpansion
set "G=%~1"
set "R=!ROM_%G%!"
if not exist "!R!" (
  echo %G%: ROM not found ^("!R!"^) - built without this game
  %PYTHON% -I tools\recomp.py - gen --prefix %G% --stub || exit /b 1
  exit /b 0
)
set "ENTRIES=--entries config\entries_%G%.txt"
if exist "%BUILD%\entries_found_%G%.txt" set "ENTRIES=!ENTRIES! --entries %BUILD%\entries_found_%G%.txt"
if exist "entries_found_%G%.txt" set "ENTRIES=!ENTRIES! --entries entries_found_%G%.txt"
%PYTHON% -I tools\recomp.py "!R!" gen --prefix %G% !ENTRIES! --save-entries config\entries_%G%.txt || exit /b 1
if exist "%BUILD%\entries_found_%G%.txt" del "%BUILD%\entries_found_%G%.txt"
if exist "entries_found_%G%.txt" del "entries_found_%G%.txt"
exit /b 0

:make_ui
set "UI_DS=-"
set "UI_US=-"
if exist "%ROM_ds%" set "UI_DS=%ROM_ds%"
if exist "%ROM_us%" set "UI_US=%ROM_us%"
%PYTHON% -I tools\make_ui.py StrikeCollection.exe "%UI_DS%" "%UI_US%"
exit /b 0

:no_vs
echo Visual Studio C++ build tools not found. Install "Build Tools for Visual Studio" from
echo https://visualstudio.microsoft.com/downloads/ with the "Desktop development with C++" workload.
exit /b 1
