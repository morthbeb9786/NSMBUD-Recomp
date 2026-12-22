// The graphics API (NVN).  The game asks nvnBootstrapLoader for "nvnDeviceGetProcAddress", then asks that
// for every other nvn function by name and keeps the returned pointers.  Each name gets its own callable
// address here.  For now every function only logs its first call and returns a harmless value, so we
// can see what the game needs.  Real drawing comes later.
#include "host.h"
#include "display.h"
#include "gpu.h"
#include <set>

static bool ends_with(const std::string& s, const char* e) { size_t n = strlen(e); return s.size() >= n && s.compare(s.size() - n, n, e) == 0; }

static void nvn_generic(Ctx* c) {
    std::string n = g_last_import;
    static std::set<std::string> seen;
    if (seen.insert(n).second) host_log("[nvn] first call: %s(r0=%08x r1=%08x r2=%08x r3=%08x)", n.c_str(), c->r[0], c->r[1], c->r[2], c->r[3]);
    uint32_t r = 0;
    if (ends_with(n, "Initialize") || ends_with(n, "IsValid") || ends_with(n, "IsSupported")) r = 1;   // NVNboolean true
    // functions that return a success flag: the game checks it and takes an error path if it is false
    if (n == "nvnProgramSetShaders" || n == "nvnProgramSetSubroutineLinkage" || n == "nvnBufferBuilderSetStorageDone") r = 1;
    if (ends_with(n, "GetInteger") && c->r[2]) WR32(c->r[2], 0);
    c->r[0] = r;
}
// nvnDeviceGetInteger(device, NVNdeviceInfo what, int* out).  The game insists on API 53.105 or newer;
// the other values are the Switch's own limits so that size and alignment checks in the game pass.
static void nvn_device_get_integer(Ctx* c) {
    uint32_t what = c->r[1], out = c->r[2];
    int32_t v = 0;
    switch (what) {
        case 0: v = 53; break;            // API_MAJOR_VERSION
        case 1: v = 105; break;           // API_MINOR_VERSION
        case 2: v = 14; break;            // UNIFORM_BUFFER_BINDINGS_PER_STAGE
        case 3: v = 65536; break;         // MAX_UNIFORM_BUFFER_SIZE
        case 4: v = 256; break;           // UNIFORM_BUFFER_ALIGNMENT
        case 5: v = 8; break;             // COLOR_BUFFER_BINDINGS
        case 6: v = 16; break;            // VERTEX_BUFFER_BINDINGS
        case 7: v = 4; break;             // TRANSFORM_FEEDBACK_BUFFER_BINDINGS
        case 8: v = 4; break;             // TRANSFORM_FEEDBACK_BUFFER_ALIGNMENT
        case 9: v = 16; break;            // SHADER_STORAGE_BUFFER_BINDINGS_PER_STAGE
        case 10: v = 32; break;           // SHADER_STORAGE_BUFFER_ALIGNMENT
        case 11: v = 32; break;           // TEXTURE_BINDINGS_PER_STAGE
        case 12: v = 16; break;           // COUNTER_ALIGNMENT
        case 13: v = 256; break;          // TRANSFORM_FEEDBACK_CONTROL_ALIGNMENT (placeholder)
        case 14: v = 4; break;            // INDEX_ARRAY_ALIGNMENT
        case 15: v = 32; break;           // TEXTURE_DESCRIPTOR_SIZE
        case 16: v = 32; break;           // SAMPLER_DESCRIPTOR_SIZE
        case 17: v = 256; break;          // RESERVED_TEXTURE_DESCRIPTORS
        case 18: v = 256; break;          // RESERVED_SAMPLER_DESCRIPTORS
        case 19: v = 4; break;            // COMMAND_BUFFER_COMMAND_ALIGNMENT
        case 20: v = 8; break;            // COMMAND_BUFFER_CONTROL_ALIGNMENT
        case 24: v = 1; break;            // SHADER_SCRATCH_MEMORY_SCALE_FACTOR_RECOMMENDED
        case 25: v = 0x1000; break;       // SHADER_SCRATCH_MEMORY_ALIGNMENT
        case 26: v = 0x1000; break;       // SHADER_SCRATCH_MEMORY_GRANULARITY
        default: v = 0; break;
    }
    static bool seen[256];
    if (what < 256 && !seen[what]) { seen[what] = true; host_log("[nvn] DeviceGetInteger(%u) -> %d", what, v); }
    if (out) WR32(out, (uint32_t)v);
}

