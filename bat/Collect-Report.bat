@echo off
rem Collect-Report.bat - packs the game's logs and the pictures made with F6 / F12 into ONE zip on your Desktop.
rem Send that zip to the developer. It holds only logs, screenshots and graphics-debug files. It never holds the game, prod.keys or saves.
rem It lives in the NSMBUD folder, next to the logs and screenshots folders.
setlocal
cd /d "%~dp0"
rem (when this script sits in the project's bat folder, the logs are one level up)
if not exist logs if not exist screenshots if exist "..\runtime\gpu_vk.cpp" cd /d ".."
set "STAMP="
for /f %%t in ('powershell -NoProfile -Command "Get-Date -Format yyyyMMdd-HHmmss"') do set "STAMP=%%t"
if not defined STAMP set "STAMP=report"
set "OUTDIR=%USERPROFILE%\Desktop"
if not exist "%OUTDIR%" set "OUTDIR=%~dp0"
set "STAGE=%TEMP%\nsmbud-report-%STAMP%"
if exist "%STAGE%" rmdir /s /q "%STAGE%"
mkdir "%STAGE%\NSMBUD-Report"
set "R=%STAGE%\NSMBUD-Report"
set "FOUND=0"
if exist logs\*.log ( mkdir "%R%\logs" & copy /y logs\*.log "%R%\logs\" >nul & set "FOUND=1" )
if exist logs\xlate ( xcopy /e /i /q /y logs\xlate "%R%\logs\xlate" >nul )
if exist screenshots ( xcopy /e /i /q /y screenshots "%R%\screenshots" >nul & set "FOUND=1" )
>"%R%\about-this-pc.txt" ver
>>"%R%\about-this-pc.txt" echo Report made %date% %time%
>>"%R%\about-this-pc.txt" systeminfo
if "%FOUND%"=="0" (
  echo There are no logs or pictures yet. Play the game first, press F6 where the picture looks wrong, then run this again.
  pause
  exit /b 1
)
tar -a -c -f "%OUTDIR%\NSMBUD-Report-%STAMP%.zip" -C "%STAGE%" NSMBUD-Report
if errorlevel 1 (
  echo The zip could not be made. Send the logs folder and the screenshots folder by hand instead.
  pause
  exit /b 1
)
rmdir /s /q "%STAGE%"
echo.
echo Done. The report is here:  %OUTDIR%\NSMBUD-Report-%STAMP%.zip
echo Send that one file to the developer.
start "" explorer.exe /select,"%OUTDIR%\NSMBUD-Report-%STAMP%.zip"
pause
exit /b 0
