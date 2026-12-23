@echo off
rem Update-Git.bat - after Make-Source.bat: copies the checked source package into your GitHub folder, ready to commit in GitHub Desktop.
rem It never copies the project folder itself (that holds the translated game code, keys paths and builds); only release\NSMBUD-Source, which Make-Source.bat builds from a fixed list.
setlocal
set "GIT=D:\Work\Git\NSMBUD"
cd /d "%~dp0"
if not exist runtime\gpu_vk.cpp cd /d "%~dp0.."
if not exist "release\NSMBUD-Source\README.md" (echo release\NSMBUD-Source is not there. Run Make-Source.bat first. & goto failed)
if not exist "%GIT%\.git" (echo %GIT% is not a git folder. Check the path at the top of this file. & goto failed)
echo Copying release\NSMBUD-Source to %GIT% ...
robocopy "release\NSMBUD-Source" "%GIT%" /MIR /XD .git /NFL /NDL /NJH /NP
if errorlevel 8 goto failed
echo.
echo Done. Open GitHub Desktop: the changed files are listed on the Changes tab.
echo Check the list has only project files (no .xci, .keys, .exe, out or work), type a summary, Commit to main, then Push origin.
pause
exit /b 0
:failed
echo Update-Git failed. Nothing was changed in the git folder.
pause
exit /b 1
