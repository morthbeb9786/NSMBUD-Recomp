// The game window.  Runs on its own thread so the game's own (cooperative) threads never touch it.
// For now it shows the 16:9 picture area with black bars, the last clear colour the game asked for and a frame counter.
// Real drawing will be added behind display_present().
#pragma once
#include <cstdint>

struct DisplayOptions {
    bool enabled = true;      // --no-window turns the window off
    bool fullscreen = false;  // --fullscreen starts borderless fullscreen; F11 or Alt+Enter toggles
};
extern DisplayOptions g_display_opt;

void display_start();                                 // opens the window (no-op on non-Windows builds or with --no-window)
void display_set_clear(float r, float g, float b);    // the colour of the latest clear of colour target 0
void display_present(uint64_t frame);                 // called once per presented frame
