// Controller button symbols in the game's text font (patch 299).
// The game's text font (the one that draws "A Confirm", "L Delete", "Y + R") holds its button symbols as 8-bit glyph cells in one layer of a big
// array texture (1024x1024, BC4, 63 layers).  Each symbol is a ring with a letter inside.  The ring is kept; the letter inside is wiped and a new
// symbol is drawn in the same style (a bright core line with a grey halo), so the game's own shader colours it the way it colours the letters.
//   Xbox:        A and B, X and Y swap places (the game's A is the right-hand button, which is B on an Xbox pad); L / R become LB / RB, ZL / ZR become LT / RT.
//   PlayStation: Circle, Cross, Triangle, Square; L1 / R1, L2 / R2; Options and Create.
// Nothing from the game is stored here: the symbols are drawn from the stroke lists below, on top of the game's own ring.
#include "btnicons.h"
#include "btnglyph.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

using namespace btnglyph;
namespace {
constexpr int kW = 1024, kPW = 83, kPH = 98, kLayerBlocks = 256;
struct Cell { int col, row, group; Role role; int rx0, rx1, ry0, ry1; };      // group: which four face buttons swap among themselves; ring box = how the cell is recognised
const Cell kCells[] = {
    {11, 0, 1, R_E, 6, 67, 17, 77}, {0, 1, 1, R_S, 6, 67, 17, 77}, {1, 1, 1, R_N, 6, 67, 17, 77}, {2, 1, 1, R_W, 6, 67, 17, 77},       // A B X Y
    {3, 1, 0, R_L, 7, 67, 18, 76}, {4, 1, 0, R_R, 7, 67, 18, 76},                                                                      // L R
    {8, 6, 0, R_PLUS, 6, 67, 17, 77}, {9, 6, 0, R_MINUS, 6, 67, 17, 77},                                                              // + -
    {3, 7, 2, R_E, 6, 67, 17, 77}, {4, 7, 2, R_S, 6, 67, 17, 77}, {5, 7, 2, R_N, 6, 67, 17, 77}, {6, 7, 2, R_W, 6, 67, 17, 77},       // a b x y (small)
    {7, 7, 0, R_L, 6, 69, 16, 78}, {8, 7, 0, R_R, 6, 69, 16, 78}, {9, 7, 0, R_L, 6, 67, 24, 70}, {10, 7, 0, R_R, 7, 68, 24, 70},     // L R (other frames)
    {11, 7, 0, R_TL, 6, 67, 21, 72}, {0, 8, 0, R_TR, 7, 68, 21, 72},                                                                   // ZL ZR
};
constexpr int kNCells = (int)(sizeof kCells / sizeof kCells[0]);

// ---- BC4 -------------------------------------------------------------------------------------------------------------------------------------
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
    for (int i = 0; i < 16; i++) {
        int best = 0, be = 1 << 30; for (int k = 0; k < 8; k++) { int e = (v[i] - pal[k]) * (v[i] - pal[k]); if (e < be) { be = e; best = k; } }
        err += be; bits |= (uint64_t)best << (3 * i);
    }
    out[0] = (uint8_t)a0; out[1] = (uint8_t)a1; for (int i = 0; i < 6; i++) out[2 + i] = (uint8_t)(bits >> (8 * i));
    return err;
}
void bc4_encode(const uint8_t v[16], uint8_t out[8]) {
    int mn = 255, mx = 0, mn2 = 255, mx2 = 0;
    for (int i = 0; i < 16; i++) { mn = std::min<int>(mn, v[i]); mx = std::max<int>(mx, v[i]); if (v[i] > 0 && v[i] < 255) { mn2 = std::min<int>(mn2, v[i]); mx2 = std::max<int>(mx2, v[i]); } }
    uint8_t t[8]; long best = bc4_try(v, mx, mn, out);                    // eight levels between the two ends (when mx > mn)
    long e = bc4_try(v, mn, mx, t); if (e < best) { best = e; memcpy(out, t, 8); }               // six levels plus 0 and 255
    if (mn2 <= mx2) { e = bc4_try(v, mn2, mx2, t); if (e < best) { best = e; memcpy(out, t, 8); } }   // the same, with the ends taken from the grey values only: suits the three-level look of this font
}
void decode_layer(const uint8_t* bc, std::vector<uint8_t>& img) {
    img.assign((size_t)kW * kW, 0);
    for (int by = 0; by < kLayerBlocks; by++) for (int bx = 0; bx < kLayerBlocks; bx++) {
        uint8_t px[16]; bc4_decode(bc + ((size_t)by * kLayerBlocks + bx) * 8, px);
        for (int i = 0; i < 16; i++) img[(size_t)(by * 4 + (i >> 2)) * kW + bx * 4 + (i & 3)] = px[i];
    }
}

