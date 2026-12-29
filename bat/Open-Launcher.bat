@echo off
rem Open-Launcher.bat - opens the launcher window (build it first with Build-Game.bat).
setlocal
cd /d "%~dp0"
if not exist runtime\gpu_vk.cpp cd /d "%~dp0.."
if not exist build\nsmbud-launcher.exe (
  echo The launcher is not built yet. Run Build-Game.bat first.
  pause
  exit /b 1
)
start "" build\nsmbud-launcher.exe
