// Records the game's graphics commands (nvnCommandBuffer* calls and the state objects they use) as GpuCmd lists,
// and replays them through gpu_vk.cpp when the game submits a command buffer to the queue.
#include <set>
#include "host.h"
#include "gpu.h"
#include "gfx_vk.h"
#include "display.h"
#include "shader_xlate.h"
#include <map>
#include <string>
#include <vector>
#include <cstring>

bool nvn_texture_info(uint32_t tex, uint32_t* w, uint32_t* h, uint32_t* fmt);     // imports_nvn.cpp
uint32_t nvn_texture_key(uint32_t addr);                                         // imports_nvn.cpp: copy-proof id of a texture object (0 if none)

typedef std::vector<GpuCmd> CmdList;
static std::map<uint32_t, CmdList> g_rec;           // command buffers being recorded, by the buffer's address
static std::map<uint32_t, CmdList> g_done;          // finished recordings, by the handle given to the game
static uint32_t g_next_handle = 0x20000000;
static std::map<uint32_t, uint32_t> g_pool_tex;     // texture pool id -> the game's texture object (nvnTexturePoolRegisterTexture)
uint32_t nvn_pool_texture(uint32_t id) { auto it = g_pool_tex.find(id); return it == g_pool_tex.end() ? 0 : it->second; }
static std::map<uint32_t, uint32_t> g_pool_swz;    // texture pool id -> channel swizzle
uint32_t nvn_pool_swizzle(uint32_t id) { auto it = g_pool_swz.find(id); return it == g_pool_swz.end() ? 0 : it->second; }
uint64_t g_nvn_pool_regs = 0;
static void pool_register_texture(Ctx* c) {
    uint32_t k = nvn_texture_key(c->r[2]); g_pool_tex[c->r[1]] = k ? k : c->r[2]; g_nvn_pool_regs++;
    { uint32_t sw = nvn_view_swizzle(c->r[3]); if (!sw) sw = nvn_texture_object_swizzle(c->r[2]); g_pool_swz[c->r[1]] = sw; static int n; if (sw && (sw & 0xffff) != 0x5432 && n++ < 60)   /* identity (2 3 4 5) is not interesting */ host_log("gpu: pool id %u uses channel swizzle %u %u %u %u", c->r[1], sw & 15, sw >> 4 & 15, sw >> 8 & 15, sw >> 12 & 15); }
    static int n; if (n++ < 8) host_log("gpu: texture pool %08x: id %u -> object %08x (%s)", c->r[0], c->r[1], c->r[2], k ? "known texture" : "not a texture we created");
    RET(c, 0);
}
static std::map<uint32_t, GpuBlend> g_cur_blend;    // the blend state a command buffer has bound so far

static inline uint32_t ARG(Ctx* c, int n) { return RD32(c->r[13] + 4 * n); }       // n-th word on the stack (arguments after r3)
uint64_t g_nvn_rec_draws = 0, g_nvn_submitted = 0, g_nvn_missing = 0, g_nvn_cmds = 0, g_nvn_extra = 0;
static GpuCmd& rec(Ctx* c, GpuOp op) { CmdList& l = g_rec[c->r[0]]; l.emplace_back(); l.back().op = op; return l.back(); }

// ---- state objects (kept on the host, keyed by the object's address) -----------------------------
struct TargetBlend { uint8_t srcRGB = 2, dstRGB = 1, srcA = 2, dstA = 1, eqRGB = 1, eqA = 1; };
struct BlendS { uint8_t cur = 0; TargetBlend t[8]; };
struct ColorS { uint8_t en[8] = {0, 0, 0, 0, 0, 0, 0, 0}; uint8_t alphaFunc = 8; };
struct MaskS  { uint8_t m[8] = {15, 15, 15, 15, 15, 15, 15, 15}; };
static std::map<uint32_t, BlendS> g_blend;
static std::map<uint32_t, ColorS> g_color;
static std::map<uint32_t, MaskS> g_mask;
static std::map<uint32_t, GpuDepth> g_depth;
static std::map<uint32_t, GpuRaster> g_raster;