// ---- memory model --------------------------------------------------------------------------------
// The game keeps NVN objects in its own memory, but their insides are ours.  We keep what we need in
// host tables keyed by the object's guest address: which memory a pool covers, which pool and offset a
// buffer lives at.  That is enough to hand out real pointers for Map and GetAddress.
#include <map>
#include <deque>
#include <array>
struct PoolInfo { uint32_t mem = 0, size = 0; };
struct BufInfo  { uint32_t pool = 0, off = 0, size = 0; };
struct TexInfo  { uint32_t w = 1, h = 1, d = 1, fmt = 0x25, pool = 0, off = 0, levels = 1, target = 1, stride = 0, swz = 0; };   // swz: 0 = not set, else bit 31 plus 4 bits each for r, g, b, a (0 zero, 1 one, 2 r, 3 g, 4 b, 5 a)
static std::map<uint32_t, PoolInfo> g_pool_builders, g_pools;
static std::map<uint32_t, BufInfo>  g_buf_builders, g_bufs;
static std::map<uint32_t, TexInfo>  g_tex_builders;
static uint32_t buf_ptr(const BufInfo& b) { auto it = g_pools.find(b.pool); return it == g_pools.end() ? 0 : it->second.mem + b.off; }

static void nvn_pool_builder_set_storage(Ctx* c) { g_pool_builders[c->r[0]] = { c->r[1], c->r[2] }; if (trace_on()) host_log("[trace] PoolBuilderSetStorage mem=%08x size=%08x lr=%08x", c->r[1], c->r[2], c->r[14]); }
static void nvn_pool_init(Ctx* c) { g_pools[c->r[0]] = g_pool_builders[c->r[1]]; if (trace_on()) host_log("[trace] MemoryPoolInitialize pool=%08x mem=%08x size=%08x", c->r[0], g_pools[c->r[0]].mem, g_pools[c->r[0]].size); RET(c, 1); }
static void nvn_pool_map(Ctx* c) { if (trace_on()) host_log("[trace] MemoryPoolMap pool=%08x -> %08x", c->r[0], g_pools[c->r[0]].mem); RET(c, g_pools[c->r[0]].mem); }
static void nvn_pool_size(Ctx* c) { RET(c, g_pools[c->r[0]].size); }
static void nvn_buf_builder_set_storage(Ctx* c) { g_buf_builders[c->r[0]] = { c->r[1], c->r[2], c->r[3] }; }
static void nvn_buf_init(Ctx* c) { g_bufs[c->r[0]] = g_buf_builders[c->r[1]];
    if (trace_on()) { BufInfo& b = g_bufs[c->r[0]]; PoolInfo& p = g_pools[b.pool]; host_log("[trace] BufferInitialize buf=%08x pool=%08x(mem=%08x size=%08x) off=%08x size=%08x%s", c->r[0], b.pool, p.mem, p.size, b.off, b.size, (b.off + b.size > p.size) ? "   <-- beyond pool" : ""); }
    RET(c, 1); }
