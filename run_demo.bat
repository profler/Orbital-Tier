@echo off
setlocal
pushd "%~dp0" || exit /b 1
for /f "tokens=2 delims=:" %%P in ('chcp') do set "initialCp=%%P"
chcp 65001 >nul

if not exist build\server.exe goto build
if exist build\client.exe goto demo
:build
call build.bat
if errorlevel 1 goto finish

:demo
powershell.exe -NoProfile -NonInteractive -Command ^
  "$ErrorActionPreference = 'Stop';" ^
  "$log = 'build\demo-' + [guid]::NewGuid().ToString('N') + '.log';" ^
  "$server = Start-Process -FilePath '.\build\server.exe' -ArgumentList '--port','0','--log',$log -WindowStyle Hidden -PassThru;" ^
  "try {" ^
  "    $timer = [Diagnostics.Stopwatch]::StartNew();" ^
  "    do {" ^
  "        if ($server.HasExited) { throw ('Сервер завершился с кодом ' + $server.ExitCode) }" ^
  "        $line = Get-Content -LiteralPath $log -TotalCount 1 -ErrorAction SilentlyContinue;" ^
  "        if ($line -match '^LISTEN 127\.0\.0\.1:(\d+)$') { $port = $Matches[1]; break }" ^
  "        if ($timer.Elapsed.TotalSeconds -ge 5) { throw 'Сервер не сообщил номер порта за 5 секунд.' }" ^
  "        Start-Sleep -Milliseconds 50;" ^
  "    } while ($true);" ^
  "    & '.\build\client.exe' --port $port;" ^
  "    exit $LASTEXITCODE;" ^
  "} finally {" ^
  "    if (-not $server.HasExited) { $server.Kill(); $server.WaitForExit() }" ^
  "    if (Test-Path -LiteralPath $log) { Write-Host ('Журнал сервера в папке проекта — ' + $log) }" ^
  "}"

:finish
set "rc=%errorlevel%"
if not "%rc%"=="0" echo Ошибка демонстрации. Код возврата %rc%.
if defined initialCp chcp %initialCp% >nul
popd
if /i not "%~1"=="--no-pause" pause
exit /b %rc%
