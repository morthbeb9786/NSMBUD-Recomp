@echo off
rem Make-Release.bat - builds the download you give to a player: release\NSMBUD-Setup.zip
rem (patch 324: Make-Update.bat makes the small NSMBUD-Update.zip that the launcher's UPDATE button downloads; release both files together.)
rem Run it in the x64 Native Tools prompt, in this folder. It needs internet the first time (Get-Dependencies.bat).
rem The zip holds the launcher, README.txt and a tools folder (build tools, SDL2.dll for controllers, licences). It never holds the game, prod.keys or any game-derived code.
rem When the player installs, the launcher makes NSMBUD\ (the game, with save\, system_mii\ and tools\ inside it).
setlocal
cd /d "%~dp0"
if not exist runtime\gpu_vk.cpp cd /d "%~dp0.."
if not exist logs mkdir logs
set "REL=release\NSMBUD-Setup"
set "DEP=%REL%\tools"
echo === RELEASE BUILD STARTED %date% %time% === > logs\release.log
call "%~dp0Get-Dependencies.bat" nopause
if errorlevel 1 goto failed
echo Building the tools (they carry their own runtime so they start on a PC with nothing installed) ...
set "RUSTFLAGS=-C target-feature=+crt-static"
cargo build --release --target-dir target-release >> logs\release.log 2>&1
if errorlevel 1 goto failed
if not exist release mkdir release
if exist "%REL%" rmdir /s /q "%REL%"
if exist release\NSMBUD-Setup.zip del /q release\NSMBUD-Setup.zip
mkdir "%DEP%" "%DEP%\assets" "%DEP%\licenses" "%DEP%\source\runtime" "%DEP%\source\third_party"
for %%f in (prepare analyze lift mkbuild) do copy /y "target-release\release\%%f.exe" "%DEP%\" >nul
if errorlevel 1 goto failed
copy /y tools\ninja.exe "%DEP%\" >nul
copy /y "%~dp0Collect-Report.bat" "%DEP%\" >nul
rem release-id.txt: the launcher compares it so a newer download refreshes the tools already installed beside the game
>"%DEP%\release-id.txt" echo %date% %time%
rem SDL2.dll: controller support (DualShock 4, DualSense, Switch Pro). zlib licence: its licence text goes with it.
if not exist tools\SDL2.dll (echo tools\SDL2.dll is missing. Run Get-Dependencies.bat. & goto failed)
copy /y tools\SDL2.dll "%DEP%\" >nul
copy /y licenses\SDL2-LICENSE.txt "%DEP%\licenses\" >nul
copy /y licenses\SDL2-README-SDL.txt "%DEP%\licenses\" >nul
copy /y licenses\FidelityFX-FSR-LICENSE.txt "%DEP%\licenses\" >nul
copy /y licenses\Buttons-third-party.txt "%DEP%\licenses\" >nul
rem hactool: only the program and its licence text. The folder it came in also holds key files, which must never be copied.
set "HACT="
if exist "tools\hactool.exe" set "HACT=tools"
if not defined HACT for /d %%d in ("D:\Work\Tools\hactool*") do if exist "%%d\hactool.exe" set "HACT=%%d"
if not defined HACT (echo hactool.exe was not found. Put it in the tools folder here, or in D:\Work\Tools\hactool-... & goto failed)
mkdir "%DEP%\hactool"
copy /y "%HACT%\hactool.exe" "%DEP%\hactool\" >nul
for %%f in (LICENSE LICENSE.txt README.md README.txt) do if exist "%HACT%\%%f" copy /y "%HACT%\%%f" "%DEP%\hactool\" >nul
echo Copying the compiler ...
xcopy /e /i /q /y toolchain "%DEP%\toolchain" >nul
if errorlevel 1 goto failed
rem patch 315: write runtime\buildinfo.h from patch.txt and the launcher's version number, so the log says exactly which build ran
set "BP=unknown"
if exist patch.txt set /p BP=<patch.txt
set "BV=unknown"
for /f "usebackq delims=" %%V in (`powershell -NoProfile -Command "$m = Select-String -Path launcher\launcher.cpp -Pattern 'Version: (\d+\.\d+\.\d+)'; if ($m) { $m.Matches[0].Groups[1].Value }"`) do set "BV=%%V"
> runtime\buildinfo.h echo // made by the build from patch.txt and launcher\launcher.cpp. Do not edit.
>> runtime\buildinfo.h echo #define NSMBUD_BUILD_PATCH "%BP%"
>> runtime\buildinfo.h echo #define NSMBUD_BUILD_VERSION "%BV%"
copy /y runtime\*.cpp "%DEP%\source\runtime\" >nul
copy /y runtime\*.h "%DEP%\source\runtime\" >nul
copy /y runtime\*.inc "%DEP%\source\runtime\" >nul
xcopy /e /i /q /y third_party\vulkan "%DEP%\source\third_party\vulkan" >nul
copy /y assets\nsmbud.ico "%DEP%\assets\" >nul
copy /y README-Player.txt "%REL%\README.txt" >nul
echo Building the launcher ...
set "CXX=%DEP%\toolchain\bin\clang++.exe"
set "RC="
"%DEP%\toolchain\bin\x86_64-w64-mingw32-windres.exe" launcher\launcher.rc -O coff -o release\launcher.res >> logs\release.log 2>&1
if exist release\launcher.res set "RC=release\launcher.res"
"%CXX%" -std=c++17 -O2 -static -mwindows -Wl,--subsystem,windows launcher\launcher.cpp %RC% -o "%REL%\NSMBUD Launcher.exe" -luser32 -lgdi32 -lshell32 -lole32 -loleaut32 -lcomdlg32 -lcomctl32 -luuid -lwinhttp >> logs\release.log 2>&1
if errorlevel 1 goto failed
if not defined RC echo (the launcher has no icon: windres did not run)
echo Making the zip ...
tar -a -c -f release\NSMBUD-Setup.zip -C release NSMBUD-Setup
if errorlevel 1 goto failed
rem patch 325: the zip holds everything, so the folder it was made from (and the icon resource) are removed: release\ is left with just the zips
rmdir /s /q "%REL%"
if exist release\launcher.res del /q release\launcher.res
echo === RELEASE BUILD OK %date% %time% === >> logs\release.log
echo.
echo Done: %CD%\release\NSMBUD-Setup.zip
dir release\NSMBUD-Setup.zip | find "NSMBUD-Setup.zip"
pause
exit /b 0
:failed
echo === RELEASE BUILD FAILED %date% %time% === >> logs\release.log
echo.
echo The release build failed. Send me logs\release.log and the messages above.
pause
exit /b 1
