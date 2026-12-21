@echo off
setlocal
cd /d "%~dp0"
call build.bat
if errorlevel 1 exit /b 1
for %%F in (protocol_test telemetry_test test_reliable_channel) do (
    g++ -std=c++17 -Wall -Wextra -Wpedantic -O2 -DNDEBUG -static tests\%%F.cpp reliability\reliable_channel.cpp reliability\adaptive_timeout.cpp -o build\%%F.exe
    if errorlevel 1 exit /b 1
    build\%%F.exe
    if errorlevel 1 exit /b 1
)
python tests\integration.py
if errorlevel 1 exit /b 1
python tests\latency_integration.py
if errorlevel 1 exit /b 1
python tests\reliability_integration.py
if errorlevel 1 exit /b 1
python tools\check_reliability.py
if errorlevel 1 exit /b 1
python tools\check_samples.py
if errorlevel 1 exit /b 1
echo All checks passed.
