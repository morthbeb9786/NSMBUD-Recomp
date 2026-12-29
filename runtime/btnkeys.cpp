// Controller button symbols in the game's key pictures (patch 300).
// "Y + R", "L Delete / R Copy", the back "B" and the +/- hints are small pictures of their own (84x84 or 48x48, two channels: the first holds the look, the second the shape).
// They are found by a fingerprint of their contents.  The A / B / Y pictures (face buttons) are replaced by a round black button with the symbol in white, which gpu_vk.cpp blends with the button's colour
// when it is drawn (patch 303/304: btn_key_tint).  The others (L, R, SL, SR, + and -) keep the game's tile and border: the letter inside is wiped and the new symbol is drawn in black on the white inside.
// Nothing from the game is stored here, only the fingerprints.
#include "btnicons.h"
#include "btnglyph.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

using namespace btnglyph;
namespace {
struct Known { uint64_t hash; int w, h; bool bc5; Role role; };
const Known kKnown[] = {
    {0x6febb08396b4fcb6ull, 84, 84, true, R_E},   // KeyPictA_00^t
    {0xf67cb95f52c70c13ull, 84, 84, false, R_E},   // KeyPictA_00^f
    {0x9452fecdc9dbc294ull, 48, 48, true, R_L},   // KeyPictSL_00^t
    {0x08b63e926f1206b4ull, 84, 84, true, R_L},   // KeyPictL_00^t
    {0xd5924fd9200549afull, 84, 84, true, R_MINUS},   // KeyPictMinus_00^t
    {0x460b7888299ad7b0ull, 84, 84, false, R_MINUS},   // KeyPictMinus_00^f
    {0x85e953e2ec28368eull, 84, 84, true, R_PLUS},   // KeyPictPlus_00^t
    {0x8132ae2a9230788dull, 84, 84, false, R_PLUS},   // KeyPictPlus_00^f
    {0x5f8b150abf815080ull, 48, 48, true, R_R},   // KeyPictSR_00^t
    {0xcec3e14c35cf61a0ull, 84, 84, true, R_R},   // KeyPictR_00^t
    {0x6b2ed1da01093b0cull, 84, 84, true, R_S},   // KeyPictB_00^t
    {0x36ee65f96f862a8cull, 84, 84, false, R_S},   // KeyPictB_00^f
    {0xa1ed4928d50428d0ull, 84, 84, true, R_W},   // KeyPictY_00^t
};

uint64_t fnv64(const uint8_t* p, size_t n) { uint64_t h = 0xcbf29ce484222325ull; for (size_t i = 0; i < n; i++) h = (h ^ p[i]) * 0x100000001b3ull; return h; }
void bc4_decode(const uint8_t* b, uint8_t out[16]) {
    int a0 = b[0], a1 = b[1], pal[8]; pal[0] = a0; pal[1] = a1;
    if (a0 > a1) for (int i = 1; i < 7; i++) pal[1 + i] = ((7 - i) * a0 + i * a1) / 7;
    else { for (int i = 1; i < 5; i++) pal[1 + i] = ((5 - i) * a0 + i * a1) / 5; pal[6] = 0; pal[7] = 255; }
    uint64_t bits = 0; for (int i = 0; i < 6; i++) bits |= (uint64_t)b[2 + i] << (8 * i);
    for (int i = 0; i < 16; i++) out[i] = (uint8_t)pal[(bits >> (3 * i)) & 7];
}
long bc4_try(const uint8_t v[16], int a0, int a1, uint8_t out[8]) {
    int pal[8]; pal[0] = a0; pal[1] = a1;
    if (a0 > a1) for (int i = 1; i < 7; i++) pal[1 + i] = ((7 - i) * a0 + i * a1) / 7;
    else { for (int i = 1; i < 5; i++) pal[1 + i] = ((5 - i) * a0 + i * a1) / 5; pal[6] = 0; pal[7] = 255; }
    long err = 0; uint64_t bits = 0;
    for (int i = 0; i < 16; i++) { int best = 0, be = 1 << 30; for (int k = 0; k < 8; k++) { int e = (v[i] - pal[k]) * (v[i] - pal[k]); if (e < be) { be = e; best = k; } } err += be; bits |= (uint64_t)best << (3 * i); }
    out[0] = (uint8_t)a0; out[1] = (uint8_t)a1; for (int i = 0; i < 6; i++) out[2 + i] = (uint8_t)(bits >> (8 * i));
    return err;
}
void bc4_encode(const uint8_t v[16], uint8_t out[8]) {
    int mn = 255, mx = 0, mn2 = 255, mx2 = 0;
    for (int i = 0; i < 16; i++) { mn = std::min<int>(mn, v[i]); mx = std::max<int>(mx, v[i]); if (v[i] > 0 && v[i] < 255) { mn2 = std::min<int>(mn2, v[i]); mx2 = std::max<int>(mx2, v[i]); } }
    uint8_t t[8]; long best = bc4_try(v, mx, mn, out);
    long e = bc4_try(v, mn, mx, t); if (e < best) { best = e; memcpy(out, t, 8); }
    if (mn2 <= mx2) { e = bc4_try(v, mn2, mx2, t); if (e < best) { best = e; memcpy(out, t, 8); } }
}
const Known* find_known(const uint8_t* lin, int w, int h, bool bc5, uint64_t* hashOut) {
    const size_t bytes = bc5 ? (size_t)((w + 3) / 4) * ((h + 3) / 4) * 16 : (size_t)w * h * 2;
    uint64_t hs = fnv64(lin, bytes); if (hashOut) *hashOut = hs;
    for (const Known& k : kKnown) if (k.hash == hs && k.w == w && k.h == h && k.bc5 == bc5) return &k;
    return nullptr;
}
void decode(const uint8_t* lin, int w, int h, bool bc5, std::vector<uint8_t>& R, std::vector<uint8_t>& G) {
    R.assign((size_t)w * h, 0); G.assign((size_t)w * h, 0);
    if (!bc5) { for (size_t i = 0; i < (size_t)w * h; i++) { R[i] = lin[i * 2]; G[i] = lin[i * 2 + 1]; } return; }
    const int wB = (w + 3) / 4, hB = (h + 3) / 4;
    for (int by = 0; by < hB; by++) for (int bx = 0; bx < wB; bx++) {
        uint8_t r[16], g[16]; const uint8_t* b = lin + ((size_t)by * wB + bx) * 16; bc4_decode(b, r); bc4_decode(b + 8, g);
        for (int i = 0; i < 16; i++) { int x = bx * 4 + (i & 3), y = by * 4 + (i >> 2); if (x < w && y < h) { R[(size_t)y * w + x] = r[i]; G[(size_t)y * w + x] = g[i]; } }
    }
}
void encode(uint8_t* lin, int w, int h, bool bc5, const std::vector<uint8_t>& R, const std::vector<uint8_t>& G) {
    if (!bc5) { for (size_t i = 0; i < (size_t)w * h; i++) { lin[i * 2] = R[i]; lin[i * 2 + 1] = G[i]; } return; }
    const int wB = (w + 3) / 4, hB = (h + 3) / 4;
    for (int by = 0; by < hB; by++) for (int bx = 0; bx < wB; bx++) {
        uint8_t r[16], g[16];
        for (int i = 0; i < 16; i++) { int x = std::min(w - 1, bx * 4 + (i & 3)), y = std::min(h - 1, by * 4 + (i >> 2)); r[i] = R[(size_t)y * w + x]; g[i] = G[(size_t)y * w + x]; }
        uint8_t* b = lin + ((size_t)by * wB + bx) * 16; bc4_encode(r, b); bc4_encode(g, b + 8);
    }
}
}  // namespace