static void blend_defaults(Ctx* c) { g_blend[c->r[0]] = BlendS(); }
static void blend_target(Ctx* c) { g_blend[c->r[0]].cur = c->r[1] & 7; }
static void blend_func(Ctx* c) { BlendS& b = g_blend[c->r[0]]; TargetBlend& t = b.t[b.cur];
    t.srcRGB = c->r[1]; t.dstRGB = c->r[2]; t.srcA = c->r[3]; t.dstA = ARG(c, 0); }
static void blend_equation(Ctx* c) { BlendS& b = g_blend[c->r[0]]; b.t[b.cur].eqRGB = c->r[1]; b.t[b.cur].eqA = c->r[2]; }
static void color_defaults(Ctx* c) { g_color[c->r[0]] = ColorS(); }
static void color_blend_enable(Ctx* c) { g_color[c->r[0]].en[c->r[1] & 7] = c->r[2] != 0; }
static void mask_set(Ctx* c) { g_mask[c->r[0]].m[c->r[1] & 7] = (c->r[2] ? 1 : 0) | (c->r[3] ? 2 : 0) | (ARG(c, 0) ? 4 : 0) | (ARG(c, 1) ? 8 : 0); }
static void depth_defaults(Ctx* c) { g_depth[c->r[0]] = GpuDepth(); }
static void depth_test(Ctx* c) { g_depth[c->r[0]].test = c->r[1] != 0; }
static void depth_write(Ctx* c) { g_depth[c->r[0]].write = c->r[1] != 0; }
static void depth_func(Ctx* c) { g_depth[c->r[0]].func = c->r[1]; }
static void sten_enable(Ctx* c) {
    g_depth[c->r[0]].sten = c->r[1] != 0;
    static int n = 0; if (c->r[1] && n++ < 6) host_log("gpu: stencil test enabled on depth state %08x", c->r[0]);
}
static void sten_func(Ctx* c) {
    uint32_t f = c->r[2]; if (f < 1 || f > 8) f = 8;
    for (int i = 0; i < 2; i++) if (c->r[1] >> i & 1) g_depth[c->r[0]].sfunc[i] = (uint8_t)f;
    static int n = 0; if (f != 8 && n++ < 8) host_log("gpu: stencil function %u on face %u", f, c->r[1]);
}
static void sten_op(Ctx* c) {
    uint32_t zp = recomp_readable(c->r[13], 4) ? RD32(c->r[13]) : 1;
    auto ok = [](uint32_t v) { return (uint8_t)((v >= 1 && v <= 8) ? v : 1); };
    for (int i = 0; i < 2; i++) if (c->r[1] >> i & 1) { GpuDepth& d = g_depth[c->r[0]]; d.sfail[i] = ok(c->r[2]); d.szfail[i] = ok(c->r[3]); d.spass[i] = ok(zp); }
    static int n = 0; if ((c->r[2] != 1 || c->r[3] != 1 || zp != 1) && n++ < 8) host_log("gpu: stencil ops fail %u depth-fail %u pass %u on face %u", c->r[2], c->r[3], zp, c->r[1]);
}
static void cb_sten(Ctx* c, uint32_t kind) { GpuCmd& g = rec(c, G_STENCIL); g.u[0] = c->r[1]; g.u[1] = kind; g.u[2] = c->r[2]; }
static void cb_sten_ref(Ctx* c) { cb_sten(c, 0); }
static void cb_sten_vmask(Ctx* c) { cb_sten(c, 1); }
static void cb_sten_wmask(Ctx* c) { cb_sten(c, 2); }
static void poly_offset_enables(Ctx* c) {
    g_raster[c->r[0]].offEn = (c->r[1] & 4) != 0;
    static int n = 0; if (c->r[1] && n++ < 6) host_log("gpu: polygon offset enables %u", c->r[1]);
}
static void cb_poly_offset(Ctx* c) {
    GpuCmd& g = rec(c, G_POLYOFF);
    for (int i = 0; i < 3; i++) memcpy(&g.f[i], &c->v.s[i], 4);
    for (int i = 0; i < 3; i++) if (!(g.f[i] > -1e6f && g.f[i] < 1e6f)) g.f[i] = 0.f;
    static int n = 0; if ((g.f[0] != 0.f || g.f[1] != 0.f) && n++ < 6) host_log("gpu: polygon offset factor %.3f units %.3f clamp %.3f", g.f[0], g.f[1], g.f[2]);
}
static void poly_defaults(Ctx* c) { g_raster[c->r[0]] = GpuRaster(); }
static void poly_cull(Ctx* c) { g_raster[c->r[0]].cull = c->r[1]; }
static void poly_front(Ctx* c) { g_raster[c->r[0]].front = c->r[1]; }
static void poly_mode(Ctx* c) { g_raster[c->r[0]].mode = c->r[1]; }

