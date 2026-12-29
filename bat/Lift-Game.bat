@echo off
rem Lift-Game.bat - translates the game to C++ again (needed after a patch that teaches the translator new instructions).
rem Run it from the x64 Native Tools Command Prompt for VS.  First time builds the translator (a few minutes), then lifts (about 10 seconds).
rem Then run Build-Game.bat (a full rebuild).
rem This PC sometimes crashes programs at random, so both steps are repeated up to 5 times.
setlocal
cd /d "%~dp0"
if not exist runtime\gpu_vk.cpp cd /d "%~dp0.."
set TRIES=0
:again
set /a TRIES+=1
cargo build --release -j 1
if %errorlevel% equ 0 goto built
if %TRIES% GEQ 5 goto failed
echo.
echo The compiler crashed. Trying again ... attempt %TRIES% of 5
goto again
:built
set TRIES=0
:lift
set /a TRIES+=1
target\release\lift.exe --dir D:\Work\NSMBUD\ghidra\NSMBUD_RECOMP --out out
if %errorlevel% equ 0 goto lifted
if %TRIES% GEQ 5 goto failed
echo.
echo The translator crashed (exit code %errorlevel%). Trying again ... attempt %TRIES% of 5
goto lift
:lifted
echo.
echo Done. Now run Build-Game.bat.
pause
exit /b 0
:failed
echo.
echo The lift step failed. Send me the last lines above.
pause
exit /b 1
