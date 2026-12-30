@echo off
rem Make-Source.bat - makes release\NSMBUD-Source.zip: this project's own source code, ready for GitHub (next to NSMBUD-Setup.zip from Make-Release.bat).
rem It copies only a fixed list of folders and files, so game files, keys, translated code (out), work, build, save and logs can never end up in it.
rem Run it from any prompt (a normal cmd window is enough). Needs the "publish" folder (README.md, LICENSE, NOTICE.md, gitignore.txt) next to runtime and src.
setlocal
cd /d "%~dp0"
if not exist runtime\gpu_vk.cpp cd /d "%~dp0.."
if not exist release mkdir release
set "S=release\NSMBUD-Source"
if exist "%S%" rmdir /s /q "%S%"
mkdir "%S%"
set "RO=/E /NFL /NDL /NJH /NJS /NP /NC /NS"
robocopy src "%S%\src" %RO% >nul
if errorlevel 8 goto failed
robocopy runtime "%S%\runtime" *.cpp *.h *.inc %RO% >nul
if errorlevel 8 goto failed
robocopy launcher "%S%\launcher" *.cpp *.rc %RO% >nul
if errorlevel 8 goto failed
robocopy assets "%S%\assets" nsmbud.ico %RO% >nul
if errorlevel 8 goto failed
robocopy third_party\vulkan "%S%\third_party\vulkan" %RO% >nul
if errorlevel 8 goto failed
robocopy tools\shaders "%S%\tools\shaders" *.comp *.h BUILD.txt %RO% >nul
if errorlevel 8 goto failed
robocopy licenses "%S%\licenses" %RO% >nul
if errorlevel 8 goto failed
robocopy bat "%S%\bat" *.bat *.txt %RO% >nul
if errorlevel 8 goto failed
if exist .cargo robocopy .cargo "%S%\.cargo" %RO% >nul
if errorlevel 8 goto failed
for %%f in (Cargo.toml Cargo.lock rust-toolchain.toml CMakeLists.txt README-Player.txt) do if exist %%f copy /y %%f "%S%\" >nul
for %%f in (README.md LICENSE NOTICE.md CHANGELOG.md) do (
  if not exist "publish\%%f" (echo publish\%%f is missing. & goto failed)
  copy /y "publish\%%f" "%S%\" >nul
)
if not exist publish\gitignore.txt (echo publish\gitignore.txt is missing. & goto failed)
copy /y publish\gitignore.txt "%S%\.gitignore" >nul
rem safety check: nothing that must never be published may be in the copy
set "BAD="
for %%e in (xci nsp nca nso keys exe dll zip pdb o obj res spv) do dir /s /b "%S%\*.%%e" 2>nul | findstr /r "." >nul && set "BAD=%%e"
for %%d in (out work build logs save system_mii target toolchain GAME NSMBUD) do if exist "%S%\%%d" set "BAD=folder %%d"
if defined BAD (echo STOP: the copy contains something that must not be published: %BAD% & goto failed)
for %%i in ("%S%\assets\*.ico") do if /i not "%%~nxi"=="nsmbud.ico" (echo STOP: an icon other than nsmbud.ico is in the copy. & goto failed)
tar -a -c -f release\NSMBUD-Source.zip -C release NSMBUD-Source
if errorlevel 1 goto failed
rem patch 325: the zip holds the whole copy, so the folder is removed. Update-Git.bat unpacks the zip when it needs the files.
rmdir /s /q "%S%"
echo.
echo Done: %CD%\release\NSMBUD-Source.zip
dir release\NSMBUD-Source.zip | find "NSMBUD-Source.zip"
echo Next: run Update-Git.bat to copy these files into your GitHub folder.
pause
exit /b 0
:failed
echo Make-Source failed. Nothing was published.
pause
exit /b 1