static void nvn_buf_map(Ctx* c) { if (trace_on()) host_log("[trace] BufferMap buf=%08x -> %08x", c->r[0], buf_ptr(g_bufs[c->r[0]])); RET(c, buf_ptr(g_bufs[c->r[0]])); }
static void nvn_buf_address(Ctx* c) { uint32_t a = buf_ptr(g_bufs[c->r[0]]); c->r[0] = a; c->r[1] = 0; }   // 64-bit result in r0:r1
// nvnMemoryPoolGetBufferAddress(pool): the 64-bit GPU address of the start of the pool.  Our "GPU addresses" are guest addresses.
static void nvn_pool_buffer_address(Ctx* c) { uint32_t a = g_pools[c->r[0]].mem; c->r[0] = a; c->r[1] = 0; }
static void nvn_buf_size(Ctx* c) { RET(c, g_bufs[c->r[0]].size); }
static void nvn_tex_set_format(Ctx* c) { g_tex_builders[c->r[0]].fmt = c->r[1]; }
static void nvn_tex_set_storage(Ctx* c) { TexInfo& t = g_tex_builders[c->r[0]]; t.pool = c->r[1]; t.off = c->r[2]; }   // nvnTextureBuilderSetStorage(builder, pool, offset)
static void nvn_tex_set_levels(Ctx* c) { g_tex_builders[c->r[0]].levels = c->r[1] ? c->r[1] : 1; }
static void nvn_tex_set_target(Ctx* c) { g_tex_builders[c->r[0]].target = c->r[1]; }
static void nvn_tex_set_stride(Ctx* c) { g_tex_builders[c->r[0]].stride = c->r[1]; }
static void nvn_tex_defaults(Ctx* c) { g_tex_builders[c->r[0]] = TexInfo(); }
static void nvn_tex_set_width(Ctx* c)  { g_tex_builders[c->r[0]].w = c->r[1] ? c->r[1] : 1; }
static void nvn_tex_set_height(Ctx* c) { g_tex_builders[c->r[0]].h = c->r[1] ? c->r[1] : 1; }
static void nvn_tex_set_depth(Ctx* c)  { g_tex_builders[c->r[0]].d = c->r[1] ? c->r[1] : 1; }
static void nvn_tex_set_size1d(Ctx* c) { TexInfo& t = g_tex_builders[c->r[0]]; t.w = c->r[1] ? c->r[1] : 1; t.h = 1; t.d = 1; }
static void nvn_tex_set_size2d(Ctx* c) { TexInfo& t = g_tex_builders[c->r[0]]; t.w = c->r[1] ? c->r[1] : 1; t.h = c->r[2] ? c->r[2] : 1; t.d = 1; }
static void nvn_tex_set_size3d(Ctx* c) { TexInfo& t = g_tex_builders[c->r[0]]; t.w = c->r[1] ? c->r[1] : 1; t.h = c->r[2] ? c->r[2] : 1; t.d = c->r[3] ? c->r[3] : 1; }
// The game asks how much memory a texture needs and then places it in a pool: size = pixels x bytes a pixel,
// plus a third more for the mip levels.  Too little makes the game write past its buffer, too much runs its pools dry.
// Bytes per pixel of an NVN texture format (the numbering of nvn.h).  Compressed formats are all 1 byte a pixel
// or less; for anything we do not know we answer 2, which is on the safe side.
static uint32_t fmt_bpp(uint32_t f) {
    if (f >= 1 && f <= 4) return 1;     // R8*
    if (f >= 5 && f <= 9) return 2;     // R16*
    if (f >= 10 && f <= 12) return 4;   // R32*
    if (f >= 13 && f <= 16) return 2;   // RG8*
    if (f >= 17 && f <= 21) return 4;   // RG16*
    if (f >= 22 && f <= 24) return 8;   // RG32*
    if (f >= 25 && f <= 28) return 3;   // RGB8*
    if (f >= 29 && f <= 33) return 6;   // RGB16*
    if (f >= 34 && f <= 36) return 12;  // RGB32*
    if (f >= 37 && f <= 40) return 4;   // RGBA8*
    if (f >= 41 && f <= 45) return 8;   // RGBA16*
    if (f >= 46 && f <= 48) return 16;  // RGBA32*
    if (f == 49) return 1;              // STENCIL8
    if (f == 50) return 2;              // DEPTH16
    if (f >= 51 && f <= 53) return 4;   // DEPTH24, DEPTH32F, DEPTH24_STENCIL8
    if (f == 54) return 8;              // DEPTH32F_STENCIL8
    if (f >= 55 && f <= 60) return 4;   // RGBX8_SRGB, RGBA8_SRGB, RGB10A2*, R11G11B10F ...
    return 2;
}
static uint32_t tex_bytes(const TexInfo& t) { uint64_t n = (uint64_t)t.w * t.h * t.d * fmt_bpp(t.fmt) * 4 / 3; uint32_t r = (uint32_t)((n + 0xfff) & ~0xfffull); return r < 0x1000 ? 0x1000 : r; }
static void nvn_tex_storage_size(Ctx* c) {
    TexInfo& t = g_tex_builders[c->r[0]];
    uint32_t r = tex_bytes(t);
    if (trace_on()) host_log("[trace] TextureBuilderGetStorageSize %ux%ux%u -> %08x", t.w, t.h, t.d, r);
    RET(c, r);
}
static void nvn_tex_storage_align(Ctx* c) { RET(c, 0x1000); }
static void nvn_ret0(Ctx* c) { RET(c, 0); }
// Presenting a frame: the real console waits for the display. Hold the game to 60 frames a second and count them.
#include <chrono>
uint64_t g_frames = 0;
uint32_t nvn_texture_key(uint32_t addr);
static std::map<uint32_t, std::vector<uint32_t>> g_win_builders, g_win_tex;   // builder/window -> the textures it presents
static void nvn_window_set_crop(Ctx* c) {            // nvnWindowSetCrop(window, x, y, w, h): the part of the picture that is shown
    int32_t x = (int32_t)c->r[1], y = (int32_t)c->r[2]; uint32_t w = c->r[3], h = RD32(c->r[13]);
    static int n; if (n++ < 8) host_log("gpu: window crop %d %d %u %u", x, y, w, h);
    gpu_set_crop(x, y, w, h);
}
static void nvn_present(Ctx* c) {
    using namespace std::chrono;
    static int64_t next = 0;
    int64_t now = duration_cast<nanoseconds>(steady_clock::now().time_since_epoch()).count();
    if (next == 0) next = now;
    next += 16666667;
    if (next > now) sched_sleep_ns(next - now); else if (now - next > 200000000) next = now;   // fell far behind: do not try to catch up
    { auto it = g_win_tex.find(c->r[1]); if (it != g_win_tex.end() && c->r[2] < it->second.size()) { uint32_t a = it->second[c->r[2]], k = nvn_texture_key(a); gpu_set_display(k ? k : a); } }
    g_frames++;
    display_present(g_frames);
    RET(c, 0);
}
// Windows (swap chains) and textures: remember the sizes the game gave, so the questions it asks later get the right answers.
static std::map<uint32_t, uint32_t> g_win_next;                                // window -> next index
static std::map<uint32_t, TexInfo> g_texs;
// The game copies its (opaque) texture objects around, so a texture is recognised by an id written into the object itself, not by its address.
static const uint32_t TEX_MAGIC = 0x58545653u;
static std::map<uint32_t, TexInfo> g_tex_by_id; static uint32_t g_next_tex_id = 1;
// The game makes several texture objects over the same piece of memory (transient render targets share their memory). They are one picture:
// every texture whose storage (pool, offset, size, format) matches an earlier one gets that earlier texture's id.
static std::map<uint32_t, uint32_t> g_canon;
static std::map<std::array<uint32_t, 9>, uint32_t> g_sig2id;
uint32_t nvn_texture_key(uint32_t addr) {
    if (addr < 0x10000u || !recomp_readable(addr, 8) || RD32(addr) != TEX_MAGIC) return 0;
    uint32_t id = RD32(addr + 4);
    auto c = g_canon.find(id); if (c != g_canon.end() && g_tex_by_id.count(c->second)) id = c->second;
    return g_tex_by_id.count(id) ? (0xE0000000u | id) : 0;
}
static inline uint32_t ARG(Ctx* c, int n) { return RD32(c->r[13] + 4 * n); }       // n-th word on the stack (arguments after r3)
// Texture channel swizzles: set on the builder (kept by the texture) or on a texture view given when the texture is put in the pool.
static std::map<uint32_t, uint32_t> g_view_swz;
static uint32_t pack_swz(uint32_t r, uint32_t g, uint32_t b, uint32_t a) { return 0x80000000u | (r & 15) | (g & 15) << 4 | (b & 15) << 8 | (a & 15) << 12; }
static void nvn_tex_set_swizzle(Ctx* c) { g_tex_builders[c->r[0]].swz = pack_swz(c->r[1], c->r[2], c->r[3], ARG(c, 0)); }
static void nvn_view_set_swizzle(Ctx* c) { g_view_swz[c->r[0]] = pack_swz(c->r[1], c->r[2], c->r[3], ARG(c, 0)); static int n; if (n++ < 6) host_log("gpu: texture view %08x swizzle %u %u %u %u", c->r[0], c->r[1], c->r[2], c->r[3], ARG(c, 0)); }
static std::map<uint32_t, uint32_t> g_view_level;
static void nvn_view_set_levels(Ctx* c) { g_view_level[c->r[0]] = c->r[1]; { static int n; if (n++ < 60) host_log("gpu: texture view %08x set to levels: base %u, count %u", c->r[0], c->r[1], c->r[2]); } }      // nvnTextureViewSetLevels(view, baseLevel, numLevels)
uint32_t nvn_view_level(uint32_t view) { auto it = g_view_level.find(view); return view && it != g_view_level.end() ? it->second : 0; }
static void nvn_view_defaults(Ctx* c) { g_view_swz.erase(c->r[0]); g_view_level.erase(c->r[0]); }
uint32_t nvn_view_swizzle(uint32_t view) { auto it = g_view_swz.find(view); return view && it != g_view_swz.end() ? it->second : 0; }
uint32_t nvn_texture_object_swizzle(uint32_t addr) {       // the swizzle the texture was built with (0 when none was set)
    if (addr < 0x10000u || !recomp_readable(addr, 8) || RD32(addr) != TEX_MAGIC) return 0;
    auto it = g_tex_by_id.find(RD32(addr + 4)); return it == g_tex_by_id.end() ? 0 : it->second.swz;
}
static TexInfo& tex_obj(uint32_t addr) { uint32_t k = nvn_texture_key(addr); return k ? g_tex_by_id[k & 0x1fffffffu] : g_texs[addr]; }
static void nvn_win_set_textures(Ctx* c) {
    std::vector<uint32_t>& v = g_win_builders[c->r[0]]; v.clear();
    for (uint32_t i = 0; i < c->r[1] && i < 8; i++) v.push_back(RD32(c->r[2] + 4 * i));
}
static void nvn_win_init(Ctx* c) { g_win_tex[c->r[0]] = g_win_builders[c->r[1]]; RET(c, 1); }
static void nvn_window_acquire(Ctx* c) {           // nvnWindowAcquireTexture(window, sync, int* index) -> 0 = success
    uint32_t w = c->r[0], out = c->r[2], n = (uint32_t)g_win_tex[w].size(); if (!n) n = 1;
    uint32_t i = g_win_next[w]++ % n; if (out) WR32(out, i); RET(c, 0);
}
static void nvn_tex_init(Ctx* c) {
    uint32_t id = g_next_tex_id++; g_tex_by_id[id] = g_tex_builders[c->r[1]]; g_texs[c->r[0]] = g_tex_builders[c->r[1]];
    if (c->r[0] >= 0x10000u && recomp_readable(c->r[0], 8)) { WR32(c->r[0], TEX_MAGIC); WR32(c->r[0] + 4, id); }
    {   const TexInfo& ti = g_tex_by_id[id];
        if (ti.w == 640 && ti.h == 360) host_log("gpu: texture 640x360 id %u (key %08x): pool %08x offset %08x, format %u, levels %u, target %u", id, 0xE0000000u | id, ti.pool, ti.off, ti.fmt, ti.levels, ti.target);
        if (ti.w >= 640 && ti.h >= 360) { static int nl; if (nl++ < 60) host_log("gpu: big texture id %u (key %08x): pool %08x offset %08x, %ux%u format %u, levels %u, target %u, stride %u", id, 0xE0000000u | id, ti.pool, ti.off, ti.w, ti.h, ti.fmt, ti.levels, ti.target, ti.stride); }
        if (ti.pool) {
            std::array<uint32_t, 9> sg = {ti.pool, ti.off, ti.w, ti.h, 0, ti.fmt, 0, 0, 0};     // the same memory, size and format: the rest (levels, target, stride) is ignored on purpose
            auto it = g_sig2id.find(sg);
            if (it != g_sig2id.end() && g_tex_by_id.count(it->second)) { g_canon[id] = it->second; static int n; if (n++ < 12) host_log("gpu: texture id %u shares its memory with texture id %u (pool %08x, offset %08x, %ux%u, format %u): treated as one picture", id, it->second, ti.pool, ti.off, ti.w, ti.h, ti.fmt); }
            else g_sig2id[sg] = id;
        } }
    RET(c, 1);
}
static std::deque<uint32_t> g_retired;     // big textures whose object was finalized but whose id a copy of the object may still carry
static void tex_really_free(uint32_t own) {
    // Only the picture's memory goes. The small record (size, format, which memory it shares) stays for good: the game keeps copies of
    // texture objects that carry the id, and a copy used as a render target long after the original was finalized must still be recognised.
    if (!g_tex_by_id.count(own)) return;
    gpu_free_image(0xE0000000u | own);
}
static void nvn_tex_finalize(Ctx* c) {
    uint32_t own = (c->r[0] >= 0x10000u && recomp_readable(c->r[0], 8) && RD32(c->r[0]) == TEX_MAGIC) ? RD32(c->r[0] + 4) : 0;
    if (own && g_tex_by_id.count(own)) {
        // The game copies texture objects (a render target's object is copied to another address). The copy still carries the id, so the
        // picture behind the id must outlive the original object: big textures are kept for a while and only the oldest ones are released.
        const TexInfo& ti = g_tex_by_id[own];
        if (ti.w >= 640 && ti.h >= 360) {
            g_retired.push_back(own);
            static int nr; if (nr++ < 8) host_log("gpu: texture id %u (%ux%u) was finalized: kept alive in case a copy of its object is still used", own, ti.w, ti.h);
            while (g_retired.size() > 40) { tex_really_free(g_retired.front()); g_retired.pop_front(); }
        } else tex_really_free(own);
        WR32(c->r[0], 0); WR32(c->r[0] + 4, 0);
    }
    g_texs.erase(c->r[0]);
}
bool gpu_write_texels(uint32_t key, int32_t rx, int32_t ry, int32_t rz, int32_t rw, int32_t rh, int32_t rd, uint32_t dataAddr, int32_t rowStride, int32_t imgStride);
// nvnTextureWriteTexels(texture, view, region, data) and the Strided form (plus row and image strides on the stack). The region is six ints: x y z width height depth.
static void tex_write_texels(Ctx* c, int32_t rowStride, int32_t imgStride) {
    uint32_t reg = c->r[2]; int32_t r[6] = {0, 0, 0, 0, 0, 1};
    if (reg && recomp_readable(reg, 24)) for (int i = 0; i < 6; i++) r[i] = (int32_t)RD32(reg + 4 * i);
    uint32_t key = nvn_texture_key(c->r[0]);
    if (!gpu_write_texels(key, r[0], r[1], r[2], r[3], r[4], r[5], c->r[3], rowStride, imgStride)) { static int n; if (n++ < 10) host_log("gpu: nvnTextureWriteTexels on %08x (key %08x) could not be done (region %d %d %d size %dx%dx%d)", c->r[0], key, r[0], r[1], r[2], r[3], r[4], r[5]); }
}
static void nvn_tex_write_texels(Ctx* c) { tex_write_texels(c, 0, 0); }
static void nvn_tex_write_texels_strided(Ctx* c) { tex_write_texels(c, (int32_t)ARG(c, 0), (int32_t)ARG(c, 1)); }
static void nvn_tex_flush_texels(Ctx* c) { (void)c; }
static void nvn_tex_width(Ctx* c)  { RET(c, tex_obj(c->r[0]).w); }
static void nvn_tex_height(Ctx* c) { RET(c, tex_obj(c->r[0]).h); }
static void nvn_tex_depth(Ctx* c)  { RET(c, tex_obj(c->r[0]).d); }
static void nvn_tex_get_storage_size(Ctx* c) { RET(c, tex_bytes(tex_obj(c->r[0]))); }

