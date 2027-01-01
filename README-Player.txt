NSMBUD - PC INSTALL
===========================================

This installer builds the game for your PC from YOUR OWN copy of the game.
No game files are included here, and nothing is downloaded while it installs. When the launcher opens it asks GitHub once which version is the newest (a small request that carries nothing about you); it only downloads an update if you press UPDATE and say OK.

STATUS
  Version 1.0.0: the whole game has been played from start to finish and works as intended. Expect the odd bug.
  HAVE 0.7.7 OR AN EARLIER VERSION INSTALLED? Do not update over it. Copy the folders "save" and "system_mii" out of your NSMBUD folder, delete the whole NSMBUD folder,
  install 1.0.0 fresh, then copy "save" and "system_mii" back in. Why: the game is translated on your PC when it is installed, and the tools in 0.7.7 and earlier missed 18
  functions of the game (one is needed in the boss fight of Bowser's castle, 8-43, where the game stopped). The corrected tools only take effect on a fresh install.

WHAT YOU NEED
  - Windows 10 or 11, 64-bit
  - A graphics card (or integrated graphics) whose driver supports Vulkan 1.3. Keep your graphics driver up to date.
    (Recent NVIDIA, AMD and Intel graphics do. Very old ones do not.)
  - 8 GB of memory (16 GB is better) and about 8 GB of free disk space while installing
  - Your game file: the supported game (title ID 0100EA80032EA000, base game version 1.0.0), as a .xci file made from a cartridge you own
  - Your keys file: prod.keys, from your own console

HOW TO INSTALL
  1. Unzip this whole folder somewhere (for example into D:\NSMBUD).
  2. Double-click "NSMBUD Launcher".
  3. Choose your game file (.xci) and your prod.keys. The launcher looks for prod.keys by itself.
  4. Choose where to install. The default is the folder you unzipped INTO (the one holding the unzipped download).
     One folder, NSMBUD, is made there (next to the unzipped download, not inside it). If you unzipped into a folder that holds nothing else, it is made one level higher, so that folder can be removed too. Everything is in it:
       bin, logs        the game itself
       save             your saved games
       system_mii       the Mii data the game keeps
       tools            the build tools that came in the download
  5. Press Install and read the message. It takes from about ten minutes to half an hour:
     the game is built for your PC during this step. Please leave the window open.
  6. When it is done: a shortcut appears on your desktop (it replaces any older NSMBUD shortcut), a "Play NSMBUD" launcher is put inside NSMBUD,
     the unzipped download folder is removed because it is no longer needed, and the setup window closes by itself.
  To play: open the desktop shortcut. It opens the launcher; press PLAY.

UPDATING
  The launcher checks GitHub for a newer version each time it opens. When there is one the big button turns orange and says UPDATE.
  Press it, read the message, press OK: it downloads NSMBUD-Update.zip (a small file) from the project's release page, puts the new files in place and
  rebuilds the game on your PC (about 10 to 30 minutes, about 8 GB free while it works). Your saved games and settings are kept, and no game file or prod.keys is needed.
  Or by hand, with no launcher help (this also works from an older install): download NSMBUD-Update.zip yourself, unzip it, and read "HOW TO UPDATE.txt" inside. In short: drag the
  files in the update's NSMBUD folder over your own NSMBUD folder (the one with Play NSMBUD.exe in it) and choose "Replace the files". Then open Play NSMBUD.exe, which says
  "Update ready": press UPDATE.
  "Play anyway" starts the version you have. "What's new" opens the release page. "Update file..." lets you pick an NSMBUD-Update.zip you downloaded yourself (leave it zipped).
  "Repair" asks for your game file and prod.keys again and installs from scratch.
  If you downloaded a new full NSMBUD-Setup.zip instead, unzip it next to your existing NSMBUD folder and open its launcher: it offers "Update install" (no game file needed). (Not from 0.7.7 or earlier: see STATUS at the top, those need a fresh install.)

CONTROLS
  Keyboard and controllers work. Xbox-type pads, PlayStation DualShock 4 / PS4 pads, DualSense (PS5) pads and the
  Nintendo Switch Pro Controller are supported (plug in by USB or connect by Bluetooth before starting the game).
  The buttons are matched by position, so a Switch Pro Controller works exactly like the real thing.
  (The older PS3 DualShock 3 is not supported on Windows without extra driver software.) You can resize the window or press F11 for fullscreen:
  the picture keeps its 16:9 shape with black bars on other screen shapes.
  F5 = quick save on the world map (one slot; pressing it again overwrites it), F11 = fullscreen, F12 = save a picture (you hear a camera click; the pictures go in the "screenshots" folder inside your NSMBUD game folder, next to "save" and "logs"), F10 = exit straight away.
  Esc = pause: it presses the game's + button (so the game pauses itself) and opens a menu: volume, return to the game, OPTIONS, restart or exit.
  (Restart goes back to your last save. Your settings are remembered.)
  ON A PAD: press the View button (the - button; Back / Select / Share, and the Share button of Xbox Series pads) to open the menu. D-pad or left stick moves, A or B picks, X or Y goes back. The pad works even when the game window is not the active window; Esc is a keyboard key, so click the game window first if Esc does nothing.
  OPTIONS: fullscreen on/off, the resolution (every resolution your monitor supports) and anti-aliasing on/off (smooths jagged edges; on is normal). UPSCALER: how the picture is enlarged when your window is bigger than the game picture - Standard (plain stretch), Sharp, or AMD FSR 1.0 (the default). SHARPNESS: how hard the FSR sharpening works - Soft, Normal or Sharp. BUTTONS: the pictures the game shows for its buttons - Auto (Xbox or PlayStation pictures when that kind of pad is in use, the game's own otherwise), Xbox, PlayStation, or Switch (the game's own). Changes happen straight away and are remembered in options.ini.
  When the window is bigger than the game's own picture, AMD FSR 1.0 scales it up so it stays sharp instead of blurry (it is on automatically).
  Your choices are saved in options.ini next to the game (in the bin folder); delete that file to go back to the defaults.
  TILT (the tilt platform in "Boarding the Airship" and any other platform you steer by tilting the controller): a PlayStation 4 / PlayStation 5 pad or a Switch Pro Controller
  tilts it with its own gyro: turn the pad like a steering wheel (keep it still for a second after you plug it in) (the SDL2.dll file in the tools folder makes this work). On any pad (Xbox pads have no gyro) press the left trigger (LT) to tilt left and the right trigger (RT) to tilt right, or push the RIGHT STICK left or right. The triggers do nothing else in the game;
  on the keyboard hold the , key (left) or the . key (right), or the 1 / 3 keys. If the platform tilts the wrong way, press F7 (it is remembered); if it sits tilted all the time with the controller level, press F8.
  The game window must be the active window for F7 and F8.
  F6 = if something looks wrong, press F6 at that moment (it saves what the game was drawing), then press Esc and choose Exit game.
       Then double-click Collect-Report.bat in the NSMBUD folder: it makes one zip on your Desktop to send to the developer.

IF SOMETHING GOES WRONG
  The window stays open and says which step failed. The messages are also saved in
  logs\install.log inside the NSMBUD folder - send that file if you ask for help.
  When you play, the game writes logs\run-latest.log in the same folder.

REMOVING IT
  Delete the NSMBUD folder and the desktop shortcut. Nothing else is installed on your PC.
  To install again, unzip a new download and run the launcher: it finds the existing NSMBUD next to it, and your save stays (it offers "Update install", which needs no game file).
  To start over completely, keep a copy of NSMBUD\save first, then delete NSMBUD.

YOUR FILES
  Your game file and prod.keys are only read, never copied or changed.
  The program does not contain the game: it is built from your copy on your own PC.
  Keep the installed folder to yourself: it holds files made from the game.
