@echo off
rem Analyze-And-Lift.bat - translates the game WITHOUT Ghidra: analyze reads exefs\main, then lift translates it.
rem Run it from the x64 Native Tools / Developer Command Prompt for VS, then run Build-Game.bat (a full rebuild).
rem Your current working build is kept: out is renamed to out_ghidra and build\nsmbud.exe is copied to nsmbud-ghidra-version.exe.
setlocal
cd /d "%~dp0"
if not exist runtime\gpu_vk.cpp cd /d "%~dp0.."
set GAMEDIR=D:\Work\NSMBUD\GAME\RAW
if not exist "%GAMEDIR%\exefs\main" (
  echo Could not find "%GAMEDIR%\exefs\main". Edit GAMEDIR at the top of this file.
  pause
  exit /b 1
)
if exist build\nsmbud.exe if not exist nsmbud-ghidra-version.exe copy /y build\nsmbud.exe nsmbud-ghidra-version.exe >nul
if exist out if not exist out_ghidra ren out out_ghidra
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
target\release\analyze.exe --nso "%GAMEDIR%\exefs\main" --out analysis
if errorlevel 1 goto failed
set TRIES=0
:lift
set /a TRIES+=1
target\release\lift.exe --dir analysis --out out
if %errorlevel% equ 0 goto lifted
if %TRIES% GEQ 5 goto failed
echo.
echo The translator crashed (exit code %errorlevel%). Trying again ... attempt %TRIES% of 5
goto lift
:lifted
echo.
echo Done. Now run Build-Game.bat (a full rebuild, several minutes).
pause
exit /b 0
:failed
echo.
echo It failed. Send me the last lines above.
pause
exit /b 1