bool nvn_texture_info(uint32_t tex, uint32_t* w, uint32_t* h, uint32_t* fmt) {      // tex: a key from nvn_texture_key, or an object address
    if ((tex & 0xE0000000u) == 0xE0000000u) { auto k = g_tex_by_id.find(tex & 0x1fffffffu); if (k == g_tex_by_id.end()) return false; *w = k->second.w; *h = k->second.h; *fmt = k->second.fmt; return true; }
    auto it = g_texs.find(tex); if (it == g_texs.end()) return false;
    *w = it->second.w; *h = it->second.h; *fmt = it->second.fmt; return true;
}
// Where a texture's pixels live in the game's memory (for the pictures that come from the game's files).
bool nvn_texture_storage(uint32_t key, uint32_t* addr, uint32_t* w, uint32_t* h, uint32_t* fmt, uint32_t* levels, uint32_t* target, uint32_t* stride, uint32_t* depth) {
    if ((key & 0xE0000000u) != 0xE0000000u) return false;
    auto k = g_tex_by_id.find(key & 0x1fffffffu); if (k == g_tex_by_id.end()) return false;
    const TexInfo& t = k->second; auto p = g_pools.find(t.pool); if (p == g_pools.end() || !p->second.mem) return false;
    *addr = p->second.mem + t.off; *w = t.w; *h = t.h; *fmt = t.fmt; *levels = t.levels; *target = t.target; *stride = t.stride; *depth = t.d; return true;
}
// ---- samplers: the filter and the wrap modes the game chose (a panel's edge pieces are stretched with 'clamp', a background is tiled with 'repeat')
struct SamState { uint8_t minF = 1, magF = 1, ws = 1, wt = 1, wr = 1; };
static std::map<uint32_t, SamState> g_sam_builders, g_sam_objs, g_sam_pool;      // by builder address, sampler address, pool slot
// The game sets a sampler up in a temporary object and then registers a different (copied) object, so the registration is matched by order:
// every sampler that is set up waits in this queue until the next registration of an object we do not know takes it.
static std::deque<std::pair<uint32_t, SamState>> g_sam_pending;
// patch 176: the order rule above slips when two threads set samplers up at the same time (a background then came out with its edge treated as black, in some runs and not in others).
// So every sampler we set up is also stamped with a number in the first eight bytes of the game's sampler object; the game copies the object whole before it registers it, so the stamp
// travels with the copy and says exactly which setup it came from.
static const uint32_t SAM_MAGIC = 0x504d4153u;
static std::vector<SamState> g_sam_serial;
static void nvn_sam_defaults(Ctx* c) { g_sam_builders[c->r[0]] = SamState(); c->r[0] = 0; }
static void nvn_sam_minmag(Ctx* c) { SamState& s = g_sam_builders[c->r[0]]; s.minF = (uint8_t)c->r[1]; s.magF = (uint8_t)c->r[2]; c->r[0] = 0; }
static void nvn_sam_wrap(Ctx* c) { SamState& s = g_sam_builders[c->r[0]]; s.ws = (uint8_t)c->r[1]; s.wt = (uint8_t)c->r[2]; s.wr = (uint8_t)c->r[3]; c->r[0] = 0; }
static void nvn_sam_init(Ctx* c) { auto it = g_sam_builders.find(c->r[1]); g_sam_objs[c->r[0]] = it == g_sam_builders.end() ? SamState() : it->second; { g_sam_pending.push_back({c->r[0], g_sam_objs[c->r[0]]}); if (g_sam_pending.size() > 4096) g_sam_pending.pop_front(); }
    if (c->r[0] >= 0x10000u && recomp_readable(c->r[0], 8)) { g_sam_serial.push_back(g_sam_objs[c->r[0]]); WR32(c->r[0], SAM_MAGIC); WR32(c->r[0] + 4, (uint32_t)g_sam_serial.size() - 1); }
    { static int n; if (n++ < 30) { const SamState& s = g_sam_objs[c->r[0]]; host_log("nvn: sampler %08x made from builder %08x (%s): min %u mag %u wrap %u %u %u", c->r[0], c->r[1], it == g_sam_builders.end() ? "unknown builder" : "known builder", s.minF, s.magF, s.ws, s.wt, s.wr); } } c->r[0] = 1; }
