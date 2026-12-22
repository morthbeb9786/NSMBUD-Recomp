@echo off
rem Clean-M6.bat - removes leftovers from the project folder.
rem It shows what it found and asks before each group, so nothing is deleted without a Y.
rem It NEVER touches: save, out, runtime, src, launcher, assets, licenses, third_party, toolchain, tools, system_mii,
rem the scripts in bat, Cargo files, README files, or anything outside the project folder.
setlocal
cd /d "%~dp0"
if not exist runtime\gpu_vk.cpp cd /d "%~dp0.."
if not exist runtime\gpu_vk.cpp goto wrongplace
if not exist out\func_table.cpp goto wrongplace
echo.
echo Cleaning up: %CD%
echo.
echo ===== GROUP 1 - safe to remove, all of it is made again when needed =====
call :show "build" "the compiled game. After a folder rename its paths are wrong, so it must be rebuilt anyway (Build-Game.bat)"
call :show "logs" "old logs, graphics captures and shader dumps"
call :show "screenshots" "F6 texture pictures and F12 screenshots"
call :show "SUPER-PATCH-README.txt" "a note that came with the super patch"
echo.
choice /c YN /m "Remove group 1"
if errorlevel 2 goto group2
if exist build rmdir /s /q build
if exist logs del /f /q logs\* >nul 2>&1
if exist logs for /d %%d in (logs\*) do rmdir /s /q "%%d"
if exist screenshots del /f /q screenshots\* >nul 2>&1
if exist screenshots for /d %%d in (screenshots\*) do rmdir /s /q "%%d"
if exist SUPER-PATCH-README.txt del /f /q SUPER-PATCH-README.txt
echo Group 1 removed.
:group2
echo.
echo ===== GROUP 2 - optional, you choose each one =====
if not exist release goto askTarget
call :show "release" "the last release zip and its unpacked copy. KEEP IT if the laptop has not been tested yet. Make-Release.bat makes a new one"
choice /c YN /m "Remove release"
if errorlevel 2 goto askTarget
rmdir /s /q release
echo release removed.
:askTarget
if not exist target goto askTargetRelease
echo.
call :show "target" "old Rust build cache. Only Lift-Game.bat and Analyze-And-Lift.bat use it, and they rebuild it (a few minutes)"
choice /c YN /m "Remove target"
if errorlevel 2 goto askTargetRelease
rmdir /s /q target
echo target removed.
:askTargetRelease
if not exist target-release goto group3
echo.
call :show "target-release" "Rust build cache for Make-Release.bat. Removing it makes the next release take a few minutes longer"
choice /c YN /m "Remove target-release"
if errorlevel 2 goto group3
rmdir /s /q target-release
echo target-release removed.
:group3
echo.
echo ===== GROUP 3 - old copies of the scripts in the project root =====
echo   (only a script that ALSO exists in the bat folder is listed, so nothing can be lost)
set "ANY=0"
for %%f in (Analyze-And-Lift Build-Game Capture-Graphics Collect-Report Get-Dependencies Instrument Lift-Game Make-Release Open-Launcher Run-Game) do if exist "%%f.bat" if exist "bat\%%f.bat" call :listold "%%f.bat"
if "%ANY%"=="0" goto done
choice /c YN /m "Remove the old copies from the project root"
if errorlevel 2 goto done
for %%f in (Analyze-And-Lift Build-Game Capture-Graphics Collect-Report Get-Dependencies Instrument Lift-Game Make-Release Open-Launcher Run-Game) do if exist "%%f.bat" if exist "bat\%%f.bat" del /f /q "%%f.bat"
echo Old copies removed.
:done
echo.
echo Finished. Your save, the translated code (out) and all source files were not touched.
echo Next: run bat\Build-Game.bat to build the game again.
pause
exit /b 0
:wrongplace
echo This does not look like the project folder (runtime\gpu_vk.cpp or out\func_table.cpp is missing). Nothing was removed.
pause
exit /b 1
:listold
echo   %~1
set "ANY=1"
exit /b 0
:show
if not exist "%~1" (
  echo   %~1 - not there
  exit /b 0
)
echo   %~1 - %~2
set "LAST="
for /f "tokens=*" %%a in ('dir /s /a "%~1" ^| find "File(s)"') do set "LAST=%%a"
if defined LAST echo       size: %LAST%
exit /b 0