// ---- the ring of a cell: the biggest bright outline; its inside is where the letter was ----------------------------------------------------------
struct Ring { bool ok = false; int bx0 = 0, bx1 = 0, by0 = 0, by1 = 0; std::vector<uint8_t> inner; int ix0 = 999, ix1 = -1, iy0 = 999, iy1 = -1; };
Ring analyse(const std::vector<uint8_t>& img, int x0, int y0) {
    Ring r; const int n = kPW * kPH; std::vector<uint8_t> core(n), seen(n, 0); std::vector<int> comp(n, -1);
    for (int y = 0; y < kPH; y++) for (int x = 0; x < kPW; x++) { int gx = x0 + x, gy = y0 + y; core[y * kPW + x] = (gx < kW && gy < kW && gy >= 0) ? img[(size_t)gy * kW + gx] >= 200 : 0; }
    int bestA = 0, bestId = -1, id = 0; std::vector<int> stack;
    for (int s = 0; s < n; s++) {
        if (!core[s] || comp[s] >= 0) continue;
        int minx = 999, maxx = -1, miny = 999, maxy = -1; stack.clear(); stack.push_back(s); comp[s] = id;
        while (!stack.empty()) {
            int p = stack.back(); stack.pop_back(); int x = p % kPW, y = p / kPW;
            minx = std::min(minx, x); maxx = std::max(maxx, x); miny = std::min(miny, y); maxy = std::max(maxy, y);
            const int dx[4] = {1, -1, 0, 0}, dy[4] = {0, 0, 1, -1};
            for (int k = 0; k < 4; k++) { int nx = x + dx[k], ny = y + dy[k]; if (nx < 0 || ny < 0 || nx >= kPW || ny >= kPH) continue; int q = ny * kPW + nx; if (core[q] && comp[q] < 0) { comp[q] = id; stack.push_back(q); } }
        }
        int a = (maxx - minx + 1) * (maxy - miny + 1);
        if (a > bestA) { bestA = a; bestId = id; r.bx0 = minx; r.bx1 = maxx; r.by0 = miny; r.by1 = maxy; }
        id++;
    }
    if (bestId < 0) return r;
    std::vector<int> ring; for (int p = 0; p < n; p++) if (comp[p] == bestId) ring.push_back(p);
    // the outside: not ring, reachable from the cell edge
    std::vector<uint8_t> outside(n, 0); stack.clear();
    auto push = [&](int x, int y) { int p = y * kPW + x; if (comp[p] != bestId && !outside[p]) { outside[p] = 1; stack.push_back(p); } };
    for (int x = 0; x < kPW; x++) { push(x, 0); push(x, kPH - 1); } for (int y = 0; y < kPH; y++) { push(0, y); push(kPW - 1, y); }
    while (!stack.empty()) {
        int p = stack.back(); stack.pop_back(); int x = p % kPW, y = p / kPW;
        if (x > 0) push(x - 1, y); if (x < kPW - 1) push(x + 1, y); if (y > 0) push(x, y - 1); if (y < kPH - 1) push(x, y + 1);
    }
    r.inner.assign(n, 0);
    for (int y = 0; y < kPH; y++) for (int x = 0; x < kPW; x++) {
        int p = y * kPW + x; if (outside[p] || comp[p] == bestId) continue;
        int bd = 1 << 30; for (int q : ring) { int qx = q % kPW - x, qy = q / kPW - y; bd = std::min(bd, qx * qx + qy * qy); }
        if (bd > 64) { r.inner[p] = 1; r.ix0 = std::min(r.ix0, x); r.ix1 = std::max(r.ix1, x); r.iy0 = std::min(r.iy0, y); r.iy1 = std::max(r.iy1, y); }     // more than 8 pixels from the ring: the halo of the ring ends before that
    }
    r.ok = r.ix1 >= r.ix0 && r.iy1 >= r.iy0; return r;
}

