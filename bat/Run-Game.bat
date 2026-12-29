@echo off
rem Run-Game.bat - starts the game from the folder that holds exefs and romfs.
rem Edit GAMEDIR if yours is somewhere else.
rem The log goes to logs\run-latest.log (the old one is kept as run-previous.log).
set GAMEDIR=D:\Work\NSMBUD\GAME\RAW
setlocal
cd /d "%~dp0"
if not exist runtime\gpu_vk.cpp cd /d "%~dp0.."
if exist patch.txt for /f "usebackq delims=" %%P in ("patch.txt") do echo Running patch %%P
if not exist logs mkdir logs
build\nsmbud.exe --game-dir "%GAMEDIR%" --save-dir "%CD%\save" --log "%CD%\logs\run-latest.log"
pause
