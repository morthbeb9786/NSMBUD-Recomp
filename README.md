# NSMBUD: a static recompilation for Windows

A static recompiler and native Windows runtime for one specific 32-bit ARM console game (see "Supported game" below). It translates the original game code into C++ **on your own PC,
from your own copy of the game**, and runs it with its own Vulkan graphics layer, audio, and keyboard / Xbox / DualShock 4 / DualSense / Switch Pro pad input.

**This repository contains no game data and no game artwork.** You need a legally obtained copy of the game and your own `prod.keys`. The translated game code is created on your PC during
installation and is never part of any download from this project.

This project is not affiliated with, endorsed by or connected to Nintendo. Nintendo and Nintendo Switch are trademarks of Nintendo.

## Supported game

Currently one title: **title ID `0100EA80032EA000`, base game, version 1.0.0**, as an `.xci` dump of a cartridge you own. Updates and other versions are not supported.

## Status

Worlds 1 to 7 have been played from start to finish on the test PCs and work as intended. Later worlds are still being worked through. Expect bugs; reports with the log zip are very welcome. See `CHANGELOG.md` for what changed in each release.

## For players

1. Download **NSMBUD-Setup.zip** from the Releases page and unzip it.
2. Open **NSMBUD Launcher**, choose your game file and `prod.keys`, and press Install. It builds the game for your PC (about 10 to 30 minutes, about 8 GB free space needed while it works).
3. When it finishes there is a desktop shortcut called NSMBUD. It opens the launcher: press **PLAY**. The setup folder removes itself.
4. Updates: the launcher checks GitHub when it opens (one small request, nothing about you is sent) and shows **UPDATE** when a newer version is out. It asks before it downloads anything.

## Updating

Your saved games and settings are kept, and no game file or `prod.keys` is needed. The update rebuilds the game on your PC (about 10 to 30 minutes).

**From 0.7.0 (this time only).** The 0.7.0 launcher cannot check for updates, so do it by hand once:
1. Download **NSMBUD-Update.zip** from the latest Releases page and unzip it. Close the game and the launcher.
2. Open your own `NSMBUD` folder (the one with `Play NSMBUD.exe` inside). Tip: right-click the NSMBUD icon on your desktop and choose "Open file location"; if that shows a folder called `bin`, go up one folder.
3. Open the `NSMBUD` folder inside the unzipped update, select everything in it (Ctrl+A) and drag it into your own `NSMBUD` folder. When Windows asks, choose **Replace the files in the destination**.
4. Open **Play NSMBUD.exe**. It says "Update ready": press **UPDATE** and keep the window open until it says "Updated!".
5. Press **PLAY**. The desktop shortcut now opens the launcher too.

(`HOW TO UPDATE.txt` inside the zip says the same.) You can also unzip the full **NSMBUD-Setup.zip** next to your `NSMBUD` folder and press **Update install** in its launcher.

**From 0.7.4 on:** open the launcher. When a newer version is out the big button says **UPDATE**: press it, read the message, press OK. It downloads the update, puts it in place and rebuilds. Or press "Update file..." and choose an `NSMBUD-Update.zip` you downloaded yourself (leave it zipped).

In the game: **Esc** (or the **View / -** button on a pad) opens the menu: volume, options, restart, exit. **F11** fullscreen, **F12** screenshot (saved in the `screenshots` folder inside your NSMBUD game folder), **F10** exit.
Tilt platforms (the lift in *Boarding the Airship*): a PlayStation 4 / 5 or Switch Pro pad tilts them with its gyro (turn the pad like a steering wheel; keep it still for a second after plugging it in); on any pad the left trigger (**LT**) tilts left and the right trigger (**RT**) tilts right (the right stick works too; the triggers do nothing else in the game), and on the keyboard the **,** and **.** keys (or 1 / 3) do. **F7** turns the other way, **F8** flips the gravity sign if a platform sits tilted while you are level (both are saved).
Options: fullscreen, resolution, render scale (1x to 6x, a bigger picture drawn inside the game), anti-aliasing, upscaler (plain stretch, sharp, or AMD FSR 1.0, the default), FSR sharpness, and the button pictures (Auto shows Xbox or PlayStation buttons to match the pad you use; or pick Xbox, PlayStation or the game's own Switch pictures). Everything is kept in one folder, `NSMBUD`: the game, `save`, `system_mii`, `tools`, `logs`.

If something breaks, run `Collect-Report.bat` in that folder and send the zip it makes.

## For developers

- `src/` : Rust tools: `prepare` (unpack the game file), `analyze` and `lift` (translate the 32-bit ARM code to C++), `mkbuild` (write the Ninja build)
- `runtime/` : the C++ runtime: CPU/OS emulation layer, Vulkan graphics (`gpu_vk.cpp`, `nvn_gpu.cpp`), audio, input, upscaler, pause menu
- `launcher/` : the Windows installer / launcher
- `tools/shaders/` : the upscaler compute shaders (GLSL, plus the licensed FSR headers)
- `bat/` : build scripts (`Build-Game.bat`, `Make-Release.bat`, `Make-Update.bat`, `Make-Source.bat`, `Collect-Report.bat`, ...)

Needs: Rust, Visual Studio Build Tools (x64 Native Tools prompt), LLVM/clang, CMake, Ninja. See `bat/READ-ME-FIRST.txt` for the order of the scripts.

## Legal

Licensed under the MIT licence (LICENSE), third-party parts in NOTICE.md. Do not share the translated output (`out/`, `work/`, `NSMBUD/bin`), your game file or your keys.
Nobody here is giving legal advice: check the rules where you live.
