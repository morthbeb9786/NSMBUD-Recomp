# Changelog

## v1.0.0

Build patch 425. **The whole game has now been played from start to finish and works as intended.**

**If you have 0.7.7 or an earlier version installed: back up your `save` and `system_mii` folders, delete the old `NSMBUD` folder and install 1.0.0 fresh. Do not update over the top.** The steps are at the top of the README. Why: the game is translated on your PC when you install it, and the tools in 0.7.7 and earlier missed 18 of the game's functions (one of them is used in the boss fight of Bowser's castle, 8-43, where the game stopped with `no function at 0x600c99a0`). 1.0.0 has the corrected tools, but they only take effect when the game is translated from scratch. The old builds also had a render scale option that broke the picture above 1x; it is removed, and a fresh install leaves no old settings behind.

**Fixed**
- **Bowser's castle (8-43): the game stopped in the boss fight** on a fresh install (`call_guest: no function at 0x600c99a0`). The install's tools missed 18 functions of the game; they now find them. Where one function runs straight on into the next, the translation now carries on instead of stopping.
- **World 5 and World 7 haunted houses** were drawn wrongly on the world map. They are right now.
- **World 3 map: the water spouts** were the wrong colour. Fixed.
- **World 7 map: the door of Peach's castle** (seen after the game is beaten) had red-orange side panels. It is dark brown all over, as in the game.
- **World 8 map: the rock under the castle** was drawn almost black, and the curved stone steps, the rock column, the chain and a short path stub were drawn before the game should show them. All are right now.
- **Bowser's fireballs** had a glassy cone or egg-shaped shell around them. They are now drawn as the fireball Mario throws, at 1.8 times its size, spinning more slowly. Bowser's fire breath in his fight is drawn as well.
- **Characters** (Mario, Bowser and the others) had black speckles and a plastic shine. Fixed.
- **Lava** had green spots in some levels. Fixed.
- **World map menu (Star Coins / Change Character), bottom right:** the X / Y / A / B buttons showed the Switch layout and letters even with an Xbox or PlayStation pad. With Xbox button pictures the layout and letters are now the Xbox ones; with PlayStation pictures they are the circle, cross, square and triangle, in the colours of the pad.
- The picture in **the opening and the ending** (see-through models, dotted outlines, glittery roofs) came from the render scale option being set above 1x; see Removed.

**Added**
- **F5 quick save.** On the world map, press F5 at any time to save your map progress (you no longer have to clear a castle first). It makes the game write its own save file, so the game's Continue picks it up. One slot: pressing F5 again overwrites it, and the copy it replaces is kept in the `quicksave` folder so a bad save can be put back.
- **F12 screenshot key.** F12 saves a picture of the game in the `screenshots` folder inside your NSMBUD folder, on any screen size (pictures are scaled down to at most 3840 x 2160).
- **Beeps:** F5, F7, F8 and F12 give a short beep so you know the key did something. F7 and F8 are for the tilt platforms (like the lift in *Boarding the Airship*): F7 turns the tilt the other way, and F8 flips the gravity sign if a platform sits tilted while you hold the pad level. Both are remembered in `options.ini`, and most people never need them.

**Removed**
- **The render scale option** (1x, 2x, 3x, 4x, 6x). Above 1x the picture broke in the opening and the ending, and the cause inside the scaling code was not found. The game always draws at its own size now; the AMD FSR 1.0 upscaler, its sharpness and the anti-aliasing are unchanged. An old `renderscale` line in `options.ini` is ignored.

**Known issues**
- One screen effect used by some levels is not drawn yet.
- Bowser's fireballs are Mario's fireball at a larger size, not the console's own effect.
- The Android and MediaTek reports (issue 1) are not solved.

## v0.7.7

Build patch 344. Worlds 1 to 7 now play from start to finish and work as intended. This release adds the tilt (gyro) controls.

**Added**
- **Tilt / gyro.** The tilt platform in *Boarding the Airship* could not be moved at all, because the game was told that no controller has a motion sensor. It now gets one. A PlayStation 4 / 5 or Switch Pro pad tilts it with its own gyro (turn the pad like a steering wheel; keep it still for a second after plugging it in, so it can learn its resting error). You can swap pads while the game runs. On any pad (an Xbox pad has no gyro) the left trigger tilts left and the right trigger tilts right (the right stick works too; the triggers do nothing else in the game), and on the keyboard the `,` and `.` keys (or 1 / 3) do. F7 turns the tilt the other way and F8 flips the gravity sign, in case a platform goes the wrong way (both are remembered in `options.ini`).

