// Controller button pictures (patch 295).  The game draws its button symbols (A B X Y, L R ZL ZR, + -) from one big picture, its "picture font".
// When an Xbox or PlayStation pad is in use (or the Buttons option says so), the symbols in that picture are replaced by Xbox or PlayStation ones.
// The pictures are matched by POSITION: the game's A is the right-hand face button, which is B on an Xbox pad and Circle on a PlayStation pad.
#pragma once
#include <cstdint>

enum BtnStyle { BTN_AUTO = 0, BTN_XBOX = 1, BTN_PLAYSTATION = 2, BTN_SWITCH = 3 };   // the Buttons option; Switch = the game's own pictures
enum BtnPad { PAD_KIND_NONE = 0, PAD_KIND_XBOX = 1, PAD_KIND_PLAYSTATION = 2, PAD_KIND_SWITCH = 3 };

void btn_set_pad(int kind);        // imports_hid.cpp: an XInput (Xbox-style) pad is in use (stays until another kind shows up)
void btn_set_sdl_pad(int kind);    // imports_hid.cpp: the SDL pad that is open (0 when it is unplugged); it wins over an XInput pad
void btn_set_style(int style);     // pause_menu.cpp: the Buttons option
int  btn_style();
int  btn_shown();                  // what is drawn now: 0 = the game's own pictures, 1 = Xbox, 2 = PlayStation
uint32_t btn_epoch();              // goes up whenever btn_shown() changes: the picture has to be made again

// used by gpu_vk.cpp, for the one picture that holds the symbols (1024x1024, BC7)
int  btn_classify(const uint8_t* bc7Linear);                      // the 256x256 blocks, row after row: 1 = the picture font, 2 = its button area is still empty, 0 = something else
void btn_decode_bc7(const uint8_t* bc7Linear, uint32_t w, uint32_t h, uint8_t* rgba);
void btn_apply(uint8_t* rgba, uint32_t w, uint32_t h);            // paints the Xbox / PlayStation symbols over the game's (nothing when btn_shown() is 0)

// used by gpu_vk.cpp, for the game's text font (layer 60 of a 63-layer BC4 array, 1024x1024): its button symbols live there too (patch 299)
int  btn_font_classify(const uint8_t* bc4Layer);                  // the 256x256 BC4 blocks of the layer, row after row: 1 = it holds the button symbols
void btn_font_apply(uint8_t* bc4Layer);                           // rewrites the symbol cells for btn_shown() (nothing when it is 0)

// used by gpu_vk.cpp, for the game's small key pictures (patch 300): "Y + R", "L Delete / R Copy", the back "B", + and -
int  btn_key_role(const uint8_t* lin, int w, int h, bool bc5, uint64_t* hashOut);   // 0 = not one of them, else 1 + a role
void btn_key_apply(uint8_t* lin, int w, int h, bool bc5, int role1);                 // redraws the symbol inside (nothing when btn_shown() is 0)
uint32_t btn_key_tint(int role1);                                                      // patch 303: 0 = white symbol, else the 0xRRGGBB colour the symbol is blended with when drawn