static void nvn_sam_register(Ctx* c) {
    auto it = g_sam_objs.find(c->r[2]); bool matched = it != g_sam_objs.end(), byOrder = false, stamped = false;
    SamState st;
    if (c->r[2] >= 0x10000u && recomp_readable(c->r[2], 8) && RD32(c->r[2]) == SAM_MAGIC && RD32(c->r[2] + 4) < g_sam_serial.size()) { st = g_sam_serial[RD32(c->r[2] + 4)]; stamped = true; matched = true; }
    else if (matched) { st = it->second; for (auto q = g_sam_pending.begin(); q != g_sam_pending.end(); ++q) if (q->first == c->r[2]) { g_sam_pending.erase(q); break; } }
    else if (!g_sam_pending.empty()) { st = g_sam_pending.front().second; g_sam_pending.pop_front(); byOrder = true; }
    g_sam_pool[c->r[1]] = st; { static int n; if (n++ < 40) { const SamState& s = g_sam_pool[c->r[1]]; host_log("nvn: sampler pool slot %u gets sampler %08x (%s): min %u mag %u wrap %u %u %u", c->r[1], c->r[2], stamped ? "known by its stamp" : matched ? "known sampler" : byOrder ? "matched by order" : "unknown sampler, default used", s.minF, s.magF, s.ws, s.wt, s.wr); } } c->r[0] = 0; }