// vertex attribute (4 bytes) and stream (8 bytes) states live in the game's own memory, because the game binds arrays of them
static void attr_defaults(Ctx* c) { WR32(c->r[0], 0); }
static void attr_format(Ctx* c) { uint32_t w = RD32(c->r[0]); WR32(c->r[0], (w & 0xff00u) | (c->r[1] & 0xffu) | ((c->r[2] & 0xffffu) << 16)); }
static void attr_stream(Ctx* c) { uint32_t w = RD32(c->r[0]); WR32(c->r[0], (w & ~0xff00u) | ((c->r[1] & 0xffu) << 8)); }
static void stream_defaults(Ctx* c) { WR32(c->r[0], 0); WR32(c->r[0] + 4, 0); }
static void stream_stride(Ctx* c) { WR32(c->r[0], c->r[1]); }
static void stream_divisor(Ctx* c) { WR32(c->r[0] + 4, c->r[1]); }

// ---- recording ---------------------------------------------------------------------------------------
static void cb_begin(Ctx* c) { g_rec[c->r[0]].clear(); g_cur_blend.erase(c->r[0]); RET(c, 0); }
static void cb_end(Ctx* c) {
    uint32_t id = g_next_handle++;
    g_done[id] = std::move(g_rec[c->r[0]]); g_rec[c->r[0]].clear();
    while (g_done.size() > 4096) g_done.erase(g_done.begin());           // recordings the game never submitted
    c->r[0] = id; c->r[1] = 0;                                           // a 64-bit handle
}
static void cb_call_commands(Ctx* c) {
    CmdList& dst = g_rec[c->r[0]];
    for (uint32_t i = 0; i < c->r[1] && i < 256; i++) {
        auto it = g_done.find(RD32(c->r[2] + 8 * i));
        if (it != g_done.end()) dst.insert(dst.end(), it->second.begin(), it->second.end());
    }
    RET(c, 0);
}
static void bind_blend_common(Ctx* c) { GpuBlend& b = g_cur_blend[c->r[0]]; GpuCmd& g = rec(c, G_BLEND); g.blend = b; }
static void cb_bind_blend(Ctx* c) {
    const BlendS& s = g_blend[c->r[1]]; const TargetBlend& t = s.t[0];
    GpuBlend& b = g_cur_blend[c->r[0]];
    b.srcRGB = t.srcRGB; b.dstRGB = t.dstRGB; b.srcA = t.srcA; b.dstA = t.dstA; b.eqRGB = t.eqRGB; b.eqA = t.eqA;
    bind_blend_common(c);
}
static std::map<uint32_t, uint8_t> g_a2c;
static void ms_defaults(Ctx* c) { g_a2c[c->r[0]] = 0; }
static void ms_a2c(Ctx* c) {
    g_a2c[c->r[0]] = c->r[1] != 0;
    static int n = 0; if (c->r[1] && n++ < 6) host_log("gpu: alpha to coverage enabled on multisample state %08x", c->r[0]);
}
static void cb_bind_ms(Ctx* c) { g_cur_blend[c->r[0]].a2c = g_a2c[c->r[1]]; bind_blend_common(c); }
static void cb_bind_color(Ctx* c) { g_cur_blend[c->r[0]].enable = g_color[c->r[1]].en[0]; g_cur_blend[c->r[0]].alphaFunc = g_color[c->r[1]].alphaFunc; bind_blend_common(c); }
static void color_alpha_test(Ctx* c) {
    uint32_t f = c->r[1];
    { static std::map<uint32_t, uint32_t> seen; static uint32_t total = 0; total++; if (seen[f]++ == 0) host_log("gpu: alpha test call: raw function value %u (0x%x) on colour state %08x (call %u)", f, f, c->r[0], total); }   // patch 185
    if (f < 1 || f > 8) f = 8;
    g_color[c->r[0]].alphaFunc = (uint8_t)f;
    static int n = 0; if (f != 8 && n++ < 6) host_log("gpu: alpha test function %u set on colour state %08x", f, c->r[0]);
}
static void cb_alpha_ref(Ctx* c) {
    float ref; memcpy(&ref, &c->v.s[0], 4);
    if (!(ref >= 0.f && ref <= 1.f)) ref = 0.5f;
    g_cur_blend[c->r[0]].alphaRef = ref;
    { static std::map<uint32_t, uint32_t> seenr; uint32_t rb; memcpy(&rb, &ref, 4); static uint32_t total = 0; total++; if (seenr[rb]++ == 0) host_log("gpu: alpha reference %.3f (new value, call %u)", ref, total); }   // patch 185
    bind_blend_common(c);
}
static void cb_bind_mask(Ctx* c) { g_cur_blend[c->r[0]].mask = g_mask[c->r[1]].m[0]; bind_blend_common(c); }
static void cb_bind_depth(Ctx* c) { rec(c, G_DEPTH).depth = g_depth[c->r[1]]; }
static void cb_bind_polygon(Ctx* c) { rec(c, G_RASTER).raster = g_raster[c->r[1]]; }
static void cb_blend_color(Ctx* c) {
    GpuCmd& g = rec(c, G_BLEND_COLOR);
    if (c->r[1] && recomp_readable(c->r[1], 16)) for (int i = 0; i < 4; i++) { uint32_t v = RD32(c->r[1] + 4 * i); memcpy(&g.f[i], &v, 4); }
}
// clang 23.1.7 miscompiled this one: it returned with the caller's frame pointer (rbp) damaged, which crashed the game
__attribute__((optnone, noinline)) static void cb_bind_attribs(Ctx* c) {
    GpuCmd& g = rec(c, G_ATTRIBS); g.blob.assign(sizeof(GpuAttrib) * 16, 0);
    GpuAttrib* a = (GpuAttrib*)g.blob.data();
    for (uint32_t i = 0; i < c->r[1] && i < 16; i++) { uint32_t w = RD32(c->r[2] + 4 * i); a[i].fmt = w & 0xff; a[i].stream = (w >> 8) & 0xff; a[i].offset = w >> 16; }
}
// clang 23.1.7 miscompiled this one: it returned with the caller's frame pointer (rbp) damaged, which crashed the game
__attribute__((optnone, noinline)) static void cb_bind_streams(Ctx* c) {
    GpuCmd& g = rec(c, G_STREAMS); g.blob.assign(sizeof(GpuStream) * 16, 0);
    GpuStream* s = (GpuStream*)g.blob.data();
    for (uint32_t i = 0; i < c->r[1] && i < 16; i++) { s[i].stride = RD32(c->r[2] + 8 * i); s[i].divisor = RD32(c->r[2] + 8 * i + 4); }
}
static void cb_bind_program(Ctx* c) { GpuCmd& g = rec(c, G_PROGRAM); shader_program_stages(c->r[1], &g.u[0], &g.u[1]); }
static void cb_bind_sbo(Ctx* c) { GpuCmd& g = rec(c, G_SBO); g.u[0] = c->r[1]; g.u[1] = c->r[2]; g.u[2] = ARG(c, 0); g.u[3] = ARG(c, 2); }
static void cb_bind_ubo(Ctx* c) { GpuCmd& g = rec(c, G_UBO); g.u[0] = c->r[1]; g.u[1] = c->r[2]; g.u[2] = ARG(c, 0); g.u[3] = ARG(c, 2); }
static void cb_bind_vbo(Ctx* c) { GpuCmd& g = rec(c, G_VBUF); g.u[0] = c->r[1]; g.u[1] = c->r[2]; g.u[2] = ARG(c, 0); }
static void cb_update_ubo(Ctx* c) {
    uint32_t addr = c->r[2], off = ARG(c, 1), size = ARG(c, 2), data = ARG(c, 3);
    if (!size || size > 65536 || !data || !recomp_readable(data, size)) return;
    GpuCmd& g = rec(c, G_UBO_UPDATE); g.u[0] = addr; g.u[1] = off; g.blob.assign((uint8_t*)HP(data), (uint8_t*)HP(data) + size);   // copied now: the data is on the game's stack
}
static void cb_bind_texture(Ctx* c) {
    GpuCmd& g = rec(c, G_TEX); g.u[0] = c->r[1]; g.u[1] = c->r[2]; g.u[2] = ARG(c, 0); g.u[3] = nvn_pool_texture(g.u[2] & 0xfffff); g.u[4] = nvn_pool_swizzle(g.u[2] & 0xfffff);   // which texture (and swizzle) the slot holds right now: the game reuses slots later in the frame
    if (g.u[2]) { static int n; if (n++ < 12) host_log("gpu: BindTexture stage %u index %u handle %08x %08x", g.u[0], g.u[1], ARG(c, 0), ARG(c, 1)); }
}
static void device_texture_handle(Ctx* c) { c->r[0] = (c->r[2] << 20) | (c->r[1] & 0xfffff); c->r[1] = 0; }
static void fill_ref(GpuImageRef& r, uint32_t tex, bool depth) {
    uint32_t key = nvn_texture_key(tex); r.id = key ? key : tex; uint32_t w = 1280, h = 720, f = depth ? 53 : 37;
    if (!nvn_texture_info(r.id, &w, &h, &f)) {
        static int n; if (n++ < 6) host_log("gpu: render target %08x was not set up through nvnTextureInitialize (object starts %08x %08x %08x); assuming 1280x720", tex, recomp_readable(tex, 12) ? RD32(tex) : 0, recomp_readable(tex, 12) ? RD32(tex + 4) : 0, recomp_readable(tex, 12) ? RD32(tex + 8) : 0);
        w = 1280; h = 720; f = depth ? 53 : 37;
    }
    r.w = w; r.h = h; r.fmt = f;
    { uint32_t a, ww, hh, ff, lv = 1, tg, st, dp; if (!depth && nvn_texture_storage(r.id, &a, &ww, &hh, &ff, &lv, &tg, &st, &dp) && lv > 1) r.mips = lv; }
}
uint32_t nvn_view_level(uint32_t view);
static std::set<uint32_t> g_mip_parents;
bool nvn_is_mip_parent(uint32_t id) { return g_mip_parents.count(id) != 0; }
static void cb_set_render_targets(Ctx* c) {
    GpuCmd& g = rec(c, G_RT);
    uint32_t n = c->r[1] > 4 ? 4 : c->r[1]; g.u[0] = n;
    for (uint32_t i = 0; i < n; i++) {
        uint32_t t = RD32(c->r[2] + 4 * i); if (!t) continue;
        fill_ref(g.rt[i], t, false);
        uint32_t view = c->r[3] && recomp_readable(c->r[3] + 4 * i, 4) ? RD32(c->r[3] + 4 * i) : 0, lv = nvn_view_level(view);
        { static std::set<uint64_t> seen; uint64_t key = ((uint64_t)g.rt[i].id << 32) ^ (uint64_t)view ^ ((uint64_t)lv << 28); if ((lv > 0 || g.rt[i].w == 640) && seen.size() < 200 && seen.insert(key).second) host_log("gpu: render target %u of a set (new view): texture %08x %ux%u, made with %u levels, view %08x says base level %u", i, g.rt[i].id, g.rt[i].w, g.rt[i].h, g.rt[i].mips, view, lv); }
        { static int nrt; if ((g.rt[i].mips > 1 || lv > 0 || view) && nrt++ < 60) host_log("gpu: render target %u of a set: texture %08x, the game made it with %u levels, view %08x says level %u", i, g.rt[i].id, g.rt[i].mips, view, lv); }
        if (lv > 0 && lv < 14 && g.rt[i].mips > lv) {       // a draw into a smaller mip level of the texture (the game's blur pyramids): its own small picture, copied into the level afterwards
            GpuImageRef& r = g.rt[i]; g_mip_parents.insert(r.id); r.parent = r.id; r.id = r.id + (lv << 24); r.level = lv; r.mips = 1;
            r.w = r.w >> lv ? r.w >> lv : 1; r.h = r.h >> lv ? r.h >> lv : 1;
            static int nlv; if (nlv++ < 12) host_log("gpu: a draw into mip level %u of texture %08x (a %ux%u picture of its own, copied into the level)", lv, r.parent, r.w, r.h);
        }
    }
    uint32_t d = ARG(c, 0); if (d) fill_ref(g.rt[4], d, true);
}
static void cb_viewport(Ctx* c) { GpuCmd& g = rec(c, G_VIEWPORT); g.u[0] = c->r[1]; g.u[1] = c->r[2]; g.u[2] = c->r[3]; g.u[3] = ARG(c, 0); }
static void cb_scissor(Ctx* c) { GpuCmd& g = rec(c, G_SCISSOR); g.u[0] = c->r[1]; g.u[1] = c->r[2]; g.u[2] = c->r[3]; g.u[3] = ARG(c, 0); }
static void cb_clear_color(Ctx* c) {
    GpuCmd& g = rec(c, G_CLEAR_COLOR); g.u[0] = c->r[1]; g.u[1] = c->r[3];
    uint32_t p = c->r[2];
    if (p && recomp_readable(p, 16)) for (int i = 0; i < 4; i++) { uint32_t v = RD32(p + 4 * i); memcpy(&g.f[i], &v, 4); }
    if (c->r[1] == 0) display_set_clear(g.f[0], g.f[1], g.f[2]);
}
static void cb_clear_depth(Ctx* c) { GpuCmd& g = rec(c, G_CLEAR_DEPTH); g.f[0] = gets(c, 0); g.u[0] = c->r[1]; g.u[1] = c->r[2]; g.u[2] = c->r[3]; }
static void draw_elements(Ctx* c, uint32_t baseVertex, uint32_t baseInstance, uint32_t instances) {
    g_nvn_rec_draws++; GpuCmd& g = rec(c, G_DRAW_ELEMENTS);
    g.u[0] = c->r[1]; g.u[1] = c->r[2]; g.u[2] = c->r[3]; g.u[3] = ARG(c, 0); g.u[4] = baseVertex; g.u[5] = baseInstance; g.f[0] = (float)instances;
}
static void cb_draw_elements(Ctx* c) { draw_elements(c, 0, 0, 1); }
static void cb_draw_elements_bv(Ctx* c) { draw_elements(c, ARG(c, 2), 0, 1); }
static void cb_draw_elements_inst(Ctx* c) { draw_elements(c, ARG(c, 2), ARG(c, 3), ARG(c, 4)); }
static void draw_arrays(Ctx* c, uint32_t baseInstance, uint32_t instances) {
    g_nvn_rec_draws++; GpuCmd& g = rec(c, G_DRAW_ARRAYS); g.u[0] = c->r[1]; g.u[1] = c->r[2]; g.u[2] = c->r[3]; g.u[4] = baseInstance; g.f[0] = (float)instances;
}
static void cb_draw_arrays(Ctx* c) { draw_arrays(c, 0, 1); }
static void cb_draw_arrays_inst(Ctx* c) { draw_arrays(c, ARG(c, 0), ARG(c, 1)); }

