@echo off
rem Builds dist\MediaCast.exe
setlocal
cd /d "%~dp0"
for /f "usebackq delims=" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -products * -latest -property installationPath`) do set VS=%%i
if not defined VS echo Microsoft C++ Build Tools not found.& exit /b 1
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release >build-config.log || (type build-config.log & exit /b 1)
del build-config.log
cmake --build build || exit /b 1
build\unit.exe || exit /b 1
if not exist dist mkdir dist
copy /y build\MediaCast.exe dist\ >nul || exit /b 1
echo Built dist\MediaCast.exe