static void nvn_sam_register_builder(Ctx* c) { auto it = g_sam_builders.find(c->r[2]); g_sam_pool[c->r[1]] = it == g_sam_builders.end() ? SamState() : it->second; { static int n; if (n++ < 40) { const SamState& s = g_sam_pool[c->r[1]]; host_log("nvn: sampler pool slot %u set from builder %08x: min %u mag %u wrap %u %u %u", c->r[1], c->r[2], s.minF, s.magF, s.ws, s.wt, s.wr); } } c->r[0] = 0; }
uint32_t nvn_pool_sampler(uint32_t id) { auto it = g_sam_pool.find(id); if (it == g_sam_pool.end()) return 0; const SamState& s = it->second; return 0x80000000u | (s.minF & 15) | (s.magF & 15) << 4 | (s.ws & 15) << 8 | (s.wt & 15) << 12 | (s.wr & 15) << 16; }
void (*nvn_gpu_lookup(const std::string& n))(Ctx*);
static uint32_t nvn_proc(const std::string& name);
static void nvn_getproc(Ctx* c) { std::string n = GS(c->r[1]); RET(c, nvn_proc(n)); }
static uint32_t nvn_proc(const std::string& name) {
    if (name == "nvnDeviceGetProcAddress") return loader_add_import(name, nvn_getproc);
    if (name == "nvnDeviceGetInteger") return loader_add_import(name, nvn_device_get_integer);
    if (auto g = nvn_gpu_lookup(name)) return loader_add_import(name, g);
    static const std::map<std::string, void (*)(Ctx*)> table = {
        {"nvnMemoryPoolBuilderSetStorage", nvn_pool_builder_set_storage}, {"nvnMemoryPoolInitialize", nvn_pool_init},
        {"nvnMemoryPoolMap", nvn_pool_map}, {"nvnMemoryPoolGetSize", nvn_pool_size}, {"nvnMemoryPoolGetBufferAddress", nvn_pool_buffer_address},
        {"nvnBufferBuilderSetStorage", nvn_buf_builder_set_storage}, {"nvnBufferInitialize", nvn_buf_init},
        {"nvnBufferMap", nvn_buf_map}, {"nvnBufferGetAddress", nvn_buf_address}, {"nvnBufferGetSize", nvn_buf_size},
        {"nvnWindowBuilderSetTextures", nvn_win_set_textures}, {"nvnWindowInitialize", nvn_win_init}, {"nvnWindowAcquireTexture", nvn_window_acquire}, {"nvnQueuePresentTexture", nvn_present}, {"nvnWindowSetCrop", nvn_window_set_crop},
        {"nvnTextureInitialize", nvn_tex_init}, {"nvnTextureFinalize", nvn_tex_finalize}, {"nvnTextureGetWidth", nvn_tex_width}, {"nvnTextureGetHeight", nvn_tex_height}, {"nvnTextureGetDepth", nvn_tex_depth}, {"nvnTextureGetStorageSize", nvn_tex_get_storage_size},
        {"nvnTextureBuilderSetStorage", nvn_tex_set_storage}, {"nvnTextureBuilderSetSwizzle", nvn_tex_set_swizzle}, {"nvnTextureViewSetSwizzle", nvn_view_set_swizzle}, {"nvnTextureViewSetDefaults", nvn_view_defaults}, {"nvnTextureViewSetLevels", nvn_view_set_levels}, {"nvnTextureBuilderSetLevels", nvn_tex_set_levels}, {"nvnTextureBuilderSetTarget", nvn_tex_set_target}, {"nvnTextureBuilderSetStride", nvn_tex_set_stride},
        {"nvnTextureBuilderSetDefaults", nvn_tex_defaults}, {"nvnTextureBuilderSetFormat", nvn_tex_set_format}, {"nvnTextureBuilderSetWidth", nvn_tex_set_width}, {"nvnTextureBuilderSetHeight", nvn_tex_set_height},
        {"nvnTextureBuilderSetDepth", nvn_tex_set_depth}, {"nvnTextureBuilderSetSize1D", nvn_tex_set_size1d},
        {"nvnTextureBuilderSetSize2D", nvn_tex_set_size2d}, {"nvnTextureBuilderSetSize3D", nvn_tex_set_size3d},
        {"nvnTextureWriteTexels", nvn_tex_write_texels}, {"nvnTextureWriteTexelsStrided", nvn_tex_write_texels_strided}, {"nvnTextureFlushTexels", nvn_tex_flush_texels},
        {"nvnTextureBuilderGetStorageSize", nvn_tex_storage_size}, {"nvnTextureBuilderGetStorageAlignment", nvn_tex_storage_align},
        {"nvnSamplerBuilderSetDefaults", nvn_sam_defaults}, {"nvnSamplerBuilderSetMinMagFilter", nvn_sam_minmag}, {"nvnSamplerBuilderSetWrapMode", nvn_sam_wrap},
        {"nvnSamplerInitialize", nvn_sam_init}, {"nvnSamplerPoolRegisterSampler", nvn_sam_register}, {"nvnSamplerPoolRegisterSamplerBuilder", nvn_sam_register_builder},
    };
    auto it = table.find(name); if (it != table.end()) return loader_add_import(name, it->second);
    return loader_add_import(name, nvn_generic);
}
IMPORT("nvnBootstrapLoader") { std::string n = GS(c->r[0]); RET(c, nvn_proc(n)); }