// ---- running what was recorded ----------------------------------------------------------------------------
static bool shader_cb(uint32_t ctl, GpuShader* out) {
    const XlatedShader* s = shader_lookup(ctl);
    if (!s || !s->ok) return false;
    out->spv = s->spv.data(); out->words = (uint32_t)s->spv.size(); out->fragment = s->fragment;
    out->cbufs = s->cbufs; out->tex = s->tex; out->texArray = s->texArray; out->texDepth = s->texDepth; out->inputs = s->inputs; out->globalMem = s->globalMem; out->c1 = s->c1;
    memcpy(out->cbExtent, s->cbExtent, sizeof out->cbExtent);
    return true;
}
static void ensure_gpu() {
    static bool tried = false;
    if (tried) return;
    tried = true;
    if (!gfx_active()) { host_log("gpu: Vulkan is not running, the window will only show the clear colour"); return; }
    GpuMemory m = { g_mem, recomp_readable };
    if (!gpu_init(m, shader_cb)) host_log("gpu: could not start the draw backend");
}
static void queue_submit(Ctx* c) {
    ensure_gpu();
    // The game records its scene into many small command buffers and submits only the last one (it never calls them from it),
    // so every recording older than a submitted one is run first, in the order it was finished.
    static const bool only_submitted = getenv("NSMBUD_SUBMIT_ONLY") != nullptr;
    uint32_t maxId = 0; std::vector<uint32_t> ids;
    for (uint32_t i = 0; i < c->r[1] && i < 256; i++) { uint32_t id = RD32(c->r[2] + 8 * i); ids.push_back(id); if (g_done.count(id) && id > maxId) maxId = id; }
    if (!only_submitted && maxId) {
        while (!g_done.empty() && g_done.begin()->first <= maxId) {
            auto it = g_done.begin();
            bool listed = false; for (uint32_t id : ids) if (id == it->first) listed = true;
            if (!listed) g_nvn_extra++;
            g_nvn_submitted++; g_nvn_cmds += it->second.size();
            if (gpu_ready()) gpu_execute(it->second.data(), it->second.size());
            g_done.erase(it);
        }
        for (uint32_t id : ids) if (!g_done.count(id) && id > maxId) g_nvn_missing++;
    } else {
        for (uint32_t id : ids) {
            auto it = g_done.find(id);
            if (it == g_done.end()) { g_nvn_missing++; continue; }
            g_nvn_submitted++; g_nvn_cmds += it->second.size();
            if (gpu_ready()) gpu_execute(it->second.data(), it->second.size());
            g_done.erase(it);
        }
    }
    RET(c, 0);
}

