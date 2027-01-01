// patch 401: Bowser's fireballs are Mario's fireball. The game reads its effects from Effect/Static.Nin_NX_NVN.szs (Yaz0 packed, a SARC holding
// Particle.Nin_NX_NVN.ptcl, a VFXB file). The effect sets rp_Jr_FireBall and rp_Koopa_FireBall (11 emitters each, with the flame mesh that never
// drew right) are overwritten here by a copy of RP_Cmn_Fireball (Mario's, 8 emitters, only sprites) that carries their names. Nothing else in the
// game changes: it still asks for its own fireball by the same name and index, and gets Mario's data at the size its own code sets.
#pragma once
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace ptclpatch {

static inline uint32_t rd32(const uint8_t* p) { uint32_t v; memcpy(&v, p, 4); return v; }
static inline void wr32(uint8_t* p, uint32_t v) { memcpy(p, &v, 4); }

// Yaz0 -> bytes
static inline bool yaz0_decode(const std::vector<uint8_t>& in, std::vector<uint8_t>& out) {
    if (in.size() < 16 || memcmp(in.data(), "Yaz0", 4) != 0) return false;
    const uint32_t n = ((uint32_t)in[4] << 24) | ((uint32_t)in[5] << 16) | ((uint32_t)in[6] << 8) | in[7];
    if (n == 0 || n > 0x10000000u) return false;
    out.assign(n, 0);
    size_t s = 16, d = 0;
    while (d < n) {
        if (s >= in.size()) return false;
        uint8_t code = in[s++];
        for (int b = 0; b < 8 && d < n; b++, code <<= 1) {
            if (code & 0x80) { if (s >= in.size()) return false; out[d++] = in[s++]; }
            else {
                if (s + 1 >= in.size()) return false;
                uint8_t b1 = in[s++], b2 = in[s++];
                size_t dist = (((size_t)(b1 & 0xf)) << 8 | b2) + 1; size_t len = b1 >> 4;
                if (len == 0) { if (s >= in.size()) return false; len = (size_t)in[s++] + 0x12; } else len += 2;
                if (dist > d) return false;
                for (size_t k = 0; k < len && d < n; k++, d++) out[d] = out[d - dist];
            }
        }
    }
    return true;
}

// bytes -> Yaz0 that stores everything as plain bytes (no packing; the game's own unpacker reads it the same way)
static inline void yaz0_store(const std::vector<uint8_t>& in, std::vector<uint8_t>& out) {
    out.clear(); out.reserve(16 + in.size() + in.size() / 8 + 16);
    const uint32_t n = (uint32_t)in.size();
    out.push_back('Y'); out.push_back('a'); out.push_back('z'); out.push_back('0');
    out.push_back((uint8_t)(n >> 24)); out.push_back((uint8_t)(n >> 16)); out.push_back((uint8_t)(n >> 8)); out.push_back((uint8_t)n);
    for (int i = 0; i < 8; i++) out.push_back(0);
    size_t s = 0;
    while (s < in.size()) {
        out.push_back(0xff);
        for (int b = 0; b < 8 && s < in.size(); b++) out.push_back(in[s++]);
    }
}

// the one file inside the SARC: returns its offset and size
static inline bool sarc_first_file(std::vector<uint8_t>& a, const char* want, size_t& off, size_t& size) {
    if (a.size() < 0x40 || memcmp(a.data(), "SARC", 4) != 0) return false;
    uint16_t bom; memcpy(&bom, &a[6], 2); if (bom != 0xfeff) return false;      // little endian only (the Switch game)
    const uint32_t dataOff = rd32(&a[0x0c]);
    if (memcmp(&a[0x14], "SFAT", 4) != 0) return false;
    uint16_t cnt; memcpy(&cnt, &a[0x14 + 6], 2);
    const size_t nodes = 0x20, sfnt = nodes + 16 * (size_t)cnt;
    if (sfnt + 8 > a.size() || memcmp(&a[sfnt], "SFNT", 4) != 0) return false;
    for (uint16_t i = 0; i < cnt; i++) {
        const uint8_t* nd = &a[nodes + 16 * (size_t)i];
        const uint32_t attr = rd32(nd + 4), s = rd32(nd + 8), e = rd32(nd + 12);
        size_t no = sfnt + 8 + (size_t)(attr & 0xffffff) * 4; if (no >= a.size()) continue;
        std::string name((const char*)&a[no], strnlen((const char*)&a[no], 128));
        if (name == want && dataOff + (size_t)e <= a.size() && e > s) { off = dataOff + s; size = e - s; return true; }
    }
    return false;
}

struct SetRef { size_t pos = 0, size = 0; bool found = false; };
// every ESET block of the file with its name
static inline bool find_sets(const uint8_t* d, size_t n, SetRef& src, SetRef* dst, const char* const* dstNames, int ndst, std::string& why) {
    if (n < 0x100 || memcmp(d, "VFXB", 4) != 0) { why = "not a VFXB file"; return false; }
    size_t esta = 0x40; if (memcmp(d + esta, "ESTA", 4) != 0) { why = "no ESTA block at 0x40"; return false; }
    int32_t child = (int32_t)rd32(d + esta + 8); if (child <= 0) { why = "ESTA has no children"; return false; }
    size_t p = esta + (size_t)child; int sets = 0;
    while (p + 0x88 < n && memcmp(d + p, "ESET", 4) == 0) {
        sets++;
        const uint32_t size = rd32(d + p + 4); const int32_t nxt = (int32_t)rd32(d + p + 12);
        std::string name((const char*)d + p + 0x30, strnlen((const char*)d + p + 0x30, 63));
        if (name == "RP_Cmn_Fireball") { src.pos = p; src.size = size; src.found = true; }
        for (int i = 0; i < ndst; i++) if (name == dstNames[i]) { dst[i].pos = p; dst[i].size = size; dst[i].found = true; }
        if (nxt <= 0) break; p += (size_t)nxt;
    }
    if (sets < 100) { why = "only " + std::to_string(sets) + " effect sets found"; return false; }
    return true;
}

// patch 411: Bowser's fireballs (Mario's fireball data) spin slower. The spin of a sprite is its rotation speed, an angle per frame in radians
// (round angles: 15 degrees = 0.2618, 20 = 0.34907 ...). Read from the data of RP_Cmn_Fireball: each emitter (EMTR, found by its name) keeps one
// such angle at a fixed place. Every place is checked against the value it must hold before it is changed, so a game file that differs is left alone.
static constexpr float kSpinFactor = 0.06f;      // 6 percent of Mario's speed: near a stop, still turning
struct SpinSpot { const char* emitter; uint32_t off; float expect; };
static const SpinSpot kSpinSpots[] = {
    {"dark", 0x794, 0.5236f}, {"core_back", 0x80c, -0.34907f}, {"firechip", 0x81c, 0.2618f},
    {"core_front", 0x768, -0.34907f}, {"bubble_s", 0x748, -0.43633f}, {"bubble_l", 0x81c, 0.17453f},
};
static inline std::string slow_spin(uint8_t* set, size_t setSize, float factor) {
    std::string log; char t[160]; int changed = 0, seen = 0;
    size_t p = 0;
    for (size_t q = 0x40; q + 0x10 < setSize; q += 4) if (memcmp(set + q, "EMTR", 4) == 0) { p = q; break; }
    while (p && p + 0x10 < setSize && memcmp(set + p, "EMTR", 4) == 0) {
        const uint32_t sz = rd32(set + p + 4); if (sz < 0x100 || p + sz > setSize) break;
        seen++;
        char nm[48] = {0};
        for (size_t k = 0x50; k + 4 < (size_t)sz && k < 0x200; k++) {      // the emitter's own name: first text of 4+ letters in its head
            size_t l = 0; while (k + l < sz && l < 40 && ((set[p + k + l] >= 'a' && set[p + k + l] <= 'z') || (set[p + k + l] >= 'A' && set[p + k + l] <= 'Z') || set[p + k + l] == '_')) l++;
            if (l >= 4 && set[p + k + l] == 0) { memcpy(nm, set + p + k, l); break; }
            if (l) k += l;
        }
        for (const SpinSpot& sp : kSpinSpots) {
            if (strcmp(nm, sp.emitter) != 0 || sp.off + 4 > sz) continue;
            float v; memcpy(&v, set + p + sp.off, 4);
            if (!(v > sp.expect - 0.0005f && v < sp.expect + 0.0005f)) { snprintf(t, sizeof t, "%s@%x holds %.5f not %.5f, left alone; ", nm, sp.off, v, sp.expect); log += t; continue; }
            const float nv = v * factor; memcpy(set + p + sp.off, &nv, 4); changed++;
            snprintf(t, sizeof t, "%s@%x %.5f -> %.5f; ", nm, sp.off, v, nv); log += t;
        }
        p += sz;
    }
    snprintf(t, sizeof t, "spin: %d of %d emitters' angles slowed to %.0f%%; ", changed, seen, factor * 100.0f);
    return std::string(t) + log;
}

// copies Mario's fireball over the two Bowser fireball sets. Returns the log text (empty text and false = left alone)
static inline bool patch_ptcl(uint8_t* d, size_t n, std::string& log) {
    static const char* const dstNames[2] = {"rp_Jr_FireBall", "rp_Koopa_FireBall"};
    SetRef src, dst[2]; std::string why;
    if (!find_sets(d, n, src, dst, dstNames, 2, why)) { log = why; return false; }
    if (!src.found) { log = "RP_Cmn_Fireball not found"; return false; }
    int done = 0; char t[160]; log.clear();
    for (int i = 0; i < 2; i++) {
        if (!dst[i].found) { log += std::string(dstNames[i]) + " not found; "; continue; }
        if (src.size > dst[i].size) { snprintf(t, sizeof t, "%s too small (%zu < %zu); ", dstNames[i], dst[i].size, src.size); log += t; continue; }
        uint8_t* o = d + dst[i].pos; const uint32_t keepNext = rd32(o + 12), keepSize = (uint32_t)dst[i].size;
        uint8_t name[0x40]; memcpy(name, o + 0x30, 0x40);
        memcpy(o, d + src.pos, src.size);                         // Mario's set, header and all emitters
        memset(o + src.size, 0, dst[i].size - src.size);          // what is left of the old slot
        wr32(o + 4, keepSize); wr32(o + 12, keepNext);           // the slot keeps its place in the chain
        memcpy(o + 0x30, name, 0x40);                              // and its own name
        snprintf(t, sizeof t, "%s (slot at 0x%zx, %zu bytes) now holds RP_Cmn_Fireball (%zu bytes); ", dstNames[i], dst[i].pos, dst[i].size, src.size); log += t; done++;
        log += slow_spin(o, src.size, kSpinFactor);
    }
    return done > 0;
}

// whole file: Yaz0 -> SARC -> ptcl -> Yaz0
static inline bool patch_static_szs(const std::vector<uint8_t>& in, std::vector<uint8_t>& out, std::string& log) {
    std::vector<uint8_t> sarc;
    if (!yaz0_decode(in, sarc)) { log = "cannot unpack Yaz0"; return false; }
    size_t off = 0, sz = 0;
    if (!sarc_first_file(sarc, "Particle.Nin_NX_NVN.ptcl", off, sz)) { log = "Particle.Nin_NX_NVN.ptcl not found in the SARC"; return false; }
    if (!patch_ptcl(sarc.data() + off, sz, log)) return false;
    yaz0_store(sarc, out);
    return true;
}

// Effect/Eset.param: 20-byte entries (effect set number, scale, 0, 0, 0). The two Bowser fireball sets are drawn bigger by the factor (Mario's fireball data is the same size as his, Bowser's is about twice that)
static inline int enlarge_eset_param(std::vector<uint8_t>& d, float factor, std::string& log) {
    if (d.size() < 20 || d.size() % 20 != 0) { log = "unexpected size"; return 0; }
    int n = 0; char t[96]; log.clear();
    for (size_t o = 0; o + 20 <= d.size(); o += 20) {
        const uint32_t id = rd32(&d[o]); if (id != 285u && id != 333u) continue;      // rp_Jr_FireBall, rp_Koopa_FireBall
        float sc; memcpy(&sc, &d[o + 4], 4); if (!(sc > 0.0f && sc < 20.0f)) continue;
        const float ns = sc * factor; memcpy(&d[o + 4], &ns, 4); snprintf(t, sizeof t, "set %u scale %.2f -> %.2f; ", id, sc, ns); log += t; n++;
    }
    return n;
}

}  // namespace ptclpatch
