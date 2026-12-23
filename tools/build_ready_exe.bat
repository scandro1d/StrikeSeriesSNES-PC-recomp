@echo off
rem Builds StrikeCollection.exe without any ROM, for the release zip: the games' code is added on the
rem player's PC by "StrikeCollection.exe --prepare" (src\prepare.c). make_release.ps1 runs this.
rem usage: build_ready_exe.bat BUILD_FOLDER   (needs Python 3 and Visual Studio Build Tools)
setlocal
cd /d "%~dp0.." || exit /b 1
set "OUT=%~f1"
if "%~1"=="" (echo usage: build_ready_exe.bat BUILD_FOLDER & exit /b 1)
set "PYTHON=py -3"
py -3 --version >nul 2>&1 || set "PYTHON=python"
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSDIR=%%i"
call "%VSDIR%\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
set "PATH=%ProgramFiles%\LLVM\bin;%VSDIR%\VC\Tools\Llvm\x64\bin;%VSDIR%\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin;%VSDIR%\Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja;%PATH%"
set "CC=cl"
set "RCC=rc"
where clang-cl >nul 2>&1 && (set "CC=clang-cl" & set "RCC=llvm-rc")
for %%g in (ds js us) do %PYTHON% -I tools\recomp.py - "%OUT%\gen" --prefix %%g --stub || exit /b 1
cmake -S . -B "%OUT%\build" -G Ninja -DGEN_DIR="%OUT:\=/%/gen" -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=%CC% -DCMAKE_RC_COMPILER=%RCC% || exit /b 1
ninja -C "%OUT%\build" || exit /b 1
