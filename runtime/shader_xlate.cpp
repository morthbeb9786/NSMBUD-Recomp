#include <filesystem>
#include "shader_xlate.h"
#include "mxspv.h"
#include <map>
#include <set>
#include <string>
#include <cstring>
#include <chrono>

static std::map<uint32_t, XlatedShader> g_shaders;
// patch 313: the game loads different shaders into the same memory in different levels, so the same control address can later hold another shader.
// Each (control address, code address) pair gets its own id: the first uses the control address itself, later ones a number from 0x00100000 up.
static std::map<std::pair<uint32_t, uint32_t>, uint32_t> g_vid;
static std::map<uint32_t, uint32_t> g_real_ctl, g_fp;
static uint32_t g_next_vid = 0x00100000u;
static uint32_t g_ok = 0, g_bad = 0;

bool g_xlate_all = false;
static double g_ms = 0;
static void translate_now(uint32_t ctl, XlatedShader& s);
const XlatedShader* shader_lookup(uint32_t control) {
    auto it = g_shaders.find(control);
    if (it == g_shaders.end()) return nullptr;
    if (!it->second.translated) translate_now(control, it->second);
    return &it->second;
}
void shader_stats(uint32_t* ok, uint32_t* failed) { if (ok) *ok = g_ok; if (failed) *failed = g_bad; }

// Length of a shader: the closing 'bra' to itself, plus a little slack for the scheduling word after it.
static uint32_t shader_size(uint32_t lo) {
    uint32_t avail = 0x1000;
    while (avail < 0x40000 && recomp_readable(lo + avail, 0x1000)) avail += 0x1000;
    for (uint32_t off = 0x80; off + 8 <= avail; off += 8) {
        if (((off - 0x80) / 8) % 4 == 0) continue;                 // scheduling word
        uint64_t w = RD32(lo + off) | ((uint64_t)RD32(lo + off + 4) << 32);
        if ((w & 0xfff0000000000020ull) != 0xe240000000000000ull) continue;
        int32_t rel = (int32_t)((uint32_t)((w >> 20) & 0xffffff) << 8) >> 8;
        if (rel + 8 == 0 || rel + 8 == -8) return off + 0x40 < avail ? off + 0x40 : avail;
    }
    return avail;
}

static void translate_now(uint32_t ctl, XlatedShader& s) {
    auto t0 = std::chrono::steady_clock::now();
    s.translated = true;
    uint32_t lo = s.code;
    if (!recomp_readable(lo, 0x1000)) { s.err = "code not readable"; g_bad++; return; }
    uint32_t size = shader_size(lo);
    s.size = size;
    s.c1 = lo + (((size - 0x40) + 8 + 0xff) & ~0xffu);          // the shader's constant data (bank c1) starts at the next 0x100 boundary after the closing branch
    uint32_t stagebits = RD32(lo + 0x30) & 0x1f;                // SPH type: 1 = vertex/geometry, 2 = pixel
    s.fragment = stagebits == 2;
    mx::XlateInfo info;
    s.ok = mx::translate((const uint8_t*)HP(lo + 0x80), size - 0x80, s.fragment ? mx::Stage::Fragment : mx::Stage::Vertex, s.spv, info, s.err);
    {   // keep a copy of every shader that gets translated (raw machine code, and the SPIR-V that came out) so a misbehaving draw can be examined offline
        std::error_code ec; std::filesystem::create_directories("logs/xlate", ec);
        char fn[96]; snprintf(fn, sizeof fn, "logs/xlate/ctl%08x_%s.bin", ctl, s.fragment ? "ps" : "vs");
        if (FILE* f = fopen(fn, "wb")) { fwrite(HP(lo), 1, size, f); fclose(f); }
        if (s.c1 && recomp_readable(s.c1, 0x400)) { snprintf(fn, sizeof fn, "logs/xlate/ctl%08x_c1.bin", ctl); if (FILE* f = fopen(fn, "wb")) { fwrite(HP(s.c1), 1, 0x400, f); fclose(f); } }
        if (s.ok) { snprintf(fn, sizeof fn, "logs/xlate/ctl%08x_%s.spv", ctl, s.fragment ? "ps" : "vs"); if (FILE* f = fopen(fn, "wb")) { fwrite(s.spv.data(), 4, s.spv.size(), f); fclose(f); } }
    }
    if (info.uses_global_memory) {   // the control section and whatever follows the code may hold the shader's own constant data: keep a copy to study
        char fn2[96]; snprintf(fn2, sizeof fn2, "logs/xlate/ctl%08x_control.bin", ctl);
        uint32_t rc = g_real_ctl.count(ctl) ? g_real_ctl[ctl] : ctl;
        if (recomp_readable(rc, 0x400)) if (FILE* f = fopen(fn2, "wb")) { fwrite(HP(rc), 1, 0x400, f); fclose(f); }
        snprintf(fn2, sizeof fn2, "logs/xlate/ctl%08x_after.bin", ctl);
        if (recomp_readable(lo + size, 0x1000)) if (FILE* f = fopen(fn2, "wb")) { fwrite(HP(lo + size), 1, 0x1000, f); fclose(f); }
    }
    if (false && (ctl == 0x90bb98e0u || ctl == 0x90b0f800u || ctl == 0x90b510b0u || ctl == 0x75e3f010u || ctl == 0x75e3fb48u || ctl == 0x9c3aff08u || ctl == 0x9c3b18d0u || ctl == 0x9c3add28u || ctl == 0x9c3ad4e0u || ctl == 0x9b925460u) && size > 0x80) {   // patch 193: the desert path pieces' vertex and pixel shaders - the machine code into the log
        std::vector<std::string> ls; mx::list_ops((const uint8_t*)HP(lo + 0x80), size - 0x80, ls);
        host_log("[shader-list] %08x %s shader, %zu instructions, %u bytes", ctl, s.fragment ? "pixel" : "vertex", ls.size(), size);
        for (auto& l : ls) host_log("[shader-list] %08x %s", ctl, l.c_str());
    }
    s.cbufs = info.cbufs_used; s.tex = info.tex_mask; s.texArray = info.tex_array_mask; s.texDepth = info.tex_depth_mask; s.inputs = info.input_mask; s.globalMem = info.uses_global_memory; memcpy(s.cbExtent, info.cbuf_extent, sizeof s.cbExtent);
    if (s.ok && info.approximate) host_log("[shader] note: %08x uses an approximated texture-size query", ctl);
    if (s.ok) g_ok++; else { g_bad++; host_log("[shader] FAILED %08x (%s, %u bytes): %s", ctl, s.fragment ? "pixel" : "vertex", size, s.err.c_str()); }
    g_ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    if ((g_ok + g_bad) % 100 == 0) host_log("[shader] %u translated, %u failed, %.0f ms spent translating", g_ok, g_bad, g_ms);
}

