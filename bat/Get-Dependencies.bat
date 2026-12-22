@echo off
rem Get-Dependencies.bat - run once (in the x64 Native Tools prompt). Downloads the build tools the installer bundles:
rem   toolchain\  the clang compiler (LLVM-MinGW), tools\ninja.exe, tools\SDL2.dll (controller support, zlib licence)
rem Needs internet. Safe to run again: it only downloads what is missing.
setlocal
cd /d "%~dp0"
if not exist runtime\gpu_vk.cpp cd /d "%~dp0.."
if not exist logs mkdir logs
if not exist tools mkdir tools
if exist toolchain\bin\clang++.exe goto havetool
echo Downloading the compiler (about 200 MB) ...
powershell -NoProfile -Command "$ErrorActionPreference='Stop'; $r = Invoke-RestMethod https://api.github.com/repos/mstorsjo/llvm-mingw/releases/latest; $a = $r.assets | Where-Object { $_.name -like '*ucrt-x86_64.zip' } | Select-Object -First 1; Write-Host ('Version: ' + $r.tag_name + '  ' + $a.name); Invoke-WebRequest $a.browser_download_url -OutFile toolchain.zip"
if errorlevel 1 goto failed
if exist toolchain_tmp rmdir /s /q toolchain_tmp
mkdir toolchain_tmp
tar -xf toolchain.zip -C toolchain_tmp
if errorlevel 1 goto failed
for /d %%d in (toolchain_tmp\*) do move "%%d" toolchain >nul
rmdir /s /q toolchain_tmp
del toolchain.zip
rem the download also holds compilers for 32-bit and ARM targets, which this project does not need
if exist toolchain\i686-w64-mingw32 rmdir /s /q toolchain\i686-w64-mingw32
if exist toolchain\armv7-w64-mingw32 rmdir /s /q toolchain\armv7-w64-mingw32
if exist toolchain\aarch64-w64-mingw32 rmdir /s /q toolchain\aarch64-w64-mingw32
if not exist toolchain\bin\clang++.exe goto failed
:havetool
if exist tools\ninja.exe goto haveninja
echo Downloading Ninja ...
powershell -NoProfile -Command "$ErrorActionPreference='Stop'; Invoke-WebRequest https://github.com/ninja-build/ninja/releases/latest/download/ninja-win.zip -OutFile ninja.zip"
if errorlevel 1 goto failed
tar -xf ninja.zip -C tools
del ninja.zip
if not exist tools\ninja.exe goto failed
:haveninja
if exist tools\SDL2.dll goto havesdl
echo Downloading SDL2 (controller support) ...
powershell -NoProfile -Command "$ErrorActionPreference='Stop'; Invoke-WebRequest https://github.com/libsdl-org/SDL/releases/download/release-2.30.9/SDL2-2.30.9-win32-x64.zip -OutFile sdl2.zip"
if errorlevel 1 goto failed
if exist sdl2_tmp rmdir /s /q sdl2_tmp
mkdir sdl2_tmp
tar -xf sdl2.zip -C sdl2_tmp
if errorlevel 1 goto failed
copy /y sdl2_tmp\SDL2.dll tools\ >nul
rmdir /s /q sdl2_tmp
del sdl2.zip
if not exist tools\SDL2.dll goto failed
:havesdl
echo.
echo Done. toolchain\bin\clang++.exe, tools\ninja.exe and tools\SDL2.dll are in place.
if "%~1"=="" pause
exit /b 0
:failed
echo.
echo Something went wrong while downloading. Check your internet connection and run this again.
if "%~1"=="" pause
exit /b 1
