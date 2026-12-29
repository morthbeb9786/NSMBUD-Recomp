// Controller button pictures (patch 295) - see btnicons.h.
// BC7 decoding: bcdec.h (iOrange, MIT / public domain).  Xbox pictures: Kenney Input Prompts (CC0).  PlayStation pictures: drawn for this project.
// Patch 304: the four face buttons (A B X Y) are black round buttons with a coloured symbol, drawn by btnglyph.h; the other cells keep the pictures above.
#include "btnicons.h"
#include "host.h"
#define BCDEC_IMPLEMENTATION
#include "bcdec.h"
#include "btnicons_data.h"
#include "btnglyph.h"
#include <atomic>
#include <cstring>
#include <vector>

namespace {
std::atomic<int> g_pad{PAD_KIND_NONE}, g_sdlPad{PAD_KIND_NONE}, g_style{BTN_AUTO}, g_lastShown{0};
std::atomic<uint32_t> g_epoch{1};

// Where each symbol sits in the 1024x1024 picture, as it is stored in memory (the picture is stored upside down, so the new symbols are pasted upside down too).
// "xbox" / "ps" name the pictures that stand in for it: matched by position on the pad.
struct Cell { int x, y, w, h; BtnIcon xbox, ps; int face; };   // face: 1 + the btnglyph role for the four coloured buttons, 0 = a picture from btnicons_data.h
const Cell kCells[] = {
    {107, 827, 66, 66, ICON_xbox_b,    ICON_ps_circle, 1+btnglyph::R_E},      // the game's A  (right-hand face button)
    {200, 827, 66, 66, ICON_xbox_a,    ICON_ps_cross, 1+btnglyph::R_S},       // B  (bottom)
    {293, 827, 66, 66, ICON_xbox_y,    ICON_ps_triangle, 1+btnglyph::R_N},    // X  (top)
    {386, 827, 66, 66, ICON_xbox_x,    ICON_ps_square, 1+btnglyph::R_W},      // Y  (left)
    {479, 828, 66, 67, ICON_xbox_lt,   ICON_ps_l2, 0},          // ZL
    {572, 828, 66, 67, ICON_xbox_rt,   ICON_ps_r2, 0},          // ZR
    {665, 830, 66, 59, ICON_xbox_lb,   ICON_ps_l1, 0},          // L
    {758, 830, 66, 59, ICON_xbox_rb,   ICON_ps_r1, 0},          // R
    {479, 933, 66, 66, ICON_xbox_menu, ICON_ps_options, 0},     // +
    {572, 933, 66, 66, ICON_xbox_view, ICON_ps_create, 0},      // -
};
constexpr int kIcon = 66;

// the fingerprint of the button area of the game's picture (block rows 204..251), so no other picture is touched
constexpr uint64_t kFingerprint = 0x53a3ee399a2a5196ull;
constexpr uint32_t kRow0 = 204, kRows = 48, kRowBytes = 256 * 16;

void unpack(int icon, uint32_t* out) {           // run-length data -> kIcon*kIcon pixels
    uint32_t n = 0, end = kIconOff[icon + 1];
    for (uint32_t i = kIconOff[icon]; i + 1 < end && n < (uint32_t)(kIcon * kIcon); i += 2) { uint32_t c = kIconData[i], v = kIconData[i + 1]; while (c-- && n < (uint32_t)(kIcon * kIcon)) out[n++] = v; }
}
}  // namespace

void btn_set_pad(int kind) { if (kind != g_pad.load()) { g_pad = kind; host_log("buttons: XInput pad in use (kind %d: 0 none, 1 Xbox, 2 PlayStation, 3 Switch)", kind); } }
void btn_set_sdl_pad(int kind) { if (kind != g_sdlPad.load()) { g_sdlPad = kind; host_log("buttons: SDL pad kind %d (0 none, 1 Xbox, 2 PlayStation, 3 Switch)", kind); } }
void btn_set_style(int style) { g_style = style < 0 || style > 3 ? 0 : style; }
int btn_style() { return g_style.load(); }
int btn_shown() {
    switch (g_style.load()) {
        case BTN_XBOX: return 1;
        case BTN_PLAYSTATION: return 2;
        case BTN_SWITCH: return 0;
    }
    int p = g_sdlPad.load() ? g_sdlPad.load() : g_pad.load();      // Auto: follow the pad; the keyboard and a Switch pad keep the game's own pictures
    return p == PAD_KIND_XBOX ? 1 : p == PAD_KIND_PLAYSTATION ? 2 : 0;
}
uint32_t btn_epoch() {
    int s = btn_shown(); int last = g_lastShown.load();
    if (s != last && g_lastShown.compare_exchange_strong(last, s)) { g_epoch++; host_log("buttons: now showing %s", s == 1 ? "Xbox pictures" : s == 2 ? "PlayStation pictures" : "the game's own pictures"); }
    return g_epoch.load();
}

int btn_classify(const uint8_t* b) {
    const uint8_t* p = b + (size_t)kRow0 * kRowBytes; size_t n = (size_t)kRows * kRowBytes;
    uint64_t h = 0xcbf29ce484222325ull; bool zero = true;
    for (size_t i = 0; i < n; i++) { h = (h ^ p[i]) * 0x100000001b3ull; if (p[i]) zero = false; }
    return h == kFingerprint ? 1 : zero ? 2 : 0;
}
void btn_decode_bc7(const uint8_t* b, uint32_t w, uint32_t h, uint8_t* rgba) {
    uint32_t bw = w / 4, bh = h / 4;
    for (uint32_t y = 0; y < bh; y++) for (uint32_t x = 0; x < bw; x++) bcdec_bc7(b + ((size_t)y * bw + x) * 16, rgba + ((size_t)y * 4 * w + x * 4) * 4, (int)w * 4);
}
void btn_apply(uint8_t* rgba, uint32_t w, uint32_t h) {
    int shown = btn_shown(); if (!shown || w != 1024 || h != 1024) return;
    static std::vector<uint32_t> pic[ICON_COUNT]; static bool made = false;
    if (!made) { for (int i = 0; i < ICON_COUNT; i++) { pic[i].assign(kIcon * kIcon, 0); unpack(i, pic[i].data()); } made = true; }
    uint32_t* px = (uint32_t*)rgba;
    for (const Cell& c : kCells) {
        for (int y = c.y - 2; y < c.y + c.h + 2; y++) for (int x = c.x - 2; x < c.x + c.w + 2; x++) px[(size_t)y * w + x] = 0;      // clear the old symbol
        if (c.face) { btnglyph::paint_button(px + (size_t)c.y * w + c.x, (int)w, c.w, c.h, (btnglyph::Role)(c.face - 1), shown, true); continue; }   // drawn upside down, as the picture is stored
        const std::vector<uint32_t>& ic = pic[shown == 1 ? c.xbox : c.ps];
        int dy = (kIcon - c.h) / 2, dx = (kIcon - c.w) / 2;
        for (int r = 0; r < c.h; r++) {
            int sy = (c.h - 1 - r) + dy;                                                                                       // upside down, as stored
            if (sy < 0 || sy >= kIcon) continue;
            for (int q = 0; q < c.w; q++) { int sx = q + dx; if (sx < 0 || sx >= kIcon) continue; px[(size_t)(c.y + r) * w + c.x + q] = ic[(size_t)sy * kIcon + sx]; }
        }
    }
}
