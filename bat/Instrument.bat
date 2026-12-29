@echo off
rem Instrument.bat - records the arguments of a few game functions so a crash can show where a bad value came from.
rem Run it AFTER the lift (if you lift again) and BEFORE Build-Game.bat. Safe to run again.
setlocal
cd /d "%~dp0"
if not exist runtime\gpu_vk.cpp cd /d "%~dp0.."
where python >nul 2>nul && (python trace_entries.py & goto :done)
py -3 trace_entries.py
:done
pause