typedef void (*Fn)(Ctx*);
Fn nvn_gpu_lookup(const std::string& n) {
    static const std::map<std::string, Fn> t = {
        {"nvnBlendStateSetDefaults", blend_defaults}, {"nvnBlendStateSetBlendTarget", blend_target}, {"nvnBlendStateSetBlendFunc", blend_func},
        {"nvnBlendStateSetBlendEquation", blend_equation}, {"nvnColorStateSetDefaults", color_defaults}, {"nvnColorStateSetBlendEnable", color_blend_enable}, {"nvnColorStateSetAlphaTest", color_alpha_test}, {"nvnMultisampleStateSetDefaults", ms_defaults}, {"nvnMultisampleStateSetAlphaToCoverageEnable", ms_a2c}, {"nvnCommandBufferBindMultisampleState", cb_bind_ms}, {"nvnCommandBufferSetAlphaRef", cb_alpha_ref},
        {"nvnChannelMaskStateSetChannelMask", mask_set},
        {"nvnDepthStencilStateSetDefaults", depth_defaults}, {"nvnDepthStencilStateSetDepthTestEnable", depth_test},
        {"nvnDepthStencilStateSetDepthWriteEnable", depth_write}, {"nvnDepthStencilStateSetDepthFunc", depth_func}, {"nvnDepthStencilStateSetStencilTestEnable", sten_enable}, {"nvnDepthStencilStateSetStencilFunc", sten_func}, {"nvnDepthStencilStateSetStencilOp", sten_op}, {"nvnCommandBufferSetStencilRef", cb_sten_ref}, {"nvnCommandBufferSetStencilValueMask", cb_sten_vmask}, {"nvnCommandBufferSetStencilMask", cb_sten_wmask}, {"nvnPolygonStateSetPolygonOffsetEnables", poly_offset_enables}, {"nvnCommandBufferSetPolygonOffsetClamp", cb_poly_offset},
        {"nvnPolygonStateSetDefaults", poly_defaults}, {"nvnPolygonStateSetCullFace", poly_cull}, {"nvnPolygonStateSetFrontFace", poly_front}, {"nvnPolygonStateSetPolygonMode", poly_mode},
        {"nvnVertexAttribStateSetDefaults", attr_defaults}, {"nvnVertexAttribStateSetFormat", attr_format}, {"nvnVertexAttribStateSetStreamIndex", attr_stream},
        {"nvnVertexStreamStateSetDefaults", stream_defaults}, {"nvnVertexStreamStateSetStride", stream_stride}, {"nvnVertexStreamStateSetDivisor", stream_divisor},
        {"nvnCommandBufferBeginRecording", cb_begin}, {"nvnCommandBufferEndRecording", cb_end}, {"nvnCommandBufferCallCommands", cb_call_commands},
        {"nvnCommandBufferBindBlendState", cb_bind_blend}, {"nvnCommandBufferBindColorState", cb_bind_color}, {"nvnCommandBufferBindChannelMaskState", cb_bind_mask},
        {"nvnCommandBufferBindDepthStencilState", cb_bind_depth}, {"nvnCommandBufferBindPolygonState", cb_bind_polygon}, {"nvnCommandBufferSetBlendColor", cb_blend_color},
        {"nvnCommandBufferBindVertexAttribState", cb_bind_attribs}, {"nvnCommandBufferBindVertexStreamState", cb_bind_streams}, {"nvnCommandBufferBindProgram", cb_bind_program},
        {"nvnCommandBufferBindUniformBuffer", cb_bind_ubo}, {"nvnCommandBufferBindStorageBuffer", cb_bind_sbo}, {"nvnCommandBufferBindVertexBuffer", cb_bind_vbo}, {"nvnCommandBufferUpdateUniformBuffer", cb_update_ubo},
        {"nvnCommandBufferBindTexture", cb_bind_texture}, {"nvnDeviceGetTextureHandle", device_texture_handle},
        {"nvnCommandBufferSetRenderTargets", cb_set_render_targets}, {"nvnCommandBufferSetViewport", cb_viewport}, {"nvnCommandBufferSetScissor", cb_scissor},
        {"nvnCommandBufferClearColor", cb_clear_color}, {"nvnCommandBufferClearDepthStencil", cb_clear_depth},
        {"nvnCommandBufferDrawElements", cb_draw_elements}, {"nvnCommandBufferDrawElementsBaseVertex", cb_draw_elements_bv}, {"nvnCommandBufferDrawElementsInstanced", cb_draw_elements_inst},
        {"nvnCommandBufferDrawArrays", cb_draw_arrays}, {"nvnCommandBufferDrawArraysInstanced", cb_draw_arrays_inst},
        {"nvnQueueSubmitCommands", queue_submit}, {"nvnTexturePoolRegisterTexture", pool_register_texture},
    };
    auto it = t.find(n);
    return it == t.end() ? nullptr : it->second;
}
