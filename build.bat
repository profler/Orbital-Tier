@echo off
setlocal
cd /d "%~dp0"
if not exist build mkdir build
set "FLAGS=-std=c++17 -O2 -Wall -Wextra -Wpedantic -static -s"
g++ %FLAGS% src\server.cpp -o build\server.exe -lws2_32
if errorlevel 1 exit /b 1
g++ %FLAGS% src\client.cpp -o build\client.exe -lws2_32
if errorlevel 1 exit /b 1
echo Built build\server.exe and build\client.exe
