// The Esc pause menu: volume slider, Return / Options / Restart / Exit, and the Options page (fullscreen, resolution, upscaler).
// Settings are kept in options.ini next to the game exe (patch 283).
// State and drawing live here; display.cpp feeds it keyboard and mouse input, gfx_vk.cpp copies its picture over the game picture.
// Opening the menu presses the game's + button, which pauses the game itself; closing it presses + again.  While the menu is open the game gets
// no keys or pad input (imports_hid.cpp), so the arrows and Enter only move the menu.
#pragma once
#include <cstdint>

enum MenuAction { MENU_NONE = 0, MENU_RETURN = 1, MENU_RESTART = 2, MENU_EXIT = 3 };

void menu_init();                         // reads the saved settings (volume) and applies them
bool menu_is_open();
void menu_open();
void menu_close();                        // also saves the settings
int  menu_key(unsigned vk);               // a key pressed while the menu is open: returns the button chosen, if any
int  menu_mouse(int event, int x, int y, uint32_t cw, uint32_t ch);   // event 0 = move, 1 = left button down, 2 = left button up; x,y in window pixels
bool menu_plus_active();                  // true for a moment after the menu opens or closes: the + button the game is sent (it pauses and un-pauses itself)
bool menu_dragging();                     // the slider is being dragged (the window keeps the mouse captured)
// The menu picture for a window of cw x ch pixels: BGRA, top row first.  x,y is where its top left corner goes in the window.
// The memory belongs to the menu and stays valid until the next call.  Returns nullptr if there is nothing to show.
const uint32_t* menu_picture(uint32_t cw, uint32_t ch, int* x, int* y, uint32_t* w, uint32_t* h);

// ---- patch 283: the Options page and options.ini ----
// provided by display.cpp (the window thread calls these when a setting is changed in the menu)
bool display_is_fullscreen();
void display_apply_video(bool fullscreen, int w, int h);    // w = h = 0: the default (1280x720 window, or the desktop resolution in fullscreen)
int  display_res_list(int* wh, int maxn);                   // the resolutions the monitor supports, biggest first, as w,h pairs; returns how many
// provided by pause_menu.cpp (display.cpp calls these)
void menu_note_fullscreen(bool fs);                         // fullscreen was switched by F11 / Alt+Enter: remember it
void menu_startup_video(bool* fullscreen, int* w, int* h);  // what options.ini says, for the window to start with

// ---- patch 286: the menu from a pad ----
enum PadMenuBits { PAD_UP = 1, PAD_DOWN = 2, PAD_LEFT = 4, PAD_RIGHT = 8, PAD_CONFIRM = 16, PAD_BACK = 32, PAD_MENU = 64 };
uint32_t hid_menu_pad();          // imports_hid.cpp: the pad's buttons as menu keys (D-pad or left stick, A/B = confirm, X/Y/+/- = back, - = open the menu); 0 without focus or pad
uint32_t menu_close_count();      // goes up each time the menu closes

// ---- patch 337: tilt (gyro) settings, kept in options.ini ----
int  hid_tilt_get(int which);               // imports_hid.cpp: 0 = turning direction flipped, 1 = gravity sign flipped, 2 = degrees of tilt at full right stick
void hid_tilt_set(int which, int value);
void menu_save_settings();                  // pause_menu.cpp: writes options.ini now (F7 / F8 call this)
