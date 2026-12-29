// Button symbols drawn from stroke lists (patch 299/300): shared by btnfont.cpp (the game's text font) and btnkeys.cpp (the game's key pictures).
// Nothing here comes from the game: every symbol is a few lines, in a box about 22 units tall (y down, as the symbol is seen).
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace btnglyph {
enum Role { R_E, R_S, R_N, R_W, R_L, R_R, R_TL, R_TR, R_PLUS, R_MINUS };      // E S N W: the right, bottom, top, left face buttons; TL TR: ZL ZR
struct Pt { float x, y; };
typedef std::vector<std::vector<Pt>> Glyph;
inline Glyph circle(float r) { std::vector<Pt> s; for (int i = 0; i <= 32; i++) s.push_back({r * cosf(6.2831853f * i / 32), r * sinf(6.2831853f * i / 32)}); return {s}; }
inline Glyph shift(const Glyph& g, float dx) { Glyph o = g; for (auto& s : o) for (auto& p : s) p.x += dx; return o; }
inline void add(Glyph& a, const Glyph& b) { a.insert(a.end(), b.begin(), b.end()); }
inline Glyph text2(const Glyph& a, float wa, const Glyph& b, float wb) { float tot = wa + wb + 3, x = -tot / 2; Glyph o = shift(a, x + wa / 2); add(o, shift(b, x + wa + 3 + wb / 2)); return o; }
inline const Glyph& gL() { static const Glyph g = {{{-5, -10}, {-5, 10}, {5.5f, 10}}}; return g; }
inline std::vector<Pt> arc(float cx, float cy, float r, float a0, float a1, int n = 10) { std::vector<Pt> v; for (int i = 0; i <= n; i++) { float a = (a0 + (a1 - a0) * i / n) * 0.0174532925f; v.push_back({cx + r * cosf(a), cy + r * sinf(a)}); } return v; }
inline std::vector<Pt> cat(std::vector<Pt> a, const std::vector<Pt>& b) { a.insert(a.end(), b.begin(), b.end()); return a; }
inline const Glyph& gR() { static const Glyph g = {cat(cat({{-5, 10}, {-5, -10}, {1, -10}}, arc(1, -5.25f, 4.75f, -90, 90)), {{-5, -0.5f}}), {{0, -0.5f}, {5.5f, 10}}}; return g; }
inline const Glyph& gB() { static const Glyph g = {cat(cat({{-5, 10}, {-5, -10}, {1, -10}}, arc(1, -5.1f, 4.9f, -90, 90)), {{-5, -0.2f}}), cat(cat({{1, -0.2f}}, arc(1, 5.1f, 5.1f, -90, 90)), {{-5, 10.2f}})}; return g; }
inline const Glyph& gT() { static const Glyph g = {{{-6, -10}, {6, -10}}, {{0, -10}, {0, 10}}}; return g; }
inline const Glyph& gOne() { static const Glyph g = {{{-3, -6}, {1.5f, -10}, {1.5f, 10}}}; return g; }
inline const Glyph& gTwo() { static const Glyph g = {{{-4.5f, -6}, {-2, -9.5f}, {3, -9.5f}, {5.5f, -6.5f}, {5.5f, -3}, {-5, 10}, {5.5f, 10}}}; return g; }
inline const Glyph& gA() { static const Glyph g = {{{-6.5f, 10}, {0, -10}, {6.5f, 10}}, {{-3.8f, 2.5f}, {3.8f, 2.5f}}}; return g; }
inline const Glyph& gX() { static const Glyph g = {{{-6, -10}, {6, 10}}, {{-6, 10}, {6, -10}}}; return g; }
inline const Glyph& gY() { static const Glyph g = {{{-6.5f, -10}, {0, 0}, {6.5f, -10}}, {{0, 0}, {0, 10}}}; return g; }
// shown: 1 = Xbox, 2 = PlayStation.  letters: the face buttons of an Xbox pad are drawn as letters (the font keeps the game's own letters and swaps them instead).
inline Glyph make_glyph(Role role, int shown, bool letters) {
    const bool ps = shown == 2;
    switch (role) {
        case R_E: case R_S: case R_N: case R_W:
            if (!ps) { if (!letters) return {}; return role == R_E ? gB() : role == R_S ? gA() : role == R_N ? gY() : gX(); }
            if (role == R_E) return circle(11);
            if (role == R_S) return {{{-9, -9}, {9, 9}}, {{-9, 9}, {9, -9}}};
            if (role == R_N) return {{{0, -11.5f}, {11.5f, 8.5f}, {-11.5f, 8.5f}, {0, -11.5f}}};
            return {{{-10, -10}, {10, -10}, {10, 10}, {-10, 10}, {-10, -10}}};
        case R_L: return ps ? text2(gL(), 11, gOne(), 8) : text2(gL(), 11, gB(), 11);
        case R_R: return ps ? text2(gR(), 12, gOne(), 8) : text2(gR(), 12, gB(), 11);
        case R_TL: return ps ? text2(gL(), 11, gTwo(), 11) : text2(gL(), 11, gT(), 12);
        case R_TR: return ps ? text2(gR(), 12, gTwo(), 11) : text2(gR(), 12, gT(), 12);
        case R_PLUS: return {{{-9, -7}, {9, -7}}, {{-9, 0}, {9, 0}}, {{-9, 7}, {9, 7}}};                                  // Options / Menu: three lines
        case R_MINUS:
            if (ps) return {{{-9, -7}, {-9, -7}}, {{-4, -7}, {9, -7}}, {{-9, 0}, {-9, 0}}, {{-4, 0}, {9, 0}}, {{-9, 7}, {-9, 7}}, {{-4, 7}, {9, 7}}};   // Create: dotted lines
            return {{{-10, -3}, {-10, -10}, {3, -10}, {3, -3}, {-10, -3}}, {{-3, 3}, {-3, 10}, {10, 10}, {10, 3}, {-3, 3}}};   // View: two squares
    }
    return {};
}
inline float seg_dist(float px, float py, Pt a, Pt b) {
    float dx = b.x - a.x, dy = b.y - a.y, l2 = dx * dx + dy * dy, t = l2 > 0 ? ((px - a.x) * dx + (py - a.y) * dy) / l2 : 0; t = std::min(1.f, std::max(0.f, t));
    float qx = a.x + t * dx - px, qy = a.y + t * dy - py; return sqrtf(qx * qx + qy * qy);
}
inline float glyph_dist(const Glyph& g, float px, float py) {
    float d = 1e9f;
    for (auto& s : g) { if (s.size() == 1) d = std::min(d, hypotf(px - s[0].x, py - s[0].y)); for (size_t i = 0; i + 1 < s.size(); i++) d = std::min(d, seg_dist(px, py, s[i], s[i + 1])); }
    return d;
}
inline void glyph_bounds(const Glyph& g, float* x0, float* x1, float* y0, float* y1) {
    *x0 = *y0 = 1e9f; *x1 = *y1 = -1e9f;
    for (auto& s : g) for (auto& p : s) { *x0 = std::min(*x0, p.x); *x1 = std::max(*x1, p.x); *y0 = std::min(*y0, p.y); *y1 = std::max(*y1, p.y); }
}
// Where a symbol is centred: the middle of its box, except the triangle, which is centred on its centre of gravity (its box centre looks too low) - patch 303.
inline void glyph_centre(const Glyph& g, float* cx, float* cy) {
    float x0, x1, y0, y1; glyph_bounds(g, &x0, &x1, &y0, &y1); *cx = (x0 + x1) / 2; *cy = (y0 + y1) / 2;
    if (g.size() == 2 && g[0].size() > 10 && g[1].size() > 5 && g[0][0].x == -5 && g[0][0].y == 10) *cx -= 0.9f;        // the Xbox B: its tall stem on the left made it look left of centre, so it is drawn a little to the right
    if (g.size() == 1 && g[0].size() == 4 && g[0][0].x == g[0][3].x && g[0][0].y == g[0][3].y) {       // a closed three-point shape
        float tx = (g[0][0].x + g[0][1].x + g[0][2].x) / 3, ty = (g[0][0].y + g[0][1].y + g[0][2].y) / 3;
        if (g[0][0].x == 0 && g[0][0].y < g[0][1].y) { *cx = tx; *cy = ty; }                          // point up: the PlayStation triangle
    }
}
// patch 303: black buttons with a coloured symbol.  The face buttons take the colour of the button on the pad being shown; everything else is white on black.
// Xbox: A green, B red, X blue, Y yellow.  PlayStation: cross blue, circle red, square pink, triangle green.  0xFFFFFF = no colour (white symbol).
inline uint32_t role_colour(Role role, int shown) {
    if (shown == 2) { switch (role) { case R_E: return 0xE8403C; case R_S: return 0x5C8DE8; case R_N: return 0x2FC48D; case R_W: return 0xE58BC0; default: return 0xFFFFFF; } }
    switch (role) { case R_E: return 0xE5362E; case R_S: return 0x6CBF3A; case R_W: return 0x3A93E8; case R_N: return 0xF5B81B; default: return 0xFFFFFF; }
}
// Paints one button (black disc, soft grey rim, symbol) into a w x h block of an RGBA8 picture (row stride in pixels), straight alpha.  flip: the block is stored upside down.
inline void paint_button(uint32_t* px, int stride, int w, int h, Role role, int shown, bool flip) {
    Glyph g = make_glyph(role, shown, true); if (g.empty()) return;
    float gx0, gx1, gy0, gy1; glyph_bounds(g, &gx0, &gx1, &gy0, &gy1);
    const float gw = std::max(1.f, gx1 - gx0), gh = std::max(1.f, gy1 - gy0); float gcx, gcy; glyph_centre(g, &gcx, &gcy);
    const float n = (float)std::min(w, h), R = n / 2 - 1.0f, cx = w / 2.f, cy = h / 2.f;
    const uint32_t colour = role_colour(role, shown);
    const bool face = role == R_E || role == R_S || role == R_N || role == R_W;
    float sc = std::min(0.60f * n / gw, 0.60f * n / gh);
    if (!face) sc = std::min(sc, std::min(0.62f * n / gw, 0.40f * n / gh));
    const float hw = 0.040f * n;
    const float cr = ((colour >> 16) & 255) / 255.f, cg = ((colour >> 8) & 255) / 255.f, cb = (colour & 255) / 255.f;
    for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
        float acc[3] = {0, 0, 0}, cov = 0; const int N = 4;
        for (int sy = 0; sy < N; sy++) for (int sx = 0; sx < N; sx++) {
            float qx = x + (sx + .5f) / N - cx, qy = y + (sy + .5f) / N - cy, d = hypotf(qx, qy);
            if (d > R) continue; cov += 1;
            float t = std::max(0.f, 1.f - (R - d) / (0.05f * n)), v = 0.07f + 0.28f * t * t, col[3] = {v, v, v + 0.01f};
            if (glyph_dist(g, qx / sc + gcx, qy / sc + gcy) * sc <= hw) { col[0] = cr; col[1] = cg; col[2] = cb; }
            for (int i = 0; i < 3; i++) acc[i] += col[i];
        }
        uint32_t o = 0; if (cov > 0) {
            auto b = [&](float v) { return (uint32_t)std::min(255.f, std::max(0.f, v * 255.f + 0.5f)); };
            o = b(acc[0] / cov) | (b(acc[1] / cov) << 8) | (b(acc[2] / cov) << 16) | (b(cov / (N * N)) << 24);
        }
        px[(size_t)(flip ? h - 1 - y : y) * stride + x] = o;
    }
}
}  // namespace btnglyph
