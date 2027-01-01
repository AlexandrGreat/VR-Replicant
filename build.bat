@echo off
cd /d "%~dp0"

where cl >nul 2>nul && goto build

rem cl is not on PATH: find Visual Studio and load its x64 environment
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" goto novs
set "VSDIR="
for /f "usebackq delims=" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSDIR=%%i"
if not defined VSDIR goto novs
call "%VSDIR%\VC\Auxiliary\Build\vcvars64.bat"
cd /d "%~dp0"

:build
if not exist bin mkdir bin
if not exist build mkdir build
cl /LD /O2 /MT /EHsc /std:c++17 /utf-8 /I extern /Fobuild\ /Febin\vr_replicant.dll src\vr_replicant.cpp extern\minhook\src\buffer.c extern\minhook\src\hook.c extern\minhook\src\trampoline.c extern\minhook\src\hde\hde64.c user32.lib d3d11.lib /link /IMPLIB:build\vr_replicant.lib
if errorlevel 1 (echo BUILD FAILED) else (copy /y bin\vr_replicant.dll bin\vr_replicant.asi >nul && echo BUILD OK: bin\vr_replicant.dll and bin\vr_replicant.asi)
pause
exit /b

:novs
echo Visual Studio with C++ tools was not found.
pause
exit /b 1
