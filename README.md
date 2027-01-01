# NSMBUD: a static recompilation for Windows

A static recompiler and native Windows runtime for one specific 32-bit ARM console game (see "Supported game" below). It translates the original game code into C++ **on your own PC,
from your own copy of the game**, and runs it with its own Vulkan graphics layer, audio, and keyboard / Xbox / DualShock 4 / DualSense / Switch Pro pad input.

**This repository contains no game data and no game artwork.** You need a legally obtained copy of the game and your own `prod.keys`. The translated game code is created on your PC during
installation and is never part of any download from this project.

This project is not affiliated with, endorsed by or connected to Nintendo. Nintendo and Nintendo Switch are trademarks of Nintendo.

## Supported game

Currently one title: **title ID `0100EA80032EA000`, base game, version 1.0.0**, as an `.xci` dump of a cartridge you own. Updates and other versions are not supported.

## Status

**Version 1.0.0: the whole game has been played from start to finish on the test PCs (every world, the castles, the ending) and works as intended.** Expect the odd bug; reports with the log zip are very welcome. See `CHANGELOG.md` for everything that changed.

## Read this first if you have 0.7.7 or an earlier version installed

**Back up your save, delete the old install and start fresh with 1.0.0. Do not update over the top.**

1. Close the game and the launcher.
2. Copy the folders **`save`** and **`system_mii`** out of your `NSMBUD` folder to somewhere safe (your Documents, say). If you want to keep your `screenshots`, copy that folder too.
3. Delete the whole `NSMBUD` folder.
4. Download **NSMBUD-Setup.zip** from the 1.0.0 release, unzip it and install as described below (your game file and `prod.keys` are needed again).
5. When the install has finished, close the game if it started, and copy your `save` and `system_mii` folders back into the new `NSMBUD` folder, replacing what is there.

**Why.** The game is translated into C++ on your PC when you install it, with tools that work out where the game's functions start. The tools in 0.7.7 and earlier missed 18 of them. One of those is needed in the boss fight of Bowser's castle (8-43), where the game stopped with `call_guest: no function at 0x600c99a0`. 1.0.0 has the corrected tools, but they only take effect when the game is translated from scratch, so an old install keeps the old, incomplete translation. A fresh install is the only way we have tested to get it right. The old builds also had a **render scale** option (1x to 6x) that broke the picture above 1x (see-through models and dotted outlines in the opening and the ending); it is gone in 1.0.0, and a fresh install leaves no old settings behind.

## For players

1. Download **NSMBUD-Setup.zip** from the Releases page and unzip it.
2. Open **NSMBUD Launcher**, choose your game file and `prod.keys`, and press Install. It builds the game for your PC (about 10 to 30 minutes, about 8 GB free space needed while it works).
3. When it finishes there is a desktop shortcut called NSMBUD. It opens the launcher: press **PLAY**. The setup folder removes itself.
4. Updates: the launcher checks GitHub when it opens (one small request, nothing about you is sent) and shows **UPDATE** when a newer version is out. It asks before it downloads anything.

## Updating

From 1.0.0 on, open the launcher. When a newer version is out the big button says **UPDATE**: press it, read the message, press OK. It downloads the update, puts it in place and rebuilds the game on your PC (about 10 to 30 minutes). Your saved games and settings are kept, and no game file or `prod.keys` is needed. Or press "Update file..." and choose an `NSMBUD-Update.zip` you downloaded yourself (leave it zipped).

Coming from 0.7.7 or earlier? Do not use UPDATE: follow "Read this first" above.

In the game: **Esc** (or the **View / -** button on a pad) opens the menu: volume, options, restart, exit. **F5** quick save (on the world map: press it at any time to save your map progress; one slot, pressing it again overwrites it; the copy it replaces is kept in the `quicksave` folder), **F11** fullscreen, **F12** screenshot (saved in the `screenshots` folder inside your NSMBUD game folder), **F10** exit.
Tilt platforms (the lift in *Boarding the Airship*): a PlayStation 4 / 5 or Switch Pro pad tilts them with its gyro (turn the pad like a steering wheel; keep it still for a second after plugging it in); on any pad the left trigger (**LT**) tilts left and the right trigger (**RT**) tilts right (the right stick works too; the triggers do nothing else in the game), and on the keyboard the **,** and **.** keys (or 1 / 3) do. **F7** turns the other way, **F8** flips the gravity sign if a platform sits tilted while you are level (both are saved).
Options: fullscreen, resolution, anti-aliasing, upscaler (plain stretch, sharp, or AMD FSR 1.0, the default), FSR sharpness, and the button pictures (Auto shows Xbox or PlayStation buttons to match the pad you use; or pick Xbox, PlayStation or the game's own Switch pictures). Everything is kept in one folder, `NSMBUD`: the game, `save`, `system_mii`, `tools`, `logs`.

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
