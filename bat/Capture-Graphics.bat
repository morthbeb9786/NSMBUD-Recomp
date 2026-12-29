@echo off
rem Capture-Graphics.bat - runs the game, records one second of its graphics calls to logs\nvn-capture.txt, then exits by itself.
rem Edit GAMEDIR if yours is somewhere else.
rem The log is logs\capture-run.log. It is overwritten on every run and written as the game goes,
rem so it is complete even if you stop the game with Ctrl+C or End task.
rem On screen: red = problems, cyan = status line, yellow = files, green = start-up, grey = graphics calls.
set GAMEDIR=D:\Work\NSMBUD\GAME\RAW
setlocal
cd /d "%~dp0"
if not exist runtime\gpu_vk.cpp cd /d "%~dp0.."
if not exist logs mkdir logs
if not exist logs\shaders mkdir logs\shaders
del /q logs\shaders\*.bin >nul 2>&1
del /q logs\run-2*.log >nul 2>&1
powershell -NoProfile -Command "cmd /c '.\build\nsmbud.exe --game-dir %GAMEDIR% --save-dir save --capture-nvn 600 2>&1' | Tee-Object -FilePath logs\capture-run.log | ForEach-Object { $c='DarkGray'; if ($_ -match 'CRASH|FATAL|missing import|scheduler:|not found|failed') { $c='Red' } elseif ($_ -match 'watchdog') { $c='Cyan' } elseif ($_ -match '^fs: open') { $c='Yellow' } elseif ($_ -match '^(boot|loader|main thread)') { $c='Green' } elseif ($_ -match '^ ') { $c='White' }; Write-Host $_ -ForegroundColor $c }"
echo.
echo Exit code: %errorlevel%   (log: logs\capture-run.log)
echo Zipping the captured shaders into logs\shaders.zip ...
powershell -NoProfile -Command "Compress-Archive -Path logs\shaders\* -DestinationPath logs\shaders.zip -Force"
pause
