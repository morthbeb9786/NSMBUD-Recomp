@echo off
rem Make-Update.bat - builds release\NSMBUD-Update.zip: the small download behind the launcher's UPDATE button.
rem It holds the game's runtime source (what the launcher recompiles on the player's PC), the new launcher, and update.txt. It never holds the translated game, game files or keys.
rem Run it in this folder (a normal prompt is enough; it uses the compiler in the toolchain folder, the same one Make-Release.bat uses).
rem Put NSMBUD-Update.zip on the same GitHub release as NSMBUD-Setup.zip. Name it exactly NSMBUD-Update.zip: the launcher looks for that name.
setlocal
cd /d "%~dp0"
if not exist runtime\gpu_vk.cpp cd /d "%~dp0.."
if not exist logs mkdir logs
if not exist release mkdir release
echo === UPDATE BUILD STARTED %date% %time% === > logs\update.log
if not exist toolchain\bin\clang++.exe (echo The compiler is missing: toolchain\bin\clang++.exe. Run Get-Dependencies.bat first. & goto failed)
set "UPD=release\NSMBUD-Update"
if exist "%UPD%" rmdir /s /q "%UPD%"
if exist release\NSMBUD-Update.zip del /q release\NSMBUD-Update.zip
mkdir "%UPD%\tools\source\runtime"
if errorlevel 1 goto failed
rem the version and patch name: the same two lines Build-Game.bat uses, so the log of a game built from this update says the same thing
set "BP=unknown"
if exist patch.txt set /p BP=<patch.txt
set "BV=unknown"
for /f "usebackq delims=" %%V in (`powershell -NoProfile -Command "$m = Select-String -Path launcher\launcher.cpp -Pattern 'Version: (\d+\.\d+\.\d+)'; if ($m) { $m.Matches[0].Groups[1].Value }"`) do set "BV=%%V"
if "%BV%"=="unknown" (echo Could not read the version from launcher\launcher.cpp. & goto failed)
> runtime\buildinfo.h echo // made by the build from patch.txt and launcher\launcher.cpp. Do not edit.
>> runtime\buildinfo.h echo #define NSMBUD_BUILD_PATCH "%BP%"
>> runtime\buildinfo.h echo #define NSMBUD_BUILD_VERSION "%BV%"
copy /y runtime\*.cpp "%UPD%\tools\source\runtime\" >nul
copy /y runtime\*.h "%UPD%\tools\source\runtime\" >nul
copy /y runtime\*.inc "%UPD%\tools\source\runtime\" >nul
if errorlevel 1 goto failed
> "%UPD%\update.txt" echo product=NSMBUD-Update
>> "%UPD%\update.txt" echo version=%BV%
>> "%UPD%\update.txt" echo patch=%BP%
>> "%UPD%\update.txt" echo made=%date% %time%
echo Building the launcher ...
set "CXX=toolchain\bin\clang++.exe"
set "RC="
if exist release\launcher-update.res del /q release\launcher-update.res
toolchain\bin\x86_64-w64-mingw32-windres.exe launcher\launcher.rc -O coff -o release\launcher-update.res >> logs\update.log 2>&1
if exist release\launcher-update.res set "RC=release\launcher-update.res"
"%CXX%" -std=c++17 -O2 -static -mwindows -Wl,--subsystem,windows launcher\launcher.cpp %RC% -o "%UPD%\NSMBUD Launcher.exe" -luser32 -lgdi32 -lshell32 -lole32 -loleaut32 -lcomdlg32 -lcomctl32 -luuid -lwinhttp >> logs\update.log 2>&1
if errorlevel 1 goto failed
if not exist "%UPD%\NSMBUD Launcher.exe" goto failed
> "%UPD%\README.txt" echo NSMBUD update %BV% (%BP%)
>> "%UPD%\README.txt" echo.
>> "%UPD%\README.txt" echo You normally do not need this file: open the launcher from your desktop shortcut and press UPDATE when it shows.
>> "%UPD%\README.txt" echo To use this file yourself: open the launcher, press "Update file..." and choose NSMBUD-Update.zip (leave it zipped).
>> "%UPD%\README.txt" echo The launcher puts the new files in place and rebuilds the game on your PC (10 to 30 minutes). Your saved games are kept.
>> "%UPD%\README.txt" echo This update needs a game that was installed with version 0.7.0 or later. If you are on an older version, use the full NSMBUD-Setup.zip instead.
echo Making the zip ...
tar -a -c -f release\NSMBUD-Update.zip -C release NSMBUD-Update
if errorlevel 1 goto failed
echo === UPDATE BUILD OK %date% %time% === >> logs\update.log
echo.
echo Done: %CD%\release\NSMBUD-Update.zip   (version %BV%, %BP%)
dir release\NSMBUD-Update.zip | find "NSMBUD-Update.zip"
pause
exit /b 0
:failed
echo === UPDATE BUILD FAILED %date% %time% === >> logs\update.log
echo.
echo The update build failed. Send me logs\update.log and the messages above.
pause
exit /b 1
