@echo off
setlocal
cd /d "%~dp0"
if not exist build mkdir build
set "FLAGS=-std=c++17 -O2 -Wall -Wextra -Wpedantic -static -s"
g++ %FLAGS% server\server.cpp -o build\server.exe -lws2_32 -lwinmm
if errorlevel 1 exit /b 1
g++ %FLAGS% client\client.cpp reliability\reliable_channel.cpp reliability\adaptive_timeout.cpp -o build\client.exe -lws2_32 -lwinmm
if errorlevel 1 exit /b 1
echo Built build\server.exe and build\client.exe
