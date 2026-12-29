@echo off
rem Build-Game.bat - compiles the translated game with clang + Ninja.
rem Run it from the Developer Command Prompt for VS, after "lift" has filled the out folder.
setlocal
cd /d "%~dp0"
if not exist runtime\gpu_vk.cpp cd /d "%~dp0.."
if exist patch.txt for /f "usebackq delims=" %%P in ("patch.txt") do echo Running patch %%P
if not exist logs mkdir logs
rem patch 315: write runtime\buildinfo.h from patch.txt and the launcher's version number, so the log says exactly which build ran
set "BP=unknown"
if exist patch.txt set /p BP=<patch.txt
set "BV=unknown"
for /f "usebackq delims=" %%V in (`powershell -NoProfile -Command "$m = Select-String -Path launcher\launcher.cpp -Pattern 'Version: (\d+\.\d+\.\d+)'; if ($m) { $m.Matches[0].Groups[1].Value }"`) do set "BV=%%V"
> runtime\buildinfo.h echo // made by the build from patch.txt and launcher\launcher.cpp. Do not edit.
>> runtime\buildinfo.h echo #define NSMBUD_BUILD_PATCH "%BP%"
>> runtime\buildinfo.h echo #define NSMBUD_BUILD_VERSION "%BV%"
if exist "C:\Program Files\LLVM\bin\clang++.exe" set "PATH=%PATH%;C:\Program Files\LLVM\bin"
clang++ --version >nul 2>nul
if errorlevel 1 goto noclang
cmake --version >nul 2>nul
if errorlevel 1 goto nocmake
ninja --version >nul 2>nul
if errorlevel 1 goto noninja
if not exist out\func_table.cpp goto noout
rem Output is shown on screen and also saved in the logs folder (build.log is the latest build).
powershell -NoProfile -Command "'=== BUILD STARTED ' + (Get-Date -Format 'yyyy-MM-dd HH:mm:ss') + ' ===' | Tee-Object -FilePath logs\build.log"
powershell -NoProfile -Command "cmake -S . -B build -G Ninja -DCMAKE_CXX_COMPILER=clang++ -DCMAKE_BUILD_TYPE=Release 2>&1 | Tee-Object -FilePath logs\build.log -Append; exit $LASTEXITCODE"
if errorlevel 1 goto failed
powershell -NoProfile -Command "cmake --build build -- -k 0 2>&1 | Tee-Object -FilePath logs\build.log -Append; exit $LASTEXITCODE"
if errorlevel 1 goto retrysafe
:built
powershell -NoProfile -Command "'=== BUILD OK ' + (Get-Date -Format 'yyyy-MM-dd HH:mm:ss') + ' ===' | Tee-Object -FilePath logs\build.log -Append"
echo.
echo Built: %CD%\build\nsmbud.exe
pause
exit /b 0
:retrysafe
rem patch 288: the drawing code is built optimised now; if the compiler crashed on it, build once more with the old safe switches (slower game, but it builds)
if "%SAFE%"=="1" goto failed
set SAFE=1
echo.
echo The optimised build failed. Trying once more with the safe (slower) switches ...
powershell -NoProfile -Command "'=== RETRY WITH SAFE GRAPHICS FLAGS ' + (Get-Date -Format 'yyyy-MM-dd HH:mm:ss') + ' ===' | Tee-Object -FilePath logs\build.log -Append"
powershell -NoProfile -Command "cmake -S . -B build -G Ninja -DCMAKE_CXX_COMPILER=clang++ -DCMAKE_BUILD_TYPE=Release -DNSMBUD_SAFE_GPU=ON 2>&1 | Tee-Object -FilePath logs\build.log -Append; exit $LASTEXITCODE"
if errorlevel 1 goto failed
powershell -NoProfile -Command "cmake --build build -- -k 0 2>&1 | Tee-Object -FilePath logs\build.log -Append; exit $LASTEXITCODE"
if errorlevel 1 goto failed
goto built
:noclang
echo clang++ did not run. Check: dir "C:\Program Files\LLVM\bin\clang++.exe"
goto end
:nocmake
echo cmake did not run. Install it: winget install Kitware.CMake  (then open a new prompt)
goto end
:noninja
echo ninja did not run. Install it: winget install Ninja-build.Ninja  (then open a new prompt)
goto end
:noout
echo The out folder is empty. Run the lift step first (see README.txt).
goto end
:failed
powershell -NoProfile -Command "'=== BUILD FAILED ' + (Get-Date -Format 'yyyy-MM-dd HH:mm:ss') + ' ===' | Tee-Object -FilePath logs\build.log -Append"
echo The build failed. The full output is in the logs folder (build.log). Send me the lines that start with FAILED: and the error lines under them.
:end
pause
exit /b 1