// patch 414: a shader is known by what it IS, not where the game put it. The game loads the same shader code at a different memory address in
// different levels (the lava bubble shader bacd14a0 of one level is byte for byte the shader baccd4a0 of another), and every fix in gpu_vk.cpp is
// written against one address, so in another level the fix silently did not apply (patch 274's fix and the green spots in the lava).
// A shader whose code is one of the list below is registered under the address the fixes were written for.
struct KnownShader { uint64_t hash; uint32_t id; };
// Only the lava bubble shader is switched on (kApplyOnly). The others are matched and written to the log but NOT changed, so no other level looks different from patch 412;
// switch one on here when a level shows its fix missing.
static const uint32_t kApplyOnly[] = {0xbacd14a0u};
static const KnownShader kKnownShaders[] = {
    {0x7be9bcb4d04b8cccull, 0x7cc27518u}, {0xd3ccfe43b55a1114ull, 0x8367dd60u}, {0x30c6918da1266dabull, 0x90b034c0u}, {0x2857123634082a7full, 0x90b066b8u},
    {0x346d02f37de0b8cfull, 0x90b0f800u}, {0xd31a4b9bb9c6a051ull, 0x90b510b0u}, {0xeb83b8668b57be7cull, 0x90b62700u}, {0x6efaa1b33b67273cull, 0x90c0c738u},
    {0x0b329a85a66dee82ull, 0x90bb98e0u}, {0xd0cdc4c19eff06a1ull, 0x90c02d48u}, {0x7c05921cb1919024ull, 0x90c784f0u}, {0xe96c04e086eb7250ull, 0x90cee770u},
    {0x4d93c7ec1b26c5d5ull, 0x9b912700u}, {0x6d17d0427d8eef56ull, 0x9b914840u}, {0x23d4d741e1530cd8ull, 0x9b919888u}, {0xe05c02990b8de30eull, 0x9b925460u},
    {0xf567696a59683dfeull, 0x9c3aea10u}, {0xfb71c969eaa907c0ull, 0x9c3b25b8u}, {0x79c7fa4997e36b07ull, 0xbaccd7a8u}, {0x96c22fffe545f429ull, 0xbacd14a0u},
};
static std::map<uint32_t, uint64_t> g_content;      // patch 415: the content fingerprint of every shader the game has handed over, by its registered address
uint64_t shader_content_hash(uint32_t ctl) { auto it = g_content.find(ctl); return it == g_content.end() ? 0ull : it->second; }
static uint32_t shader_known_id(uint32_t lo, uint32_t ctl, uint64_t* hout = nullptr) {
    if (hout) *hout = 0;
    if (!recomp_readable(lo, 0x1000)) return ctl;
    const uint32_t size = shader_size(lo);
    if (size < 0x100) return ctl;
    const uint32_t n = size - 0x38;                 // up to and including the closing branch, not the slack after it
    uint64_t h = 0xcbf29ce484222325ull; const uint8_t* b = (const uint8_t*)HP(lo);
    for (uint32_t i = 0; i < n; i++) { h ^= b[i]; h *= 0x100000001b3ull; }
    if (hout) *hout = h;
    for (const KnownShader& k : kKnownShaders) if (k.hash == h) {
        bool on = false; for (uint32_t a : kApplyOnly) if (a == k.id) on = true;
        if (k.id != ctl) { static int nlog = 0; if (nlog++ < 80) host_log("shader: patch 414: %08x is the same code as %08x (content %016llx): %s", ctl, k.id, (unsigned long long)h, on ? "registered as that shader, so the fixes written for it apply" : "left as it is (not switched on)"); }
        return on ? k.id : ctl;
    }
    return ctl;
}

