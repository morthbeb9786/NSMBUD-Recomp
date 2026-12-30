@echo off
rem Update-Git.bat - after Make-Source.bat: copies the checked source package into your GitHub folder, ready to commit in GitHub Desktop.
rem It never copies the project folder itself (that holds the translated game code, keys paths and builds); only the contents of release\NSMBUD-Source.zip, which Make-Source.bat builds from a fixed list.
rem patch 325: it unpacks that zip into a temporary folder, copies from there and removes the folder again.
setlocal
set "GIT=D:\Work\Git\NSMBUD"
cd /d "%~dp0"
if not exist runtime\gpu_vk.cpp cd /d "%~dp0.."
if not exist "release\NSMBUD-Source.zip" (echo release\NSMBUD-Source.zip is not there. Run Make-Source.bat first. & goto failed)
if not exist "%GIT%\.git" (echo %GIT% is not a git folder. Check the path at the top of this file. & goto failed)
set "TMPS=release\git-temp"
if exist "%TMPS%" rmdir /s /q "%TMPS%"
mkdir "%TMPS%"
echo Unpacking release\NSMBUD-Source.zip ...
tar -xf release\NSMBUD-Source.zip -C "%TMPS%"
if errorlevel 1 (rmdir /s /q "%TMPS%" & goto failed)
if not exist "%TMPS%\NSMBUD-Source\README.md" (echo The zip does not hold what was expected. Run Make-Source.bat again. & rmdir /s /q "%TMPS%" & goto failed)
echo Copying it to %GIT% ...
robocopy "%TMPS%\NSMBUD-Source" "%GIT%" /MIR /XD .git /NFL /NDL /NJH /NP
set "RC=%errorlevel%"
rmdir /s /q "%TMPS%"
if %RC% GEQ 8 goto failed
echo.
echo Done. Open GitHub Desktop: the changed files are listed on the Changes tab.
echo Check the list has only project files (no .xci, .keys, .exe, out or work), type a summary, Commit to main, then Push origin.
pause
exit /b 0
:failed
echo Update-Git failed. Nothing was changed in the git folder.
pause
exit /b 1