**Fixed**
- Launcher: after an update the downloaded `NSMBUD-Update.zip` (and the empty `update` folder) is removed from the game folder. The launcher also remembers the version an update installed (`InstalledVersion` in `launcher.ini`), so the screen goes to PLAY and stays there even when the launcher's own number is older than the release.

## v0.7.6

Build patch 335. Worlds 1 to 6 now play from start to finish and work as intended.

- The launcher turns into the PLAY screen by itself when an update finishes, without being closed and opened again.
- F12 pictures are saved in the `screenshots` folder inside your NSMBUD game folder (the README now says so).

**Updating:** from 0.7.0, drag the files of `NSMBUD-Update.zip` over your NSMBUD folder as described in `HOW TO UPDATE.txt`, then open `Play NSMBUD.exe` and press UPDATE. From 0.7.4, just open the launcher and press UPDATE.

## v0.7.4

Build patch 324. Worlds 1 to 4 now play from start to finish and work as intended.

**Fixed**
- World 3: the water spray at the top of the big waterfalls was drawn thin and ragged (the top edge was cut into scallops, or missing). It now has the broad, smooth rounded top the console draws.
- The menu from a pad (View / - button) did nothing when the game window was not the active window, although the game itself still saw the button. It now opens either way. (Esc is a keyboard key, so the window still has to be the active one for Esc: click it first.)

**Added**
- A new launcher, in a castle style. The desktop shortcut now opens it and **PLAY** starts the game. Installing or updating replaces the old shortcut that went straight to the game.
- **UPDATE**: when the launcher opens it asks GitHub which version is the newest (one small request, nothing about you is sent). If there is a newer one the big button turns orange and says UPDATE. It asks before it downloads anything, fetches a small update file (`NSMBUD-Update.zip`) from this project's release page, and rebuilds the game on your PC. Your saved games and settings are kept and no game file or `prod.keys` is needed. "Update file..." uses an update zip you downloaded yourself; "Repair" starts the install again.
- The Xbox Series Share button (and the Switch Capture button and the PlayStation touch pad) also open the menu.
- The first lines of the log now say which version and patch the game was built from.

**Updating from 0.7.0**: download `NSMBUD-Update.zip`, unzip it and drag the `NSMBUD` folder inside it over your own `NSMBUD` folder (choose "Replace the files"; `HOW TO UPDATE.txt` in the zip says how). Open `Play NSMBUD.exe`: it says "Update ready"; press **UPDATE** (about 10 to 30 minutes, no game file needed). Or unzip the new `NSMBUD-Setup.zip` next to your `NSMBUD` folder and press **Update install** in its launcher. From then on the launcher's UPDATE button does it by itself.

**Known issues**
- One screen effect used by some levels is not drawn yet.
- Worlds 5 and later have not been played through yet.
- The Android and MediaTek reports (issue 1) are not solved.

## v0.7.0

Worlds 1 and 2 now play from start to finish and work as intended.

**Fixed**
- World 2: the background at the end of the castle (airship, sky and dunes) smeared and showed leftovers of the castle. The game loads different shaders into the same memory in different levels, and the recompilation kept using the first one it saw. It now notices when a shader changes. This should also clean up small glitches in other levels.
- A rare crash in the stall report (a diagnostic that runs every few seconds) while the game was starting new threads.

**Added**
- Controller button pictures. The game shows Xbox or PlayStation buttons to match the pad you are using (Auto), or you can pick Xbox, PlayStation or the game's own Switch pictures in Options. The A / B / X / Y buttons are black and round with a coloured symbol.
- Options screen: upscaler (Standard, Sharp, AMD FSR 1.0), FSR sharpness, render scale (1x, 2x, 3x, 4x, 6x: the game draws a bigger picture so edges and distant things are really sharper; it costs graphics memory and speed) and buttons. All the text is one size so it fits next to the button pictures.
- Smaller levels of detail are made for render-scale pictures so a scaled picture shown smaller still looks clean.

**Defaults** (a new install, or after deleting `options.ini`): buttons Auto, upscaler AMD FSR 1.0, sharpness Normal, anti-aliasing on, render scale 1x.

**Known issues**
- One screen effect used by some levels is not drawn yet.
- Worlds 3 and later have not been played through yet.
- The Android and MediaTek reports (issue 1) are not solved.

## v0.6.3

Earlier release.
