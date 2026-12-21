@echo off
setlocal
cd /d "%~dp0"
set "PYTHONUTF8=1"
call build.bat
if errorlevel 1 goto failed
python tools\run_reliability.py
if errorlevel 1 goto failed
python tools\check_reliability.py --dir build\reliability --write
if errorlevel 1 goto failed
echo Results: build\reliability
if /i not "%~1"=="--no-pause" pause
exit /b 0
:failed
echo Check g++ and Python 3.9+ in PATH and see the error above.
if /i not "%~1"=="--no-pause" pause
exit /b 1
