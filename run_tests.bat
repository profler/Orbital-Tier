@echo off
setlocal
cd /d "%~dp0"
call build.bat
if errorlevel 1 exit /b 1
for %%F in (protocol_test telemetry_test) do (
    g++ -std=c++17 -Wall -Wextra -Wpedantic -O2 -DNDEBUG -static tests\%%F.cpp -o build\%%F.exe
    if errorlevel 1 exit /b 1
    build\%%F.exe
    if errorlevel 1 exit /b 1
)
python tests\integration.py
if errorlevel 1 exit /b 1
python tests\latency_integration.py
if errorlevel 1 exit /b 1
python tools\check_samples.py
if errorlevel 1 exit /b 1
echo All checks passed.
