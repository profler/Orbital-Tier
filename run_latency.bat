@echo off
setlocal
cd /d "%~dp0"
if not exist build\server.exe goto build
if exist build\client.exe goto demo
:build
call build.bat
if errorlevel 1 exit /b 1
:demo
powershell.exe -NoProfile -NonInteractive -Command ^
  "$ErrorActionPreference='Stop';" ^
  "$log='build\latency-'+[guid]::NewGuid().ToString('N')+'.log';" ^
  "$proc=Start-Process -FilePath '.\build\server.exe' -ArgumentList '--port','0','--profile','combined','--seed','2031','--log',$log -WindowStyle Hidden -PassThru;" ^
  "try {" ^
  "  $watch=[Diagnostics.Stopwatch]::StartNew();" ^
  "  do {" ^
  "    if ($proc.HasExited -or $watch.Elapsed.TotalSeconds -ge 5) {throw 'Server did not start'}" ^
  "    Start-Sleep -Milliseconds 50;" ^
  "    $line=Get-Content -LiteralPath $log -TotalCount 1 -ErrorAction SilentlyContinue;" ^
  "  } until ($line -match '^LISTEN 127\.0\.0\.1:(\d+)$');" ^
  "  & '.\build\client.exe' --port $Matches[1] --measure combined --count 100 --interval 200 --csv 'build\demo_latency.csv';" ^
  "  exit $LASTEXITCODE" ^
  "} finally {" ^
  "  if (-not $proc.HasExited) { $proc.Kill(); $proc.WaitForExit() }" ^
  "  Write-Host ('Server log: '+$log); Write-Host 'Samples: build\demo_latency.csv'" ^
  "}"
set "rc=%errorlevel%"
if /i not "%~1"=="--no-pause" pause
exit /b %rc%