// 1 + the role when the picture is one of the game's key pictures, 0 otherwise.  lin: the picture as the game keeps it (BC5 blocks or R8G8 pixels), without any padding.
int btn_key_role(const uint8_t* lin, int w, int h, bool bc5, uint64_t* hashOut) {
    const Known* k = find_known(lin, w, h, bc5, hashOut); return k ? 1 + (int)k->role : 0;
}

static void apply_tile(uint8_t* lin, int w, int h, bool bc5, Role role, int shown) {      // the game's tile with a black symbol on its white inside (patch 300)
    std::vector<uint8_t> R, G; decode(lin, w, h, bc5, R, G);
    // the inside: part of the shape, further from its edge than the border is thick
    std::vector<int> edge; auto inShape = [&](int x, int y) { return x >= 0 && y >= 0 && x < w && y < h && G[(size_t)y * w + x] >= 128; };
    for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) if (inShape(x, y) && (!inShape(x - 1, y) || !inShape(x + 1, y) || !inShape(x, y - 1) || !inShape(x, y + 1))) edge.push_back(y * w + x);
    const float T = 0.09f * w; const float T2 = T * T;
    std::vector<uint8_t> inner((size_t)w * h, 0); int ix0 = 9999, ix1 = -1, iy0 = 9999, iy1 = -1;
    for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
        if (G[(size_t)y * w + x] < 200) continue;
        float best = 1e9f; for (int q : edge) { float dx = (float)(q % w - x), dy = (float)(q / w - y); best = std::min(best, dx * dx + dy * dy); if (best <= T2) break; }
        if (best > T2) { inner[(size_t)y * w + x] = 1; ix0 = std::min(ix0, x); ix1 = std::max(ix1, x); iy0 = std::min(iy0, y); iy1 = std::max(iy1, y); }
    }
    if (ix1 < ix0 || iy1 < iy0) return;
    for (size_t i = 0; i < (size_t)w * h; i++) if (inner[i]) R[i] = 255;                      // wipe the game's letter: white inside
    Glyph g = make_glyph(role, shown, true); if (g.empty()) return;
    float gx0, gx1, gy0, gy1; glyph_bounds(g, &gx0, &gx1, &gy0, &gy1);
    const float iw = (float)(ix1 - ix0 + 1), ih = (float)(iy1 - iy0 + 1), cx = (ix0 + ix1) / 2.f, cy = (iy0 + iy1) / 2.f;
    float sc = std::min(std::min(iw * 0.70f / std::max(1.f, gx1 - gx0), ih * 0.70f / std::max(1.f, gy1 - gy0)), 1.75f * w / 84.f);
    const float gcx = (gx0 + gx1) / 2, gcy = (gy0 + gy1) / 2, hw = 0.038f * w;
    for (int y = iy0; y <= iy1; y++) for (int x = ix0; x <= ix1; x++) {
        if (!inner[(size_t)y * w + x]) continue;
        float d = glyph_dist(g, (x - cx) / sc + gcx, (y - cy) / sc + gcy) * sc;
        float c = std::min(1.f, std::max(0.f, hw + 0.5f - d)); if (c > 0) R[(size_t)y * w + x] = (uint8_t)(255.f * (1.f - c) + 0.5f);
    }
    encode(lin, w, h, bc5, R, G);
}

