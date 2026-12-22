// The Vulkan side of the graphics: the window's swapchain, the frame command buffers, and (with gpu_vk.cpp) everything the game draws.
// Vulkan is loaded at run time (vulkan-1.dll comes with the graphics driver), so nothing needs to be
// installed to build.  If Vulkan is not there the window falls back to the plain GDI placeholder.
#pragma once
#include <cstdint>

bool gfx_init(void* hwnd);                          // true if Vulkan 1.3 is up and a swapchain exists
bool gfx_init_headless();                           // no window: used by the offline tests
bool gfx_active();
void gfx_set_clear(float r, float g, float b);      // the game's latest colour clear (shown until the game has drawn a picture)
void gfx_present(uint64_t frame);                   // acquire, show the picture, present (game thread)
const char* gfx_device_name();
void gfx_headless_end_frame();
void gfx_headless_wait();
