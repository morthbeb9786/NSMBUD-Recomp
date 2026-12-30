@echo off
rem Make-Update.bat - builds release\NSMBUD-Update.zip: the small download behind the launcher's UPDATE button.
rem The zip holds NSMBUD-Update\NSMBUD\ = a mirror of the player's game folder (Play NSMBUD.exe, README.txt, update.txt, tools\source\runtime\...), so it can be dragged over their NSMBUD folder,
rem plus HOW TO UPDATE.txt. It never holds the translated game, game files or keys.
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
set "MIR=%UPD%\NSMBUD"
mkdir "%MIR%\tools\source\runtime"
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
copy /y runtime\*.cpp "%MIR%\tools\source\runtime\" >nul
copy /y runtime\*.h "%MIR%\tools\source\runtime\" >nul
copy /y runtime\*.inc "%MIR%\tools\source\runtime\" >nul
if errorlevel 1 goto failed
rem the list of source files: the launcher removes any older source file that is not in it
dir /b "%MIR%\tools\source\runtime" > "%MIR%\update-files.txt"
> "%MIR%\update.txt" echo product=NSMBUD-Update
>> "%MIR%\update.txt" echo version=%BV%
>> "%MIR%\update.txt" echo patch=%BP%
>> "%MIR%\update.txt" echo made=%date% %time%
if exist README-Player.txt copy /y README-Player.txt "%MIR%\README.txt" >nul
echo Building the launcher ...
set "CXX=toolchain\bin\clang++.exe"
set "RC="
if exist release\launcher-update.res del /q release\launcher-update.res
toolchain\bin\x86_64-w64-mingw32-windres.exe launcher\launcher.rc -O coff -o release\launcher-update.res >> logs\update.log 2>&1
if exist release\launcher-update.res set "RC=release\launcher-update.res"
"%CXX%" -std=c++17 -O2 -static -mwindows -Wl,--subsystem,windows launcher\launcher.cpp %RC% -o "%MIR%\Play NSMBUD.exe" -luser32 -lgdi32 -lshell32 -lole32 -loleaut32 -lcomdlg32 -lcomctl32 -luuid -lwinhttp >> logs\update.log 2>&1
if errorlevel 1 goto failed
if not exist "%MIR%\Play NSMBUD.exe" goto failed
set "HT=%UPD%\HOW TO UPDATE.txt"
> "%HT%" echo HOW TO UPDATE NSMBUD to version %BV% (%BP%)
>> "%HT%" echo Your saved games and settings are kept. No game file or keys are needed.
>> "%HT%" echo.
>> "%HT%" echo 1. Close the game and the NSMBUD launcher.
>> "%HT%" echo 2. Find YOUR "NSMBUD" folder: the one with "Play NSMBUD.exe" inside it.
>> "%HT%" echo    (If you have the NSMBUD icon on your desktop: right-click it, choose "Open file location". If that shows a folder called "bin", go up one folder.)
>> "%HT%" echo 3. Open the "NSMBUD" folder that is next to this text file (inside this update).
>> "%HT%" echo 4. Select everything inside it (Ctrl+A) and drag it into YOUR NSMBUD folder.
>> "%HT%" echo 5. Windows asks about files with the same names: choose "Replace the files in the destination".
>> "%HT%" echo 6. Open "Play NSMBUD.exe" in your NSMBUD folder (not the old desktop icon: it still starts the old game directly). It says "Update ready": press UPDATE and keep the window open while it works (10 to 30 minutes, often much less on a fast PC).
>> "%HT%" echo 7. When it says "Updated!", press PLAY. From then on the desktop icon opens the launcher too.
>> "%HT%" echo.
>> "%HT%" echo No copying wanted? If your launcher is version 0.7.4 or later: open it, press "Update file..." and choose NSMBUD-Update.zip (leave it zipped). It does steps 3 to 5 for you.
>> "%HT%" echo This update needs a game that was installed with version 0.7.0 or later. On an older one, use the full NSMBUD-Setup.zip instead.
echo Making the zip ...
tar -a -c -f release\NSMBUD-Update.zip -C release NSMBUD-Update
if errorlevel 1 goto failed
rem patch 325: the zip holds everything, so the folder it was made from (and the icon resource) are removed
rmdir /s /q "%UPD%"
if exist release\launcher-update.res del /q release\launcher-update.res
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
