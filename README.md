# NSMBUD: a static recompilation for Windows

A static recompiler and native Windows runtime for one specific 32-bit ARM console game (see "Supported game" below). It translates the original game code into C++ **on your own PC,
from your own copy of the game**, and runs it with its own Vulkan graphics layer, audio, and keyboard / Xbox / DualShock 4 / DualSense / Switch Pro pad input.

**This repository contains no game data and no game artwork.** You need a legally obtained copy of the game and your own `prod.keys`. The translated game code is created on your PC during
installation and is never part of any download from this project.

This project is not affiliated with, endorsed by or connected to Nintendo. Nintendo and Nintendo Switch are trademarks of Nintendo.

## Supported game

Currently one title: **title ID `0100EA80032EA000`, base game, version 1.0.0**, as an `.xci` dump of a cartridge you own. Updates and other versions are not supported.

## Status

Worlds 1 to 4 have been played from start to finish on the test PCs and work as intended. Later worlds are still being worked through. Expect bugs; reports with the log zip are very welcome. See `CHANGELOG.md` for what changed in each release.

## For players

1. Download **NSMBUD-Setup.zip** from the Releases page and unzip it.
2. Open **NSMBUD Launcher**, choose your game file and `prod.keys`, and press Install. It builds the game for your PC (about 10 to 30 minutes, about 8 GB free space needed while it works).
3. When it finishes there is a desktop shortcut called NSMBUD. It opens the launcher: press **PLAY**. The setup folder removes itself.
4. Updates: the launcher checks GitHub when it opens (one small request, nothing about you is sent) and shows **UPDATE** when a newer version is out. It asks before it downloads anything.

In the game: **Esc** (or the **View / -** button on a pad) opens the menu: volume, options, restart, exit. **F11** fullscreen, **F12** screenshot, **F10** exit.
Options: fullscreen, resolution, render scale (1x to 6x, a bigger picture drawn inside the game), anti-aliasing, upscaler (plain stretch, sharp, or AMD FSR 1.0, the default), FSR sharpness, and the button pictures (Auto shows Xbox or PlayStation buttons to match the pad you use; or pick Xbox, PlayStation or the game's own Switch pictures). Everything is kept in one folder, `NSMBUD`: the game, `save`, `system_mii`, `tools`, `logs`.

If something breaks, run `Collect-Report.bat` in that folder and send the zip it makes.

## For developers

- `src/` : Rust tools: `prepare` (unpack the game file), `analyze` and `lift` (translate the 32-bit ARM code to C++), `mkbuild` (write the Ninja build)
- `runtime/` : the C++ runtime: CPU/OS emulation layer, Vulkan graphics (`gpu_vk.cpp`, `nvn_gpu.cpp`), audio, input, upscaler, pause menu
- `launcher/` : the Windows installer / launcher
- `tools/shaders/` : the upscaler compute shaders (GLSL, plus the licensed FSR headers)
- `bat/` : build scripts (`Build-Game.bat`, `Make-Release.bat`, `Make-Source.bat`, `Collect-Report.bat`, ...)

Needs: Rust, Visual Studio Build Tools (x64 Native Tools prompt), LLVM/clang, CMake, Ninja. See `bat/READ-ME-FIRST.txt` for the order of the scripts.

## Legal

Licensed under the MIT licence (LICENSE), third-party parts in NOTICE.md. Do not share the translated output (`out/`, `work/`, `NSMBUD/bin`), your game file or your keys.
Nobody here is giving legal advice: check the rules where you live.
