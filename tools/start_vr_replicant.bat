@echo off
chcp 65001 >nul
cd /d "%~dp0"

rem 1 = VR (start SteamVR first), 0 = flat monitor
set USE_VR=1

set "GAME=NieR Replicant ver.1.22474487139.exe"
set PY=python
if exist "..\.venv\Scripts\python.exe" set PY="..\.venv\Scripts\python.exe"

if "%USE_VR%"=="1" (
    echo Starting SteamVR...
    start "" "steam://rungameid/250820"
    timeout /t 10 /nobreak >nul
)

echo Starting the game...
start "" "steam://rungameid/1113560"

set /a TRIES=0
:wait
timeout /t 1 /nobreak >nul
set /a TRIES+=1
if %TRIES% GTR 120 goto notfound
tasklist /FO CSV /NH | find /I "%GAME%" >nul || goto wait

echo Game found, waiting for it to load...
timeout /t 15 /nobreak >nul
%PY% inject.py
timeout /t 3 /nobreak >nul
if exist ..\bin\vr_replicant.log type ..\bin\vr_replicant.log
timeout /t 10
exit /b 0

:notfound
echo The game did not start within two minutes.
pause
exit /b 1
