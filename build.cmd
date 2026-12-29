@echo off
setlocal
cd /d "%~dp0"
for /f "usebackq tokens=*" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSROOT=%%i"
call "%VSROOT%\VC\Auxiliary\Build\vcvars64.bat" || exit /b 1
if not exist build mkdir build
if not exist Portable mkdir Portable
set "opts=/nologo /std:c++17 /EHsc /O2 /MT /utf-8 /DUNICODE /D_UNICODE /DNOMINMAX /D_WIN32_WINNT=0x0A00 /Fo:build\"
set "libs=user32.lib gdi32.lib gdiplus.lib dwmapi.lib shcore.lib shell32.lib ole32.lib comdlg32.lib windowsapp.lib winhttp.lib advapi32.lib uuid.lib comctl32.lib"
cl %opts% /MP src\*.cpp /Fe:Portable\App.exe /link /SUBSYSTEM:WINDOWS %libs% || exit /b 1
if "%1"=="test" cl %opts% tests\test.cpp build\settings.obj build\solver.obj /Fe:build\test.exe /link %libs%