// Called for every program the game builds. This must stay cheap: the game builds hundreds of them while loading.
static std::map<uint32_t, std::vector<uint32_t>> g_program_shaders;     // by the program object's address (fallback)
static std::map<uint32_t, std::vector<uint32_t>> g_program_by_id;       // by an id written into the object, so copies of the object still match
static const uint32_t PROG_MAGIC = 0x47525056u; static uint32_t g_next_prog = 1;
void shader_program_set(Ctx* c) {
    uint32_t cnt = c->r[1], arr = c->r[2];
    uint32_t pid = g_next_prog++;
    if (c->r[0] >= 0x10000u && recomp_readable(c->r[0], 8)) { WR32(c->r[0], PROG_MAGIC); WR32(c->r[0] + 4, pid); }
    std::vector<uint32_t>& list = g_program_by_id[pid];
    g_program_shaders[c->r[0]].clear();
    list.clear();
    for (uint32_t i = 0; i < cnt && i < 6; i++) {
        uint32_t lo = RD32(arr + 16 * i), hi = RD32(arr + 16 * i + 4), ctl = RD32(arr + 16 * i + 8);
        if (!ctl || !lo || hi != 0) continue;
        uint32_t id = ctl;
        { auto key = std::make_pair(ctl, lo);
          uint32_t fp = 2166136261u; if (recomp_readable(lo, 0x200)) for (uint32_t o = 0; o < 0x200; o += 4) fp = (fp ^ RD32(lo + o)) * 16777619u;   // what the shader memory holds right now
          auto vi = g_vid.find(key);
          bool same = vi != g_vid.end() && g_fp[vi->second] == fp;
          if (same) id = vi->second;
          else { bool used = false; for (auto& kv : g_vid) if (kv.first.first == ctl) { used = true; break; }
                 if (used) { id = g_next_vid++; static int nn; if (nn++ < 24) host_log("[shader] patch 313: control address %08x now holds another shader (code at %08x), giving it id %08x", ctl, lo, id); }
                 g_vid[key] = id; g_real_ctl[id] = ctl; g_fp[id] = fp; } }
        uint64_t chash = 0; id = shader_known_id(lo, id, &chash);      // patch 414: a shader is also known by its content (the lava bubble shader at another address)
        if (chash) g_content[id] = chash;
        list.push_back(id); g_program_shaders[c->r[0]].push_back(id);
        auto ins = g_shaders.emplace(id, XlatedShader());
        if (!ins.second) { if (!ins.first->second.translated) ins.first->second.code = lo; continue; }
        ins.first->second.code = lo;
        if (g_xlate_all) translate_now(id, ins.first->second);
    }
}

// Which of a program's shaders is the vertex one and which the pixel one (read from the shader's own header, once).
void shader_program_stages(uint32_t program, uint32_t* vs, uint32_t* fs) {
    *vs = *fs = 0;
    const std::vector<uint32_t>* shaders = nullptr;
    if (program >= 0x10000u && recomp_readable(program, 8) && RD32(program) == PROG_MAGIC) { auto bi = g_program_by_id.find(RD32(program + 4)); if (bi != g_program_by_id.end()) shaders = &bi->second; }
    if (!shaders) { auto it = g_program_shaders.find(program); if (it != g_program_shaders.end()) shaders = &it->second; }
    if (!shaders) return;
    for (uint32_t ctl : *shaders) {
        auto sh = g_shaders.find(ctl);
        if (sh == g_shaders.end() || !recomp_readable(sh->second.code + 0x30, 4)) continue;
        uint32_t type = RD32(sh->second.code + 0x30) & 0x1f;
        if (type == 1 && !*vs) *vs = ctl; else if (type == 2 && !*fs) *fs = ctl;
    }
}