static bool is_face(Role r) { return r == R_E || r == R_S || r == R_N || r == R_W; }
// a round black button (soft grey rim) filling the picture: the first channel is the look (symbol 255), the second the round shape
static void apply_disc(uint8_t* lin, int w, int h, bool bc5, Role role, int shown) {
    Glyph g = make_glyph(role, shown, true); if (g.empty()) return;
    float gx0, gx1, gy0, gy1; glyph_bounds(g, &gx0, &gx1, &gy0, &gy1); float gcx, gcy; glyph_centre(g, &gcx, &gcy);
    const float n = (float)std::min(w, h), rad = n / 2 - 1.0f, cx = w / 2.f, cy = h / 2.f;
    const float sc = std::min(0.60f * n / std::max(1.f, gx1 - gx0), 0.60f * n / std::max(1.f, gy1 - gy0)), hw = 0.040f * n;
    std::vector<uint8_t> R((size_t)w * h, 0), G((size_t)w * h, 0);
    for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
        const float qx = x + 0.5f - cx, qy = y + 0.5f - cy, d = hypotf(qx, qy);
        const float cov = std::min(1.f, std::max(0.f, rad - d + 0.5f)); if (cov <= 0) continue;
        const float t = std::max(0.f, 1.f - (rad - d) / (0.05f * n)); float look = 70.f * t * t;
        const float sd = glyph_dist(g, qx / sc + gcx, qy / sc + gcy) * sc, c = std::min(1.f, std::max(0.f, hw + 0.5f - sd));
        look = std::max(look, 255.f * c);
        R[(size_t)y * w + x] = (uint8_t)(look + 0.5f); G[(size_t)y * w + x] = (uint8_t)(255.f * cov + 0.5f);
    }
    encode(lin, w, h, bc5, R, G);
}
void btn_key_apply(uint8_t* lin, int w, int h, bool bc5, int role1) {
    const int shown = btn_shown(); if (!shown || role1 <= 0) return;
    const Role role = (Role)(role1 - 1);
    if (is_face(role)) apply_disc(lin, w, h, bc5, role, shown); else apply_tile(lin, w, h, bc5, role, shown);
}

// 0 = no colour (white symbol), else 0xRRGGBB: the colour the symbol of this key picture is blended with when it is drawn (the round face-button pictures only)
uint32_t btn_key_tint(int role1) {
    const int shown = btn_shown(); if (!shown || role1 <= 0 || !is_face((Role)(role1 - 1))) return 0;
    const uint32_t c = role_colour((Role)(role1 - 1), shown); return c == 0xFFFFFFu ? 0u : c;
}