float profile(float d) {      // 255 on the stroke, a grey halo around it, as the game's own letters have
    if (d <= 1.75f) return 255.f; if (d <= 2.75f) return 255.f - (d - 1.75f) * 127.f; if (d <= 6.75f) return 128.f; if (d <= 7.75f) return 128.f - (d - 6.75f) * 128.f; return 0.f;
}
void draw_glyph(std::vector<uint8_t>& img, int x0, int y0, const Ring& r, const Glyph& g) {
    if (g.empty() || !r.ok) return;
    float gx0, gx1, gy0, gy1; glyph_bounds(g, &gx0, &gx1, &gy0, &gy1);
    float iw = (float)(r.ix1 - r.ix0 + 1), ih = (float)(r.iy1 - r.iy0 + 1), cx = (r.ix0 + r.ix1) / 2.f, cy = (r.iy0 + r.iy1) / 2.f;
    float sc = std::min(1.f, std::min((iw - 8.f) / std::max(1.f, gx1 - gx0), (ih - 8.f) / std::max(1.f, gy1 - gy0))); sc = std::max(sc, 0.5f);
    float gcx, gcy; glyph_centre(g, &gcx, &gcy);
    for (int y = std::max(0, r.iy0 - 9); y <= std::min(kPH - 1, r.iy1 + 9); y++) for (int x = std::max(0, r.ix0 - 9); x <= std::min(kPW - 1, r.ix1 + 9); x++) {
        int gx = x0 + x, gy = y0 + y; if (gx >= kW || gy >= kW || gy < 0) continue;
        float px = (x - cx) / sc + gcx, py = -(y - cy) / sc + gcy;       // the picture is stored upside down
        float d = glyph_dist(g, px, py);
        float v = profile(d * sc); uint8_t& o = img[(size_t)gy * kW + gx]; if (v > o) o = (uint8_t)(v + 0.5f);
    }
}
}  // namespace

// 1 = this layer holds the game's button symbols (every cell has the expected ring), 0 = something else
int btn_font_classify(const uint8_t* bc4Layer) {
    std::vector<uint8_t> img; decode_layer(bc4Layer, img); int ok = 0;
    for (int i = 0; i < kNCells; i++) {
        const Cell& c = kCells[i]; Ring r = analyse(img, c.col * kPW, kW - (c.row + 1) * kPH);
        if (r.ok && std::abs(r.bx0 - c.rx0) <= 1 && std::abs(r.bx1 - c.rx1) <= 1 && std::abs(r.by0 - c.ry0) <= 1 && std::abs(r.by1 - c.ry1) <= 1) ok++;
    }
    return ok >= kNCells - 2 ? 1 : 0;
}

void btn_font_apply(uint8_t* bc4Layer) {
    const int shown = btn_shown(); if (!shown) return;
    std::vector<uint8_t> orig; decode_layer(bc4Layer, orig); std::vector<uint8_t> out = orig;
    for (int i = 0; i < kNCells; i++) {
        const Cell& c = kCells[i]; const int x0 = c.col * kPW, y0 = kW - (c.row + 1) * kPH;
        if (c.role <= R_W && shown == 1) {          // Xbox: the pictures of the face buttons swap places (A <-> B, X <-> Y), copied whole from the game's own cells
            Role from = c.role == R_E ? R_S : c.role == R_S ? R_E : c.role == R_N ? R_W : R_N;
            if (c.role == R_W) from = R_N;
            for (int k = 0; k < kNCells; k++) if (kCells[k].group == c.group && kCells[k].role == from) {
                const int sx = kCells[k].col * kPW, sy = kW - (kCells[k].row + 1) * kPH;
                for (int y = 0; y < kPH; y++) for (int x = 0; x < kPW; x++) if (y0 + y < kW && sy + y < kW && x0 + x < kW && sx + x < kW) out[(size_t)(y0 + y) * kW + x0 + x] = orig[(size_t)(sy + y) * kW + sx + x];
                break;
            }
            continue;
        }
        Ring r = analyse(orig, x0, y0); if (!r.ok) continue;
        for (int y = 0; y < kPH; y++) for (int x = 0; x < kPW; x++) if (r.inner[y * kPW + x] && y0 + y < kW && x0 + x < kW) out[(size_t)(y0 + y) * kW + x0 + x] = 0;     // wipe the letter
        draw_glyph(out, x0, y0, r, make_glyph(c.role, shown, false));
    }
    for (int by = 0; by < kLayerBlocks; by++) for (int bx = 0; bx < kLayerBlocks; bx++) {
        uint8_t a[16], b[16]; bool diff = false;
        for (int i = 0; i < 16; i++) { size_t q = (size_t)(by * 4 + (i >> 2)) * kW + bx * 4 + (i & 3); a[i] = orig[q]; b[i] = out[q]; if (a[i] != b[i]) diff = true; }
        if (diff) bc4_encode(b, bc4Layer + ((size_t)by * kLayerBlocks + bx) * 8);
    }
}
