// Replays the game's recorded graphics commands (gpu.h) into Vulkan.
#include "astc.h"
#include "gpu.h"
#include "vk_funcs.h"
#include "gfx_vk.h"
#include <map>
#include <set>
#include <unordered_map>
#include <string>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <ctime>
static volatile bool g_report_on = false;   // patch 275: set the first time F6 is pressed, so a player can make a report without any developer setting
static bool debug_pictures() { static const bool on = getenv("NSMBUD_DEBUG") != nullptr; return on || g_report_on; }   // developer-only picture output (texture dumps, bursts, probes): set NSMBUD_DEBUG to get it
#include <chrono>
#include <thread>
#include "host.h"
#include "upscale.h"
#include "btnicons.h"
void audio_screenshot_click();   // audio_out.cpp (patch 282: declared at file scope so it links)
double g_prof_fence_ms = 0, g_prof_acquire_ms = 0, g_prof_present_ms = 0;
void host_log(const char* fmt, ...);
void host_log_hi(const char* fmt, ...);

volatile int g_hiccup = 0;
volatile int g_glow_var = 1;      // patch 219: F4 cycles a test of the power-up glow: 0 as before, 1 the glow's alpha is its red channel, 2 the plain glow draw is left out, 3 the other glow draw is left out
uint32_t g_ph_used = 0, g_ph_ph = 0;      // patch 227: big-picture textures sampled this frame / how many were the game's 4x4 placeholder
uint32_t g_big_draws = 0; volatile int g_hold_off = 0;      // patch 224: draws into the big scene pictures this frame; a frame with none draws nothing new, so the last picture stays on screen (the transitions flashed black between pictures)
volatile int g_burst = 0; bool g_burst_req = false, g_cur_burst = false;      // patch 226: the ; key saves a small picture of what the window shows for each of the next 60 frames
volatile int g_strip = 0; uint32_t g_tc_used = 0, g_tc_null = 0, g_tc_ph = 0, g_tc_target[4] = {0, 0, 0, 0}; uint64_t g_strip_pass0 = 0;      // patch 223: the ` key logs one line per frame for 240 frames (what each frame drew and what it sampled), to find why the screen changes flash
volatile int g_shine_off = 1;      // patch 221: the ring-shaped glow sprite (shaders 90c85218 / 90b62700) is drawn inside the red coin ring; F1 puts it back
volatile int g_atlas_req = 0;
volatile int g_sweep_req = 0; volatile int g_sweep_step = 0; static bool g_sw_manual = false;      // patch 259: F2 = by-hand draw finder, Page Down / Page Up / End step through the groups      // patch 179: F3 starts or stops the draw finder
volatile int g_leaf_at = 1;   // patch 186: experiment - F2 switches an alpha cut-out (alpha >= 0.5) on the leaf shader
volatile int g_shot_req = 0;      // patch 174: F12 saves what is on the window as a full size picture
volatile int g_gpu_flip_face = 0, g_gpu_flip_y = 0, g_gpu_prefer_preview = 0, g_gpu_trace_req = 0, g_gpu_draw_limit = -1, g_gpu_wrap_alt = 7;
static uint32_t g_draw_idx = 0, g_draws_last_frame = 0;
// patch 276: data-change check. Every vertex and uniform block is copied out of the game's memory at the moment a draw is replayed.
// If the game is writing to that memory at the same time (or rewrites it before the frame is over) the copy is wrong in a way that
// depends on timing, so the glitch appears in different places on different PCs. This notes a fingerprint of the first 4 KB of each copy,
// checks the copy was not torn while it was made, and checks again at the end of the frame whether the memory changed.
struct ChkRec { uint32_t addr, bytes, draw, vs; uint64_t hash; uint8_t kind; };
static const bool g_chk_on = getenv("NSMBUD_CHECK") != nullptr;   // patch 277: the data-change check from patch 276 is off unless this is set (no torn copies were found)
static std::vector<ChkRec> g_chk; static uint64_t g_chk_copies = 0, g_chk_torn = 0, g_chk_changed_u = 0, g_chk_changed_v = 0, g_chk_bad_frames = 0; static uint32_t g_chk_lines = 0;
static uint64_t chk_hash(const uint8_t* p, uint32_t n) { uint64_t h = 1469598103934665603ull; uint32_t i = 0; for (; i + 8 <= n; i += 8) { uint64_t w; memcpy(&w, p + i, 8); h = (h ^ w) * 1099511628211ull; h ^= h >> 29; } for (; i < n; i++) h = (h ^ p[i]) * 1099511628211ull; return h; }
static bool g_thin_now = false;      // patch 320: the draw being traced reads a thin ramp picture (the water column): dump its streams and every buffer
static uint64_t g_trace_frame = 0; static bool g_trace_on = false; static uint32_t g_trace_n = 0, g_trace_dump = 0;
namespace {
const uint32_t UPLOAD_BYTES = 64u << 20;      // per frame: vertex, index and uniform data copied out of guest memory
const uint32_t MAX_SETS = 8192;
const uint32_t UBO_BINDINGS = 18, TEX_BINDINGS = 32;

struct Img {
    VkImage img = nullptr; VkImageView view = nullptr; VkDeviceMemory mem = nullptr;
    uint32_t w = 0, h = 0, nvnFmt = 0; VkFormat fmt = VK_FORMAT_UNDEFINED; bool depth = false;
    VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED; bool fresh = true, drawn = false, isFile = false, isArray = false; uint32_t layers = 1;
    VkImageView sampView = nullptr;                          // depth images: a view of the depth part alone, for when a shader reads the depth
    uint32_t mips = 1; VkImageView sview = nullptr;           // patch 149: a render target with a mip chain (the game's blur pyramids): sview shows every level to the shaders, view is level 0 for drawing into
    std::vector<std::pair<uint32_t, VkImageView>> swzViews;   // extra views that read the channels swapped around (the game's swizzles)
    bool mipDirty = true;                                     // patch 306: a render-scale picture was drawn into since its smaller levels were last made
    uint32_t gw = 0, gh = 0, k = 1;                           // patch 305: the size the game asked for (gw x gh); the picture really is w x h = that times k (the Render scale)
    uint32_t tintU = 0;                                       // patch 355: a cluster letter mask whose colour is written into the pixel shader's own constants (0xRRGGBB), 0 = the game's colour
    uint32_t tint = 0;                                        // patch 303: a key picture whose white symbol is drawn in this 0xRRGGBB colour (blend constant), 0 = none
};
struct Slot {
    VkBuffer buf = nullptr; VkDeviceMemory mem = nullptr; uint8_t* map = nullptr; uint32_t used = 0;
    VkDescriptorPool dpool = nullptr; uint32_t sets = 0;
};
struct ShaderMod { VkShaderModule mod = nullptr; GpuShader sh; bool ok = false; };

struct Ubo { uint32_t addr = 0, size = 0; };
struct State {
    GpuImageRef rt[5]; uint32_t nrt = 0;
    int32_t vp[4] = {0, 0, 1, 1}, sc[4] = {0, 0, 1, 1};
    uint32_t vs = 0, fs = 0;
    Ubo ubo[2][UBO_BINDINGS]; Ubo sbo[2][16]; Ubo vbuf[16];
    GpuAttrib at[16]; GpuStream st[16];
    GpuBlend blend; GpuDepth depth; GpuRaster ras; float bc[4] = {0, 0, 0, 0};
    uint8_t stRef[2] = {0, 0}, stCmp[2] = {255, 255}, stWr[2] = {255, 255}; float pf = 0, pu = 0;
    uint32_t tex[2][TEX_BINDINGS] = {}, texObj[2][TEX_BINDINGS] = {}, texSwz[2][TEX_BINDINGS] = {};
    bool rendering = false; Img* colorImg[4] = {}; Img* depthImg = nullptr;
};

GpuMemory M; GpuShaderLookup g_lookup; bool g_ready = false;
const GfxCore* C;
Slot slots[GFX_FRAMES]; uint32_t cur = 0;
struct Dead { VkImage img; VkImageView view; VkDeviceMemory mem; uint64_t frame; std::vector<VkImageView> extra; };
struct Grab { bool sweep = false; bool shot = false; int32_t crop[4] = {0, 0, 0, 0}; bool pending = false; uint64_t frame = 0; uint32_t w[2] = {0, 0}, h[2] = {0, 0}; bool ok[2] = {false, false}; } g_grab;
// Patch 180: the draw finder now only looks at a short list of groups (the ones near the tree) and saves a picture with and without each.
static bool sw_wanted(uint32_t fs, uint32_t count) { (void)fs; return count > 6; }      // patch 188: every group of the map scene except the little menu quads
// Patch 179: the draw finder (F3). It hides the game's draws one group at a time, takes a picture of the window with and without each group, and logs which part of the screen changed.
struct SwKind { uint64_t key; uint32_t vs, fs, count, inst; };
int g_sw_state = 0;          // 0 off, 1 collecting the groups of one frame, 2 wants a plain picture, 3 waits for it, 4 wants a picture with the group hidden, 5 waits for it
bool g_sw_collect = false; uint64_t g_sw_hide = 0, g_sw_at = 0; size_t g_sw_idx = 0;
std::vector<SwKind> g_sw_kinds; std::set<uint64_t> g_sw_seen; std::vector<uint8_t> g_sw_base;
int32_t g_crop[4] = {0, 0, 0, 0}; void sweep_tick(); void sweep_result(); void screenshots_reset(); void zip_screenshots(); uint32_t g_variant = 0; uint32_t g_blit_src = 0; void grab_finish(); const bool g_diag_enabled = getenv("NSMBUD_DIAG") != nullptr; uint32_t g_diag_at = getenv("NSMBUD_DIAG_AT") ? (uint32_t)atoi(getenv("NSMBUD_DIAG_AT")) : 100; bool g_diag_on = false; uint32_t g_diag_n = 0; std::map<uint32_t, uint32_t> g_rt_draws; struct Img; void pc_capture(Img* im, uint32_t id, uint32_t drawsInPass); void f6_capture(Img* im, uint32_t id); void f6_finish(); uint64_t g_f6_frame = ~0ull; bool g_f6_pending = false; uint64_t g_f6_done = 0; void lp_capture(Img* im, uint32_t id); void lp_finish(); bool g_lp_on = false, g_lpPending = false; uint64_t g_lpFrame = 0; void pc_finish(); uint64_t g_pcFrame = 0; bool g_pcPending = false; uint32_t g_pass_draws = 0, g_pass_no = 0; void preview_update(Img* src, uint32_t id); std::map<uint32_t, uint32_t> g_frame_rt, g_diag_budget; uint32_t g_scene_id = 0, g_scene_best = 0; uint64_t g_preview_frame = 0; bool g_show_window_only = getenv("NSMBUD_SHOW_WINDOW") != nullptr; Img* g_preview = nullptr;
uint32_t g_preview_min_w = getenv("NSMBUD_PREVIEW_MIN") ? (uint32_t)atoi(getenv("NSMBUD_PREVIEW_MIN")) : 1280, g_preview_min_draws = getenv("NSMBUD_PREVIEW_DRAWS") ? (uint32_t)atoi(getenv("NSMBUD_PREVIEW_DRAWS")) : 20; std::set<uint64_t> g_chain_seen; uint32_t g_chain_n = 0;
std::vector<Dead> g_dead; uint64_t g_frame_no = 0; uint64_t g_freed = 0, g_alloc_fail = 0;
VkDescriptorSetLayout setLayout[4]; VkPipelineLayout pipeLayout;
VkSampler g_sampler; std::map<uint32_t, VkSampler> g_samplers;
// A sampler with the filter and wrap modes the game asked for. The wrap values are NVN's: 0 clamp, 1 repeat, 2 mirror clamp, 3 clamp to border, 4 mirrored repeat, 5 mirror clamp to border; 6 is taken as clamp to edge. 7 is what the game gives its tiling world textures (rock, grass, clouds), so it is read as repeat (F5 reading 3, the default since patch 134).
VkSampler get_sampler(uint32_t packed, bool compare = false, bool lit = false, bool mesh = false) {
    if (!(packed & 0x80000000u) && !compare) return g_sampler;
    if (!(packed & 0x80000000u)) packed = 0x80000000u | 0x7711;      // a shadow lookup through a sampler the game never registered: linear filter, clamp
    const int alt = g_gpu_wrap_alt; const uint32_t ckey = packed | ((uint32_t)alt << 24) | (compare ? 0x40000000u : 0) | (lit ? 0x20000000u : 0) | (mesh ? 0x10000000u : 0);
    auto it = g_samplers.find(ckey); if (it != g_samplers.end()) return it->second;
    uint32_t mn = packed & 15, mg = packed >> 4 & 15, w[3] = {packed >> 8 & 15, packed >> 12 & 15, packed >> 16 & 15};
    const bool allSeven = w[0] == 7 && w[1] == 7 && w[2] == 7 && mn == 5;      // patch 145: the tiling world textures use the all-default sampler with full trilinear filtering (min filter 5); the menu pieces use the same wrap words with min filter 3 and must not repeat
    const bool menuLit = false;      // patch 163: undone - the castle cutscene reads its light maps through this same sampler and needs them tiled (patch 159 took the carpet and stained glass out)
          // patch 159: the character menus read their 48x48 light maps through this sampler; repeating it wrapped the far edge of the map onto the near edge and took the eyes out, so it clamps like the other menu pieces (the level light maps use other sampler words and keep repeating)
    const bool minOne = mesh;      // patch 164: a 3D model's own textures (characters, the castle in the cutscene) are drawn from meshes and need wrap 7 to tile; flat menu pieces are quads and clamp      // patch 162: the characters' eye sheet is drawn with plain repeat in the title scene and with this sampler (7, 7, min filter 1) in the menus, so this sampler tiles; the baked acorn textures use the min-filter-3 version and must clamp
    auto wrap = [alt, allSeven, lit, menuLit, minOne](uint32_t v) { if (alt == 7 && v == 7) return (allSeven || minOne || (lit && !menuLit)) ? VK_SAMPLER_ADDRESS_MODE_REPEAT : VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE; if (alt == 1 && (v == 6 || v == 5)) return VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT; if (alt == 2 && (v == 6 || v == 5)) return VK_SAMPLER_ADDRESS_MODE_REPEAT; if (alt == 3 && v == 7) return VK_SAMPLER_ADDRESS_MODE_REPEAT; if (alt == 4 && v == 7) return VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT; if (alt == 5 && v == 7) return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER; if (alt == 6 && v == 7) return VK_SAMPLER_ADDRESS_MODE_MIRROR_CLAMP_TO_EDGE; switch (v) { case 1: return VK_SAMPLER_ADDRESS_MODE_REPEAT; case 2: return VK_SAMPLER_ADDRESS_MODE_MIRROR_CLAMP_TO_EDGE; case 3: case 5: return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER; case 4: return VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT; case 6: return VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT; } return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE; };      // patch 172: wrap 6 mirrors past the far edge instead of clamping there (the icon shadows and glows are drawn over 0 to 2 and showed a hard edge on the far sides); the same as the old rule between -1 and 1      // patch 157: the glow sprites hold one quarter of the glow and are drawn with wrap 6 across a range of -1 to 1: it mirrors, then clamps
    VkSamplerCreateInfo sci = {VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    sci.minFilter = (mn == 0 || mn == 2 || mn == 4) ? VK_FILTER_NEAREST : VK_FILTER_LINEAR; sci.magFilter = mg == 0 ? VK_FILTER_NEAREST : VK_FILTER_LINEAR;
    sci.mipmapMode = (mn == 2 || mn == 3) ? VK_SAMPLER_MIPMAP_MODE_NEAREST : VK_SAMPLER_MIPMAP_MODE_LINEAR; sci.maxLod = 16.0f;
    sci.addressModeU = wrap(w[0]); sci.addressModeV = wrap(w[1]); sci.addressModeW = wrap(w[2]); sci.borderColor = VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK;
    if (compare) { sci.compareEnable = VK_TRUE; sci.compareOp = VK_COMPARE_OP_LESS_OR_EQUAL; }      // patch 140: a shadow map: 1 where the compared value is not behind the stored depth
    VkSampler s = g_sampler; if (vkCreateSampler(C->dev, &sci, nullptr, &s) != VK_SUCCESS) s = g_sampler;
    static int n; if (n++ < 40) host_log("gpu: sampler %08x: min filter %u, mag filter %u, wrap %u %u %u", packed, mn, mg, w[0], w[1], w[2]);
    return g_samplers[ckey] = s;
}
VkBuffer zeroBuf; VkDeviceMemory zeroMem;
std::map<std::pair<uint32_t, uint32_t>, uint64_t> g_sbo_cache;      // (guest address, size) -> device address of the copy made this frame
uint64_t g_sbo_copied = 0, g_sbo_draws = 0;
Img dummyImg; VkImageView dummyView2D, dummyViewArr; bool dummyReady = false;
std::map<uint32_t, Img> g_imgs;
std::map<uint32_t, ShaderMod> g_shaders;
std::map<std::string, VkPipeline> g_pipes;      // patch 182: an ordered map (the compiler kept crashing inside the hash map template)
State S;
uint32_t g_display = 0;
bool g_trace = getenv("NSMBUD_GPU_TRACE") != nullptr;
uint32_t g_draws = 0, g_skipped = 0; uint64_t g_skip_why[12] = {}, g_tex_q = 0, g_tex_pool = 0, g_tex_img = 0, g_tex_zero = 0;
#define SKIP(n) do { g_skipped++; g_skip_why[n]++; return; } while (0)
uint32_t glow_swz(uint32_t stage, uint32_t sw) { if (g_glow_var == 1 && stage == 1 && S.fs == 0x90b0f800u && (sw >> 12 & 15) == 1) sw = (sw & 0x0fffu) | (2u << 12); return sw; }
double g_prof_pipe_ms = 0, g_prof_shader_ms = 0, g_prof_desc_ms = 0, g_prof_draw_ms = 0;
uint32_t g_prof_pipes = 0, g_prof_shaders = 0; uint64_t g_prof_rt_samples = 0;
std::chrono::steady_clock::time_point g_prof_t0 = std::chrono::steady_clock::now(), g_prof_start = g_prof_t0;
double prof_since(std::chrono::steady_clock::time_point t) { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count(); }
double g_stat_ms = 0; uint64_t g_stat_bytes = 0, g_stat_draws = 0, g_stat_skipped = 0; uint32_t g_stat_frames = 0;

uint32_t find_mem(uint32_t bits, VkMemoryPropertyFlags want) {
    for (uint32_t i = 0; i < C->mem.memoryTypeCount; i++)
        if ((bits >> i & 1) && (C->mem.memoryTypes[i].propertyFlags & want) == want) return i;
    return ~0u;
}
bool make_buffer(VkDeviceSize size, VkBufferUsageFlags usage, bool host, VkBuffer* b, VkDeviceMemory* m, void** map) {
    VkBufferCreateInfo bi = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bi.size = size; bi.usage = usage; bi.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (vkCreateBuffer(C->dev, &bi, nullptr, b) != VK_SUCCESS) { host_log("gpu: vkCreateBuffer(%llu bytes) failed", (unsigned long long)size); return false; }
    VkMemoryRequirements rq; vkGetBufferMemoryRequirements(C->dev, *b, &rq);
    // try the fast kind of memory first (visible to the CPU and on the card); its window is often only 256 MB, so fall back to ordinary CPU memory
    const VkMemoryPropertyFlags HV = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    // patch 251: the per-frame upload buffers are written by the CPU a few MB at a time. Writing into the card's own memory (write-combined, across PCIe) ran at
    // only about 0.8 GB/s on a gaming laptop and made the world map drop to 30-40 fps. Ordinary cached system memory takes those writes several times faster,
    // and the card reads the data over PCIe while it draws. Set NSMBUD_UPLOAD_VRAM=1 to get the old behaviour back.
    const bool sysUp = host && size == UPLOAD_BYTES && !getenv("NSMBUD_UPLOAD_VRAM");
    VkMemoryPropertyFlags tries[4] = { host ? (HV | VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) : VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, host ? HV : (VkMemoryPropertyFlags)0, 0, 0 };
    if (sysUp) { tries[0] = HV | VK_MEMORY_PROPERTY_HOST_CACHED_BIT; tries[1] = HV; tries[2] = HV | VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT; }
    for (int k = 0; k < 3; k++) {
        if (!tries[k]) continue;
        for (uint32_t t = 0; t < C->mem.memoryTypeCount; t++) {
            if (!((rq.memoryTypeBits >> t) & 1) || (C->mem.memoryTypes[t].propertyFlags & tries[k]) != tries[k]) continue;
            if (sysUp && k < 2 && (C->mem.memoryTypes[t].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)) continue;     // wanted: system memory, not the card's
            VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO}; ai.allocationSize = rq.size; ai.memoryTypeIndex = t;
            VkMemoryAllocateFlagsInfo fi = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO}; fi.flags = VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT;
            if (usage & VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT) ai.pNext = &fi;
            if (vkAllocateMemory(C->dev, &ai, nullptr, m) != VK_SUCCESS) continue;
            vkBindBufferMemory(C->dev, *b, *m, 0);
            if (map && vkMapMemory(C->dev, *m, 0, VK_WHOLE_SIZE, 0, map) != VK_SUCCESS) { vkFreeMemory(C->dev, *m, nullptr); continue; }
            if (host && size >= (1u << 20)) host_log("gpu: a %llu MB CPU-visible buffer lives in memory type %u (%s, heap of %llu MB)", (unsigned long long)(size >> 20), t,
                (C->mem.memoryTypes[t].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) ? "on the card" : "system memory", (unsigned long long)(C->mem.memoryHeaps[C->mem.memoryTypes[t].heapIndex].size >> 20));
            return true;
        }
    }
    host_log("gpu: no memory type could hold a %llu byte buffer", (unsigned long long)size);
    return false;
}

// ---- format tables (NVN numbering) ---------------------------------------------------------
VkFormat vertex_format(uint32_t f) {
    switch (f) {
        case 1: return VK_FORMAT_R8_UNORM; case 2: return VK_FORMAT_R8_SNORM; case 3: return VK_FORMAT_R8_UINT; case 4: return VK_FORMAT_R8_SINT;
        case 5: return VK_FORMAT_R16_SFLOAT; case 6: return VK_FORMAT_R16_UNORM; case 7: return VK_FORMAT_R16_SNORM; case 8: return VK_FORMAT_R16_UINT; case 9: return VK_FORMAT_R16_SINT;
        case 10: return VK_FORMAT_R32_SFLOAT; case 11: return VK_FORMAT_R32_UINT; case 12: return VK_FORMAT_R32_SINT;
        case 13: return VK_FORMAT_R8G8_UNORM; case 14: return VK_FORMAT_R8G8_SNORM; case 15: return VK_FORMAT_R8G8_UINT; case 16: return VK_FORMAT_R8G8_SINT;
        case 17: return VK_FORMAT_R16G16_SFLOAT; case 18: return VK_FORMAT_R16G16_UNORM; case 19: return VK_FORMAT_R16G16_SNORM; case 20: return VK_FORMAT_R16G16_UINT; case 21: return VK_FORMAT_R16G16_SINT;
        case 22: return VK_FORMAT_R32G32_SFLOAT; case 23: return VK_FORMAT_R32G32_UINT; case 24: return VK_FORMAT_R32G32_SINT;
        case 25: return VK_FORMAT_R8G8B8_UNORM; case 26: return VK_FORMAT_R8G8B8_SNORM; case 27: return VK_FORMAT_R8G8B8_UINT; case 28: return VK_FORMAT_R8G8B8_SINT;
        case 29: return VK_FORMAT_R16G16B16_SFLOAT; case 30: return VK_FORMAT_R16G16B16_UNORM; case 31: return VK_FORMAT_R16G16B16_SNORM; case 32: return VK_FORMAT_R16G16B16_UINT; case 33: return VK_FORMAT_R16G16B16_SINT;
        case 34: return VK_FORMAT_R32G32B32_SFLOAT; case 35: return VK_FORMAT_R32G32B32_UINT; case 36: return VK_FORMAT_R32G32B32_SINT;
        case 37: return VK_FORMAT_R8G8B8A8_UNORM; case 38: return VK_FORMAT_R8G8B8A8_SNORM; case 39: return VK_FORMAT_R8G8B8A8_UINT; case 40: return VK_FORMAT_R8G8B8A8_SINT;
        case 41: return VK_FORMAT_R16G16B16A16_SFLOAT; case 42: return VK_FORMAT_R16G16B16A16_UNORM; case 43: return VK_FORMAT_R16G16B16A16_SNORM; case 44: return VK_FORMAT_R16G16B16A16_UINT; case 45: return VK_FORMAT_R16G16B16A16_SINT;
        case 46: return VK_FORMAT_R32G32B32A32_SFLOAT; case 47: return VK_FORMAT_R32G32B32A32_UINT; case 48: return VK_FORMAT_R32G32B32A32_SINT;
        case 57: return VK_FORMAT_A2B10G10R10_UNORM_PACK32;
        // patch 144: the packed and integer-to-float vertex formats. Format 105 (RGB10A2 signed-normalised) is how the game stores the normals of its characters; it was read as 4 floats, so every normal was garbage and the lighting lookups landed on the wrong spots: the dark patches on the characters.
        case 61: return VK_FORMAT_A2B10G10R10_UNORM_PACK32; case 62: return VK_FORMAT_A2B10G10R10_UINT_PACK32;
        case 81: return VK_FORMAT_R8_USCALED; case 82: return VK_FORMAT_R8_SSCALED; case 83: return VK_FORMAT_R16_USCALED; case 84: return VK_FORMAT_R16_SSCALED;
        case 87: return VK_FORMAT_R8G8_USCALED; case 88: return VK_FORMAT_R8G8_SSCALED; case 89: return VK_FORMAT_R16G16_USCALED; case 90: return VK_FORMAT_R16G16_SSCALED;
        case 93: return VK_FORMAT_R8G8B8_USCALED; case 94: return VK_FORMAT_R8G8B8_SSCALED; case 95: return VK_FORMAT_R16G16B16_USCALED; case 96: return VK_FORMAT_R16G16B16_SSCALED;
        case 99: return VK_FORMAT_R8G8B8A8_USCALED; case 100: return VK_FORMAT_R8G8B8A8_SSCALED; case 101: return VK_FORMAT_R16G16B16A16_USCALED; case 102: return VK_FORMAT_R16G16B16A16_SSCALED;
        case 105: return VK_FORMAT_A2B10G10R10_SNORM_PACK32; case 106: return VK_FORMAT_A2B10G10R10_USCALED_PACK32; case 107: return VK_FORMAT_A2B10G10R10_SSCALED_PACK32;
    }
    static bool warned[256]; if (f < 256 && !warned[f]) { warned[f] = true; host_log("gpu: unknown vertex format %u, using 4 floats", f); }
    return VK_FORMAT_R32G32B32A32_SFLOAT;
}
bool is_depth_fmt(uint32_t f) { return f >= 49 && f <= 54; }
VkFormat target_format(uint32_t f) {
    switch (f) {
        case 1: return VK_FORMAT_R8_UNORM; case 5: return VK_FORMAT_R16_SFLOAT; case 10: return VK_FORMAT_R32_SFLOAT;
        case 13: return VK_FORMAT_R8G8_UNORM; case 17: return VK_FORMAT_R16G16_SFLOAT; case 22: return VK_FORMAT_R32G32_SFLOAT;
        case 37: return VK_FORMAT_R8G8B8A8_UNORM; case 41: return VK_FORMAT_R16G16B16A16_SFLOAT; case 46: return VK_FORMAT_R32G32B32A32_SFLOAT;
        case 55: case 56: return VK_FORMAT_R8G8B8A8_SRGB; case 57: return VK_FORMAT_A2B10G10R10_UNORM_PACK32;
        case 61: return VK_FORMAT_A2B10G10R10_UNORM_PACK32;      // RGB10A2
        case 63: return VK_FORMAT_B10G11R11_UFLOAT_PACK32;       // R11G11B10F: the game's HDR targets (all the 48x48 lighting pictures); before patch 135 these were squeezed into 8 bits
        case 64: return VK_FORMAT_E5B9G9R9_UFLOAT_PACK32;        // RGB9E5
        case 50: return VK_FORMAT_D16_UNORM; case 51: case 52: return VK_FORMAT_D32_SFLOAT;
        case 49: case 53: case 54: return VK_FORMAT_D32_SFLOAT_S8_UINT;
    }
    static bool warned[256]; if (f < 256 && !warned[f]) { warned[f] = true; host_log("gpu: unknown render target format %u, using RGBA8", f); }
    return VK_FORMAT_R8G8B8A8_UNORM;
}
VkPrimitiveTopology topology(uint32_t m) {
    switch (m) {
        case 0: return VK_PRIMITIVE_TOPOLOGY_POINT_LIST; case 1: return VK_PRIMITIVE_TOPOLOGY_LINE_LIST; case 3: return VK_PRIMITIVE_TOPOLOGY_LINE_STRIP;
        case 5: return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP; case 6: return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_FAN;
        default: return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;     // 4 and the quad modes (expanded to triangles)
    }
}
VkBlendFactor blend_factor(uint32_t f) {
    switch (f) {
        case 1: return VK_BLEND_FACTOR_ZERO; case 2: return VK_BLEND_FACTOR_ONE; case 3: return VK_BLEND_FACTOR_SRC_COLOR; case 4: return VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR;
        case 5: return VK_BLEND_FACTOR_SRC_ALPHA; case 6: return VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA; case 7: return VK_BLEND_FACTOR_DST_ALPHA; case 8: return VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA;
        case 9: return VK_BLEND_FACTOR_DST_COLOR; case 10: return VK_BLEND_FACTOR_ONE_MINUS_DST_COLOR; case 11: return VK_BLEND_FACTOR_SRC_ALPHA_SATURATE;
        case 16: return VK_BLEND_FACTOR_CONSTANT_COLOR; case 17: return VK_BLEND_FACTOR_ONE_MINUS_CONSTANT_COLOR; case 18: return VK_BLEND_FACTOR_CONSTANT_ALPHA; case 19: return VK_BLEND_FACTOR_ONE_MINUS_CONSTANT_ALPHA;
    }
    return VK_BLEND_FACTOR_ONE;
}
VkBlendOp blend_op(uint32_t e) {
    switch (e) { case 2: return VK_BLEND_OP_SUBTRACT; case 3: return VK_BLEND_OP_REVERSE_SUBTRACT; case 4: return VK_BLEND_OP_MIN; case 5: return VK_BLEND_OP_MAX; }
    return VK_BLEND_OP_ADD;
}
VkCompareOp compare_op(uint32_t f) {
    switch (f) { case 1: return VK_COMPARE_OP_NEVER; case 2: return VK_COMPARE_OP_LESS; case 3: return VK_COMPARE_OP_EQUAL; case 4: return VK_COMPARE_OP_LESS_OR_EQUAL;
                 case 5: return VK_COMPARE_OP_GREATER; case 6: return VK_COMPARE_OP_NOT_EQUAL; case 7: return VK_COMPARE_OP_GREATER_OR_EQUAL; case 8: return VK_COMPARE_OP_ALWAYS; }
    return VK_COMPARE_OP_LESS;
}

// ---- images ------------------------------------------------------------------------------------
void image_barrier(VkCommandBuffer cb, Img& im, VkImageLayout to, VkPipelineStageFlags2 dstStage, VkAccessFlags2 dstAccess) {
    if (im.layout == to && !(to == VK_IMAGE_LAYOUT_GENERAL)) return;
    VkImageMemoryBarrier2 b = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
    b.srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT; b.srcAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT;
    b.dstStageMask = dstStage; b.dstAccessMask = dstAccess;
    b.oldLayout = im.layout; b.newLayout = to; b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = im.img;
    b.subresourceRange = {im.depth ? (VkImageAspectFlags)(VK_IMAGE_ASPECT_DEPTH_BIT | (im.fmt == VK_FORMAT_D32_SFLOAT_S8_UINT ? VK_IMAGE_ASPECT_STENCIL_BIT : 0)) : (VkImageAspectFlags)VK_IMAGE_ASPECT_COLOR_BIT, 0, im.mips, 0, im.layers};
    VkDependencyInfo d = {VK_STRUCTURE_TYPE_DEPENDENCY_INFO}; d.imageMemoryBarrierCount = 1; d.pImageMemoryBarriers = &b;
    vkCmdPipelineBarrier2(gfx_frame_cb(), &d);
    im.layout = to;
}
// ---- patch 305: Render scale.  The game's full-size pictures (720p scene, 1080p output) are made k times bigger; viewports and scissors are multiplied by k when drawing into them,
// shaders are told the game's sizes (spec constants, see mxspv.cpp), and the finished picture is shown at its real size.  k is read once, when the first picture is made.
uint32_t g_rk = 0;
uint32_t render_k() {
    if (g_rk) return g_rk;
    const int wanted = 1; int k = wanted; const char* why = "";      // patch 419: render scale is switched off (above 1x the picture broke); the game always draws at its own size
    VkPhysicalDeviceProperties pr; vkGetPhysicalDeviceProperties(C->phys, &pr);
    uint64_t heap = 0; for (uint32_t i = 0; i < C->mem.memoryHeapCount; i++) if ((C->mem.memoryHeaps[i].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) && C->mem.memoryHeaps[i].size > heap) heap = C->mem.memoryHeaps[i].size;
    static const int steps[5] = {6, 4, 3, 2, 1};
    for (int s2 : steps) if (s2 <= k) {
        const uint64_t est = 215ull * 1024 * 1024 * (uint64_t)s2 * s2;         // the big pictures together with their smaller levels: about 215 MB at 1x
        if (s2 > 1 && (est > heap / 100 * 55 || 1920u * (uint32_t)s2 > pr.limits.maxImageDimension2D)) { why = " (the card's memory or image size limit)"; k = s2 - 1; continue; }
        k = s2; break;
    }
    { int top = 1; for (int s2 : steps) if (s2 <= k) { top = s2; break; } k = top; }
    g_rk = (uint32_t)std::max(1, k); upscale_note_render_active((int)g_rk, wanted);
    host_log("gpu: patch 305: render scale %dx chosen, %ux used%s (card memory %llu MB, largest image %u)", wanted, g_rk, why, (unsigned long long)(heap >> 20), pr.limits.maxImageDimension2D);
    return g_rk;
}
uint32_t mips_for_k(uint32_t k) { uint32_t n = 1; while ((1u << (n - 1)) < k) n++; return n; }      // patch 306: a render-scale picture keeps smaller levels down to about the game's own size (2x: 2 levels, 3x and 4x: 3, 6x: 4)
uint32_t scale_for(uint32_t w, uint32_t h) { return (w >= 1280 && h >= 720 && w <= 1920 && h <= 1080) ? render_k() : 1u; }
Img* get_image(const GpuImageRef& r) {
    if (!r.id) return nullptr;
    auto it = g_imgs.find(r.id);
    VkFormat fmt = target_format(r.fmt);
    if (it != g_imgs.end()) {
        Img& im = it->second;
        const uint32_t wantMips = (r.mips > 1 && !is_depth_fmt(r.fmt) && nvn_is_mip_parent(r.id)) ? r.mips : 1;      // only a texture the game draws smaller levels of gets a mip chain: the others would sample levels that nothing ever wrote (black)
        uint32_t expMips = wantMips > 1 ? std::min(wantMips, 1u + (uint32_t)std::log2((double)std::max(r.w, r.h))) : 1u;
        if (!is_depth_fmt(r.fmt) && scale_for(r.w, r.h) > 1) expMips = std::max(expMips, mips_for_k(scale_for(r.w, r.h)));      // patch 306
        if (im.gw == (r.w ? r.w : 1) && im.gh == (r.h ? r.h : 1) && im.k == scale_for(r.w, r.h) && im.fmt == fmt && im.mips == expMips) return &im;
        vkDeviceWaitIdle(C->dev);
        vkDestroyImageView(C->dev, im.view, nullptr); if (im.sview) vkDestroyImageView(C->dev, im.sview, nullptr); if (im.sampView) vkDestroyImageView(C->dev, im.sampView, nullptr); for (auto& sv : im.swzViews) vkDestroyImageView(C->dev, sv.second, nullptr); vkDestroyImage(C->dev, im.img, nullptr); vkFreeMemory(C->dev, im.mem, nullptr);
        { Img blank; it->second = blank; }      // not erased: the render pass may still hold a pointer to this entry
    }
    Img im; im.gw = r.w ? r.w : 1; im.gh = r.h ? r.h : 1; im.k = scale_for(r.w, r.h); im.w = im.gw * im.k; im.h = im.gh * im.k; im.nvnFmt = r.fmt; im.fmt = fmt; im.depth = is_depth_fmt(r.fmt);
    VkImageCreateInfo ci = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    im.mips = (!im.depth && r.mips > 1 && nvn_is_mip_parent(r.id)) ? r.mips : 1;
    if (!im.depth && im.k > 1) im.mips = std::max(im.mips, mips_for_k(im.k));      // patch 306
    { uint32_t mx = im.w > im.h ? im.w : im.h, full = 1; while (mx > 1) { mx >>= 1; full++; } if (im.mips > full) im.mips = full; }
    ci.imageType = VK_IMAGE_TYPE_2D; ci.format = fmt; ci.extent = {im.w, im.h, 1}; ci.mipLevels = im.mips; ci.arrayLayers = 1;
    ci.samples = VK_SAMPLE_COUNT_1_BIT; ci.tiling = VK_IMAGE_TILING_OPTIMAL; ci.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    ci.usage = im.depth ? (VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT)
                        : (VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT);
    if (vkCreateImage(C->dev, &ci, nullptr, &im.img) != VK_SUCCESS) { host_log("gpu: cannot create a %ux%u image (format %u)", im.w, im.h, r.fmt); return nullptr; }
    VkMemoryRequirements rq; vkGetImageMemoryRequirements(C->dev, im.img, &rq);
    VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO}; ai.allocationSize = rq.size; ai.memoryTypeIndex = find_mem(rq.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (ai.memoryTypeIndex == ~0u || vkAllocateMemory(C->dev, &ai, nullptr, &im.mem) != VK_SUCCESS) {
        g_alloc_fail++; static int n; if (n++ < 6) host_log("gpu: out of picture memory for a %ux%u image (%zu images alive, %llu freed so far)", im.w, im.h, g_imgs.size(), (unsigned long long)g_freed);
        vkDestroyImage(C->dev, im.img, nullptr); return nullptr;
    }
    vkBindImageMemory(C->dev, im.img, im.mem, 0);
    VkImageViewCreateInfo vi = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vi.image = im.img; vi.viewType = VK_IMAGE_VIEW_TYPE_2D; vi.format = fmt;
    vi.subresourceRange = {im.depth ? (VkImageAspectFlags)(VK_IMAGE_ASPECT_DEPTH_BIT | (fmt == VK_FORMAT_D32_SFLOAT_S8_UINT ? VK_IMAGE_ASPECT_STENCIL_BIT : 0)) : (VkImageAspectFlags)VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    if (vkCreateImageView(C->dev, &vi, nullptr, &im.view) != VK_SUCCESS) return nullptr;
    if (im.mips > 1) { VkImageViewCreateInfo sv = vi; sv.subresourceRange.levelCount = im.mips; if (vkCreateImageView(C->dev, &sv, nullptr, &im.sview) != VK_SUCCESS) im.sview = nullptr; }
    if (im.depth) { VkImageViewCreateInfo dv = vi; dv.subresourceRange.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT; if (vkCreateImageView(C->dev, &dv, nullptr, &im.sampView) != VK_SUCCESS) im.sampView = nullptr; }
    host_log("gpu: render target %08x  %ux%u%s  game format %u -> Vulkan format %d%s (the game made it with %u levels)", r.id, im.w, im.h, im.k > 1 ? " (render scale)" : "", r.fmt, (int)fmt, im.mips > 1 ? " (with mip levels)" : "", r.mips);
    return &(g_imgs[r.id] = im);
}

// ---- shaders and pipelines -----------------------------------------------------------------
ShaderMod* get_shader(uint32_t ctl) {
    auto it = g_shaders.find(ctl);
    if (it != g_shaders.end()) return it->second.ok ? &it->second : nullptr;
    ShaderMod& sm = g_shaders[ctl];
    if (!g_lookup(ctl, &sm.sh) || !sm.sh.spv) { host_log("gpu: shader %08x could not be translated", ctl); return nullptr; }
    VkShaderModuleCreateInfo ci = {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    ci.codeSize = sm.sh.words * 4; ci.pCode = sm.sh.spv;
    if (vkCreateShaderModule(C->dev, &ci, nullptr, &sm.mod) != VK_SUCCESS) { host_log("gpu: shader %08x rejected by the driver", ctl); return nullptr; }
    sm.ok = true;
    return &sm;
}

uint32_t g_pipeTexK[TEX_BINDINGS];      // patch 305: the scale of the picture bound at each texture number of the draw being made (1 = the game's own size)
uint32_t pass_k() { const Img* r = (S.nrt && S.colorImg[0]) ? S.colorImg[0] : S.depthImg; return r && r->k > 1 ? r->k : 1u; }
VkPipeline get_pipeline(ShaderMod* vs, ShaderMod* fs, uint32_t mode, uint32_t vsCtl, uint32_t fsCtl) {
    // the key holds every piece of state that ends up inside the pipeline
    std::string key;
    auto add = [&](const void* p, size_t n) { key.append((const char*)p, n); };
    { int la = g_leaf_at; add(&la, 4); }
    add(&vsCtl, 4); add(&fsCtl, 4); add(&mode, 4); { int ff = g_gpu_flip_face; add(&ff, 4); add(&g_variant, 4); }
    for (uint32_t i = 0; i < S.nrt; i++) { add(&S.colorImg[i]->fmt, 4); }
    VkFormat dfmt = S.depthImg ? S.depthImg->fmt : VK_FORMAT_UNDEFINED; add(&dfmt, 4); add(&S.nrt, 4);
    { uint32_t pk = pass_k(); add(&pk, 4); add(g_pipeTexK, sizeof g_pipeTexK); }
    add(S.stCmp, 2); add(S.stWr, 2); add(S.at, sizeof S.at); add(S.st, sizeof S.st); add(&S.blend, sizeof S.blend); add(&S.depth, sizeof S.depth); add(&S.ras, sizeof S.ras);
    auto it = g_pipes.find(key);
    if (it != g_pipes.end()) return it->second;

    // vertex input
    VkVertexInputBindingDescription binds[17]; uint32_t nb = 0;
    VkVertexInputAttributeDescription attrs[17]; uint32_t na = 0;
    bool used[16] = {};
    for (uint32_t k = 0; k < 16; k++) if (S.at[k].fmt) used[S.at[k].stream & 15] = true;
    for (uint32_t b = 0; b < 16; b++) if (used[b]) {
        binds[nb++] = {b, S.st[b].stride, S.st[b].divisor ? VK_VERTEX_INPUT_RATE_INSTANCE : VK_VERTEX_INPUT_RATE_VERTEX};
    }
    bool needDummy = false;
    for (uint32_t k = 0; k < 16; k++) {
        // patch 274: lava bubble vertex shader bacd14a0 reads its two colours from slots 8 and 9,
        // but the game keeps them in slots 6 and 7 (slots 8/9 hold unrelated data), so feed it those instead.
        const auto& sa = (S.vs == 0xbacd14a0u && (k == 8 || k == 9) && S.at[k - 2].fmt) ? S.at[k - 2] : S.at[k];
        if (sa.fmt) attrs[na++] = {k, (uint32_t)(sa.stream & 15), vertex_format(sa.fmt), sa.offset};
        else if (vs->sh.inputs >> k & 1) { attrs[na++] = {k, 16, VK_FORMAT_R32G32B32A32_SFLOAT, 0}; needDummy = true; }
    }
    if (needDummy) binds[nb++] = {16, 0, VK_VERTEX_INPUT_RATE_VERTEX};
    VkPipelineVertexInputStateCreateInfo vin = {VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    vin.vertexBindingDescriptionCount = nb; vin.pVertexBindingDescriptions = binds;
    vin.vertexAttributeDescriptionCount = na; vin.pVertexAttributeDescriptions = attrs;
    VkPipelineInputAssemblyStateCreateInfo ia = {VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    ia.topology = topology(mode);
    VkPipelineViewportStateCreateInfo vp = {VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    vp.viewportCount = 1; vp.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo rs = {VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    rs.polygonMode = (S.ras.mode == 1 && C->features.fillModeNonSolid) ? VK_POLYGON_MODE_LINE : VK_POLYGON_MODE_FILL;
    static const bool noCull = getenv("NSMBUD_NOCULL") != nullptr;
    rs.cullMode = (noCull || g_variant == 1 || g_variant == 2) ? VK_CULL_MODE_NONE : S.ras.cull == 1 ? VK_CULL_MODE_FRONT_BIT : S.ras.cull == 2 ? VK_CULL_MODE_BACK_BIT : S.ras.cull == 3 ? VK_CULL_MODE_FRONT_AND_BACK : VK_CULL_MODE_NONE;
    bool ccw = S.ras.front == 1; if (g_gpu_flip_face) ccw = !ccw; if (g_variant == 3) ccw = !ccw;    // the picture is mirrored top to bottom between the two APIs' clip spaces
    rs.frontFace = ccw ? VK_FRONT_FACE_COUNTER_CLOCKWISE : VK_FRONT_FACE_CLOCKWISE; rs.lineWidth = 1.0f; rs.depthBiasEnable = S.ras.offEn ? VK_TRUE : VK_FALSE;
    VkPipelineMultisampleStateCreateInfo ms = {VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineDepthStencilStateCreateInfo ds = {VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
    if (S.depthImg) { ds.depthTestEnable = S.depth.test; ds.depthWriteEnable = S.depth.write; ds.depthCompareOp = compare_op(S.depth.func); }
    if (S.depthImg && S.depthImg->fmt == VK_FORMAT_D32_SFLOAT_S8_UINT && S.depth.sten) {
        static const VkStencilOp sop[9] = {VK_STENCIL_OP_KEEP, VK_STENCIL_OP_KEEP, VK_STENCIL_OP_ZERO, VK_STENCIL_OP_REPLACE, VK_STENCIL_OP_INCREMENT_AND_CLAMP,
            VK_STENCIL_OP_DECREMENT_AND_CLAMP, VK_STENCIL_OP_INVERT, VK_STENCIL_OP_INCREMENT_AND_WRAP, VK_STENCIL_OP_DECREMENT_AND_WRAP};
        ds.stencilTestEnable = VK_TRUE;
        VkStencilOpState* faces[2] = {&ds.front, &ds.back};
        for (int i = 0; i < 2; i++) {
            faces[i]->failOp = sop[S.depth.sfail[i]]; faces[i]->depthFailOp = sop[S.depth.szfail[i]]; faces[i]->passOp = sop[S.depth.spass[i]];
            faces[i]->compareOp = compare_op(S.depth.sfunc[i]); faces[i]->compareMask = S.stCmp[i]; faces[i]->writeMask = S.stWr[i];
        }
    }
    VkPipelineColorBlendAttachmentState cba[4] = {};
    for (uint32_t i = 0; i < S.nrt && i < 4; i++) {
        cba[i].blendEnable = i == 0 ? S.blend.enable : 0;
        cba[i].srcColorBlendFactor = blend_factor(S.blend.srcRGB); cba[i].dstColorBlendFactor = blend_factor(S.blend.dstRGB); cba[i].colorBlendOp = blend_op(S.blend.eqRGB);
        cba[i].srcAlphaBlendFactor = blend_factor(S.blend.srcA); cba[i].dstAlphaBlendFactor = blend_factor(S.blend.dstA); cba[i].alphaBlendOp = blend_op(S.blend.eqA);
        cba[i].colorWriteMask = (S.blend.mask & 1 ? VK_COLOR_COMPONENT_R_BIT : 0) | (S.blend.mask & 2 ? VK_COLOR_COMPONENT_G_BIT : 0) | (S.blend.mask & 4 ? VK_COLOR_COMPONENT_B_BIT : 0) | (S.blend.mask & 8 ? VK_COLOR_COMPONENT_A_BIT : 0);
    }
    VkPipelineColorBlendStateCreateInfo cb = {VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    cb.attachmentCount = S.nrt; cb.pAttachments = cba;
    VkDynamicState dyn[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR, VK_DYNAMIC_STATE_BLEND_CONSTANTS, VK_DYNAMIC_STATE_DEPTH_BIAS, VK_DYNAMIC_STATE_STENCIL_REFERENCE};
    VkPipelineDynamicStateCreateInfo dy = {VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO}; dy.dynamicStateCount = 5; dy.pDynamicStates = dyn;
    VkPipelineShaderStageCreateInfo stages[2] = {{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO}, {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO}};
    // the game's fixed-function alpha test reaches the fragment shader as two specialisation constants
    struct { uint32_t func; float ref; } aspec = {S.blend.alphaFunc ? (uint32_t)S.blend.alphaFunc : 8u, S.blend.alphaRef};
    if (g_leaf_at && !S.blend.enable && aspec.func == 8 && (fsCtl == 0x9b912700u || fsCtl == 0x9b914840u)) { aspec.func = 7; aspec.ref = 0.5f; }      // patch 186 experiment: opaque leaf draws keep only pixels whose alpha reaches one half
    if (S.blend.a2c && aspec.func == 8) { aspec.func = 7; aspec.ref = 0.5f; }      // alpha to coverage with one sample per pixel: the pixel is kept where its alpha reaches one half
    // patch 305: constants 0 and 1 are the alpha test; 2 is 1/scale of the picture being drawn into; 3 + n is 1/scale of the picture bound at texture number n
    struct { uint32_t func; float ref; float fscale; float tscale[TEX_BINDINGS]; } sdata = {aspec.func, aspec.ref, 1.0f / (float)pass_k(), {}};
    for (uint32_t t = 0; t < TEX_BINDINGS; t++) sdata.tscale[t] = 1.0f / (float)std::max(1u, g_pipeTexK[t]);
    VkSpecializationMapEntry aent[3 + TEX_BINDINGS] = {{0, 0, 4}, {1, 4, 4}, {2, 8, 4}};
    for (uint32_t t = 0; t < TEX_BINDINGS; t++) aent[3 + t] = {3 + t, 12 + 4 * t, 4};
    VkSpecializationInfo asi = {3 + TEX_BINDINGS, aent, sizeof sdata, &sdata};
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT; stages[0].module = vs->mod; stages[0].pName = "main";
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT; stages[1].module = fs->mod; stages[1].pName = "main"; stages[1].pSpecializationInfo = &asi;
    VkFormat cfmts[4]; for (uint32_t i = 0; i < S.nrt && i < 4; i++) cfmts[i] = S.colorImg[i]->fmt;
    VkPipelineRenderingCreateInfo ri = {VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
    ri.colorAttachmentCount = S.nrt; ri.pColorAttachmentFormats = cfmts;
    if (S.depthImg) { ri.depthAttachmentFormat = S.depthImg->fmt; if (S.depthImg->fmt == VK_FORMAT_D32_SFLOAT_S8_UINT) ri.stencilAttachmentFormat = S.depthImg->fmt; }
    VkGraphicsPipelineCreateInfo pi = {VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    pi.pNext = &ri; pi.stageCount = 2; pi.pStages = stages; pi.pVertexInputState = &vin; pi.pInputAssemblyState = &ia; pi.pViewportState = &vp;
    pi.pRasterizationState = &rs; pi.pMultisampleState = &ms; pi.pDepthStencilState = &ds; pi.pColorBlendState = &cb; pi.pDynamicState = &dy;
    pi.layout = pipeLayout;
    VkPipeline p = nullptr;
    auto tPipe = std::chrono::steady_clock::now();
    VkResult r = vkCreateGraphicsPipelines(C->dev, nullptr, 1, &pi, nullptr, &p);
    g_prof_pipe_ms += prof_since(tPipe); g_prof_pipes++;
    if (r != VK_SUCCESS) { host_log("gpu: pipeline for shaders %08x/%08x failed (%d)", vsCtl, fsCtl, (int)r); p = nullptr; }
    g_pipes[key] = p;
    if (g_pipes.size() % 25 == 1) host_log("gpu: %zu pipelines built", g_pipes.size());
    return p;
}

// ---- per-frame upload memory -------------------------------------------------------------------
bool up_alloc(uint32_t size, uint32_t align, uint32_t* off, uint8_t** ptr) {
    Slot& s = slots[cur];
    uint32_t o = (s.used + align - 1) & ~(align - 1);
    if ((uint64_t)o + size > UPLOAD_BYTES) return false;
    *off = o; *ptr = s.map + o; s.used = o + size;
    return true;
}

// ---- dummy texture (until real textures are wired up) ---------------------------------------
void ensure_dummy() {
    if (dummyReady) return;
    dummyReady = true;
    GpuImageRef r; r.id = 0xfffffff0u; r.w = r.h = 1; r.fmt = 37;
    Img* im = get_image(r);
    if (!im) return;
    dummyImg = *im; g_imgs.erase(r.id);                       // keep it out of the render target table
    uint32_t off; uint8_t* p;
    if (!up_alloc(4, 4, &off, &p)) return;
    memset(p, 0xff, 4);
    VkCommandBuffer cb = gfx_frame_cb();
    image_barrier(cb, dummyImg, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
    VkBufferImageCopy bc = {}; bc.bufferOffset = off; bc.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}; bc.imageExtent = {1, 1, 1};
    vkCmdCopyBufferToImage(cb, slots[cur].buf, dummyImg.img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &bc);
    image_barrier(cb, dummyImg, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT, VK_ACCESS_2_SHADER_READ_BIT);
    dummyView2D = dummyImg.view;
    VkImageViewCreateInfo vi = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vi.image = dummyImg.img; vi.viewType = VK_IMAGE_VIEW_TYPE_2D_ARRAY; vi.format = dummyImg.fmt; vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    vkCreateImageView(C->dev, &vi, nullptr, &dummyViewArr);
}


// ---- pictures that come from the game's files ----------------------------------------------------
// The game copies its textures into a memory pool in the console's block-linear layout.  We read the
// pixels back out of the game's memory, undo the layout, and hand them to Vulkan as a real image.
void end_rendering();
bool write_png_half(const char* path, const uint8_t* rgba, uint32_t w, uint32_t h); void zip_screenshots();
struct FileTex { bool rgba = false; bool btnArr = false; int btnPrev = -1; uint32_t btnEpoch = 0; uint32_t key = 0; bool hadBad = false; uint32_t zlogs = 0; uint64_t zFrame = 0; Img im; uint32_t sum = 0; uint64_t fsum = 0, checked = 0, born = 0; uint32_t addr = 0, w = 0, h = 0, fmtN = 0, bytes = 0, bh = 1, layers = 1, layerBytes = 0; VkFormat vk = VK_FORMAT_UNDEFINED; bool ok = false, bad = false, arr = false; };
std::map<uint32_t, FileTex> g_filetex;
uint32_t g_clu_key[4] = {0, 0, 0, 0};      // patch 355: the picture keys of the button cluster letters A, B, Y, X, found by fingerprint when they are made
std::map<uint32_t, uint32_t> g_ft_bad_fmt;
uint64_t g_ft_made = 0, g_ft_bytes = 0, g_ft_redone = 0, g_ft_failed = 0, g_ft_nomem = 0;
struct TexFmt { VkFormat vk; uint32_t bw, bh, bytes; bool astc = false; };   // astc: decoded on the CPU into RGBA8 (desktop cards cannot read ASTC)      // block size in pixels (1x1 when not compressed) and bytes in a block
bool tex_format(uint32_t f, TexFmt* o) {
    switch (f) {
        case 1:  *o = {VK_FORMAT_R8_UNORM, 1, 1, 1}; return true;
        case 13: *o = {VK_FORMAT_R8G8_UNORM, 1, 1, 2}; return true;
        case 5:  *o = {VK_FORMAT_R16_SFLOAT, 1, 1, 2}; return true;
        case 17: *o = {VK_FORMAT_R16G16_SFLOAT, 1, 1, 4}; return true;
        case 41: *o = {VK_FORMAT_R16G16B16A16_SFLOAT, 1, 1, 8}; return true;      // small HDR pictures (48x48) the game samples
        case 42: *o = {VK_FORMAT_R16G16B16A16_UNORM, 1, 1, 8}; return true;
        case 37: *o = {VK_FORMAT_R8G8B8A8_UNORM, 1, 1, 4}; return true;
        case 60: *o = {VK_FORMAT_R5G6B5_UNORM_PACK16, 1, 1, 2}; return true;      // patch 256: RGB565, the 64x64 sky picture (red and blue come out equal in its bytes, as 565 predicts)
        case 55: case 56: *o = {VK_FORMAT_R8G8B8A8_SRGB, 1, 1, 4}; return true;
        case 65: case 66: *o = {VK_FORMAT_BC1_RGBA_UNORM_BLOCK, 4, 4, 8}; return true;
        case 67: *o = {VK_FORMAT_BC2_UNORM_BLOCK, 4, 4, 16}; return true;
        case 68: *o = {VK_FORMAT_BC3_UNORM_BLOCK, 4, 4, 16}; return true;
        case 69: case 70: *o = {VK_FORMAT_BC1_RGBA_SRGB_BLOCK, 4, 4, 8}; return true;
        case 71: *o = {VK_FORMAT_BC2_SRGB_BLOCK, 4, 4, 16}; return true;
        case 72: *o = {VK_FORMAT_BC3_SRGB_BLOCK, 4, 4, 16}; return true;
        case 73: *o = {VK_FORMAT_BC4_UNORM_BLOCK, 4, 4, 8}; return true;
        case 74: *o = {VK_FORMAT_BC4_SNORM_BLOCK, 4, 4, 8}; return true;
        case 75: *o = {VK_FORMAT_BC5_UNORM_BLOCK, 4, 4, 16}; return true;
        case 76: *o = {VK_FORMAT_BC5_SNORM_BLOCK, 4, 4, 16}; return true;
        case 77: *o = {VK_FORMAT_BC7_UNORM_BLOCK, 4, 4, 16}; return true;
        case 78: *o = {VK_FORMAT_BC7_SRGB_BLOCK, 4, 4, 16}; return true;
        case 79: *o = {VK_FORMAT_BC6H_SFLOAT_BLOCK, 4, 4, 16}; return true;
        case 80: *o = {VK_FORMAT_BC6H_UFLOAT_BLOCK, 4, 4, 16}; return true;
        case 121: *o = {VK_FORMAT_R8G8B8A8_UNORM, 4, 4, 16, true}; return true;      // ASTC 4x4
    }
    return false;
}
inline uint32_t gob_offset(uint32_t xb, uint32_t y) { return ((xb % 64) / 32) * 256 + ((y % 8) / 2) * 64 + ((xb % 32) / 16) * 32 + (y % 2) * 16 + (xb % 16); }
uint32_t default_block_height(uint32_t hBlocks) { uint32_t b = 16; while (hBlocks <= (b / 2) * 8 && b > 1) b >>= 1; return b; }
uint32_t gobs_wide(uint32_t wBlocks, uint32_t bytes) { return (wBlocks * bytes + 63) / 64; }
uint32_t source_bytes(uint32_t wB, uint32_t hB, uint32_t bytes, uint32_t bh) { return ((hB + 8 * bh - 1) / (8 * bh)) * bh * 512 * gobs_wide(wB, bytes); }
// The game's picture files (BNTX) are tiled with the block height their tool picked: the height in 8-row groups, rounded up to a power of two, at most 16.
// The older rule above is what the graphics driver would pick; the two differ for some heights (38 blocks: tool 4, driver 8). The memory decides:
// with the right layout, the padding below the last row of the picture holds no data.
uint32_t tool_block_height(uint32_t hB) { uint32_t v = hB / 8, b = 1; while (b < v) b <<= 1; return b > 16 ? 16 : b; }
uint32_t padding_data(uint32_t addr, uint32_t wB, uint32_t hB, uint32_t bytes, uint32_t bh) {
    uint32_t gw = gobs_wide(wB, bytes), need = (hB + 7) / 8, total = ((hB + 8 * bh - 1) / (8 * bh)) * bh, n = 0;
    for (uint32_t gy = need; gy < total; gy++) for (uint32_t gx = 0; gx < gw; gx++) {
        const uint8_t* q = M.base + addr + ((size_t)(gy / bh) * bh * gw + (size_t)gx * bh + gy % bh) * 512;
        for (int k = 0; k < 512; k++) if (q[k]) { n++; break; }
    }
    return n;
}
// patch 171: a third rule, the one the Switch graphics driver uses: 1.5 times the height decides (>= 128 -> 16, >= 64 -> 8, >= 32 -> 4, >= 16 -> 2). It differs from the two above for heights of
// 65 to 85 blocks, e.g. the 84x84 button icons, which came out scrambled with 16 and are clean with 8.
uint32_t ryu_block_height(uint32_t hB) { uint32_t t = hB + (hB >> 1); return t >= 128 ? 16 : t >= 64 ? 8 : t >= 32 ? 4 : t >= 16 ? 2 : 1; }
uint32_t choose_block_height(uint32_t addr, uint32_t wB, uint32_t hB, uint32_t bytes) {
    uint32_t cand[3] = {ryu_block_height(hB), tool_block_height(hB), default_block_height(hB)}, n = 0, u[3];
    for (int i = 0; i < 3; i++) { bool dup = false; for (uint32_t j = 0; j < n; j++) if (u[j] == cand[i]) dup = true; if (!dup) u[n++] = cand[i]; }
    if (n == 1) return u[0];
    uint32_t mx = 0; for (uint32_t j = 0; j < n; j++) mx = std::max(mx, source_bytes(wB, hB, bytes, u[j]));
    if (mx > (64u << 20) || !M.readable(addr, mx)) return tool_block_height(hB);
    uint32_t best = u[0], bestPad = padding_data(addr, wB, hB, bytes, u[0]), pads[3] = {bestPad, 0, 0};
    for (uint32_t j = 1; j < n; j++) { pads[j] = padding_data(addr, wB, hB, bytes, u[j]); if (pads[j] < bestPad) { bestPad = pads[j]; best = u[j]; } }
    static int logged = 0; if (logged++ < 60) host_log("gpu: texture at %08x (%u x %u blocks): block height %u has %u padding chunks with data, %u has %u%s%u has %u -> using %u", addr, wB, hB, u[0], pads[0], u[1], pads[1], n > 2 ? ", " : ", (none), ", n > 2 ? u[2] : 0, n > 2 ? pads[2] : 0, best);
    return best;
}
uint32_t texture_checksum(const FileTex& f) {            // a quick look at a few hundred words, to notice when the game fills the picture in later
    uint32_t n = f.bytes / 4; if (!n) return 0;
    uint32_t step = n > 512 ? n / 512 : 1, h = 2166136261u;
    for (uint32_t i = 0; i < n; i += step) { uint32_t w; memcpy(&w, M.base + f.addr + i * 4, 4); h = (h ^ w) * 16777619u; }
    return h;
}
uint64_t texture_fullsum(const FileTex& f) {            // patch 277: every word of the picture's memory, for the slow check that catches a change the quick look missed
    uint64_t h = 1469598103934665603ull; uint32_t i = 0, n = f.bytes & ~7u;
    for (; i < n; i += 8) { uint64_t w; memcpy(&w, M.base + f.addr + i, 8); h = (h ^ w) * 1099511628211ull; h ^= h >> 29; }
    return h;
}
// A view of an image with the channels rearranged the way the game asked (e.g. a one-channel mask read as white with alpha = r).
VkImageView swizzled_view(Img& im, uint32_t swz) {
    if (im.depth) return im.sampView ? im.sampView : im.view;                      // a depth image is read as one channel, as it is
    VkImageView plain = im.sview ? im.sview : im.view;
    if (!swz || !im.view) return plain;
    uint32_t r = swz & 15, g = swz >> 4 & 15, b = swz >> 8 & 15, a = swz >> 12 & 15;
    if (r == 2 && g == 3 && b == 4 && a == 5) return plain;                       // the normal order
    for (auto& sv : im.swzViews) if (sv.first == swz) return sv.second;
    auto map = [](uint32_t v) { switch (v) { case 0: return VK_COMPONENT_SWIZZLE_ZERO; case 1: return VK_COMPONENT_SWIZZLE_ONE; case 2: return VK_COMPONENT_SWIZZLE_R; case 3: return VK_COMPONENT_SWIZZLE_G; case 4: return VK_COMPONENT_SWIZZLE_B; case 5: return VK_COMPONENT_SWIZZLE_A; } return VK_COMPONENT_SWIZZLE_IDENTITY; };
    VkImageViewCreateInfo vi = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vi.image = im.img; vi.viewType = im.isArray ? VK_IMAGE_VIEW_TYPE_2D_ARRAY : VK_IMAGE_VIEW_TYPE_2D; vi.format = im.fmt;
    vi.components = {map(r), map(g), map(b), map(a)};
    vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, im.mips, 0, im.layers ? im.layers : 1};
    VkImageView v = nullptr;
    if (vkCreateImageView(C->dev, &vi, nullptr, &v) != VK_SUCCESS) return plain;
    im.swzViews.push_back({swz, v});
    return v;
}
// The game may bind a plain 2D picture to a shader that samples an array texture (one layer), or an array to a plain sampler (layer 0): give the shader the view type it asks for.
uint32_t glow_swz(uint32_t stage, uint32_t sw);
VkImageView adapted_view(Img& im, bool wantArray, uint32_t swz) {
    if (im.isArray == wantArray || im.depth) return swizzled_view(im, swz);
    uint32_t key = (swz & 0xffff) | 0x40000000u | (wantArray ? 0x20000000u : 0u);
    for (auto& sv : im.swzViews) if (sv.first == key) return sv.second;
    auto map = [](uint32_t v) { switch (v) { case 0: return VK_COMPONENT_SWIZZLE_ZERO; case 1: return VK_COMPONENT_SWIZZLE_ONE; case 2: return VK_COMPONENT_SWIZZLE_R; case 3: return VK_COMPONENT_SWIZZLE_G; case 4: return VK_COMPONENT_SWIZZLE_B; case 5: return VK_COMPONENT_SWIZZLE_A; } return VK_COMPONENT_SWIZZLE_IDENTITY; };
    VkImageViewCreateInfo vi = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vi.image = im.img; vi.viewType = wantArray ? VK_IMAGE_VIEW_TYPE_2D_ARRAY : VK_IMAGE_VIEW_TYPE_2D; vi.format = im.fmt;
    if (swz) vi.components = {map(swz & 15), map(swz >> 4 & 15), map(swz >> 8 & 15), map(swz >> 12 & 15)};
    vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, im.mips, 0, 1};
    VkImageView v = nullptr;
    if (vkCreateImageView(C->dev, &vi, nullptr, &v) != VK_SUCCESS) return im.sview ? im.sview : im.view;
    im.swzViews.push_back({key, v});
    static int n; if (n++ < 6) host_log("gpu: a %s picture is read by a shader that samples %s: using a view of the other kind", im.isArray ? "layered" : "plain", wantArray ? "a layered texture" : "a plain texture");
    return v;
}

// ---- texture pictures: the textures the game loads from its files are written out as small PNGs (screenshots folder) so a texture that
// decodes wrongly can be looked at.  Block-compressed ones are decoded here on the CPU (BC1, BC3, BC4, BC5, plain RGBA8 / R8 / RG8 as they are).
// Level and map textures (key from e0005000) and every small one are written, up to 320 pictures; each is at most about 192 pixels across.
bool g_tex_dump_pending = false; int g_tex_dump_n = 0;
static void bc_colour_block(const uint8_t* b, uint8_t px[16][4], bool bc1) {
    uint16_t c0 = (uint16_t)(b[0] | b[1] << 8), c1 = (uint16_t)(b[2] | b[3] << 8); uint8_t col[4][4];
    auto rgb = [](uint16_t c, uint8_t* o) { o[0] = (uint8_t)(((c >> 11) & 31) * 255 / 31); o[1] = (uint8_t)(((c >> 5) & 63) * 255 / 63); o[2] = (uint8_t)((c & 31) * 255 / 31); o[3] = 255; };
    rgb(c0, col[0]); rgb(c1, col[1]);
    if (!bc1 || c0 > c1) for (int k = 0; k < 3; k++) { col[2][k] = (uint8_t)((2 * col[0][k] + col[1][k]) / 3); col[3][k] = (uint8_t)((col[0][k] + 2 * col[1][k]) / 3); }
    else for (int k = 0; k < 3; k++) { col[2][k] = (uint8_t)((col[0][k] + col[1][k]) / 2); col[3][k] = 0; }
    col[2][3] = 255; col[3][3] = (!bc1 || c0 > c1) ? 255 : 0;
    uint32_t bits = (uint32_t)(b[4] | b[5] << 8 | b[6] << 16 | (uint32_t)b[7] << 24);
    for (int i = 0; i < 16; i++) memcpy(px[i], col[(bits >> (2 * i)) & 3], 4);
}
static void bc_channel_block(const uint8_t* b, uint8_t out[16], bool snorm) {
    int a0 = snorm ? (int8_t)b[0] : b[0], a1 = snorm ? (int8_t)b[1] : b[1], v[8]; v[0] = a0; v[1] = a1;
    if (a0 > a1) for (int i = 1; i < 7; i++) v[1 + i] = ((7 - i) * a0 + i * a1) / 7;
    else { for (int i = 1; i < 5; i++) v[1 + i] = ((5 - i) * a0 + i * a1) / 5; v[6] = snorm ? -127 : 0; v[7] = snorm ? 127 : 255; }
    uint64_t bits = 0; for (int i = 0; i < 6; i++) bits |= (uint64_t)b[2 + i] << (8 * i);
    for (int i = 0; i < 16; i++) { int x = v[(bits >> (3 * i)) & 7]; if (snorm) x = (x + 127) * 255 / 254; out[i] = (uint8_t)std::max(0, std::min(255, x)); }
}
// patch 183: the textures the leaf clump draws use are written out when those draws run (the picture ids change from run to run, so a fixed list cannot be used)
struct UboUpd { uint32_t addr, size, frame; }; static UboUpd g_ubo_upd[64]; static uint32_t g_ubo_upd_n = 0;
static bool g_force_dump = false, g_dump_draw = false; static std::set<uint32_t> g_dumped_keys;
static void tex_dump(const FileTex& f, const TexFmt& tf, const uint8_t* lin) {
    static const int dumpCap = getenv("NSMBUD_TEXDUMP") ? 760 : 150;      // patch 160: writing hundreds of pictures while the game loads a level froze the picture for seconds; the default is now a small sample
    // patch 181: the pictures of the leaf clump material (the white squares on the map trees) are always written, whatever the cap
    static const uint32_t want[] = {0xe0002208u, 0xe0002209u, 0xe000220au, 0xe00021c2u, 0xe00021c3u, 0xe000222eu, 0xe000222fu, 0xe00021c4u, 0xe00021c5u};
    bool wanted = g_force_dump; for (uint32_t k : want) if (f.key == k) wanted = true;
    if (f.layers != 1 || (!wanted && g_tex_dump_n >= dumpCap) || f.w > 4096 || f.h > 4096 || f.w < 2 || f.h < 2) return;
    if (!wanted && !(f.key >= 0xe0004000u || (f.w <= 128 && f.h <= 128))) return;
    const int vk = (int)tf.vk; const uint32_t w = f.w, h = f.h, wB = (w + tf.bw - 1) / tf.bw;
    std::vector<uint8_t> img((size_t)w * h * 4, 255); bool hasAlpha = false;
    switch (vk) {
        case VK_FORMAT_R8G8B8A8_UNORM: case VK_FORMAT_R8G8B8A8_SRGB: memcpy(img.data(), lin, img.size()); hasAlpha = true; break;
        case VK_FORMAT_R8_UNORM: for (size_t i = 0; i < (size_t)w * h; i++) { img[i * 4] = img[i * 4 + 1] = img[i * 4 + 2] = lin[i]; } break;
        case VK_FORMAT_R8G8_UNORM: for (size_t i = 0; i < (size_t)w * h; i++) { img[i * 4] = lin[i * 2]; img[i * 4 + 1] = lin[i * 2 + 1]; img[i * 4 + 2] = 0; } break;
        case VK_FORMAT_BC1_RGB_UNORM_BLOCK: case VK_FORMAT_BC1_RGB_SRGB_BLOCK: case VK_FORMAT_BC1_RGBA_UNORM_BLOCK: case VK_FORMAT_BC1_RGBA_SRGB_BLOCK:
        case VK_FORMAT_BC3_UNORM_BLOCK: case VK_FORMAT_BC3_SRGB_BLOCK: case VK_FORMAT_BC4_UNORM_BLOCK: case VK_FORMAT_BC4_SNORM_BLOCK: case VK_FORMAT_BC5_UNORM_BLOCK: case VK_FORMAT_BC5_SNORM_BLOCK: {
            const bool bc3 = vk == VK_FORMAT_BC3_UNORM_BLOCK || vk == VK_FORMAT_BC3_SRGB_BLOCK, bc4 = vk == VK_FORMAT_BC4_UNORM_BLOCK || vk == VK_FORMAT_BC4_SNORM_BLOCK, bc5 = vk == VK_FORMAT_BC5_UNORM_BLOCK || vk == VK_FORMAT_BC5_SNORM_BLOCK;
            const bool snorm = vk == VK_FORMAT_BC4_SNORM_BLOCK || vk == VK_FORMAT_BC5_SNORM_BLOCK; hasAlpha = bc3 || vk == VK_FORMAT_BC1_RGBA_UNORM_BLOCK || vk == VK_FORMAT_BC1_RGBA_SRGB_BLOCK;
            for (uint32_t by = 0; by < (h + 3) / 4; by++) for (uint32_t bx = 0; bx < wB; bx++) {
                const uint8_t* b = lin + ((size_t)by * wB + bx) * tf.bytes; uint8_t px[16][4], ch[16], ch2[16];
                if (bc4) { bc_channel_block(b, ch, snorm); for (int i = 0; i < 16; i++) { px[i][0] = px[i][1] = px[i][2] = ch[i]; px[i][3] = 255; } }
                else if (bc5) { bc_channel_block(b, ch, snorm); bc_channel_block(b + 8, ch2, snorm); for (int i = 0; i < 16; i++) { px[i][0] = ch[i]; px[i][1] = ch2[i]; px[i][2] = 0; px[i][3] = 255; } }
                else if (bc3) { bc_channel_block(b, ch, false); bc_colour_block(b + 8, px, false); for (int i = 0; i < 16; i++) px[i][3] = ch[i]; }
                else bc_colour_block(b, px, true);
                for (int i = 0; i < 16; i++) { uint32_t x = bx * 4 + (i & 3), y = by * 4 + (i >> 2); if (x < w && y < h) memcpy(&img[((size_t)y * w + x) * 4], px[i], 4); }
            }
        } break;
        case VK_FORMAT_R16G16B16A16_SFLOAT: {      // patch 137: the game's small HDR tables (the 48x48 sphere normals): shown as value * 0.5 + 0.5 so that normals are visible; the odd values are counted and logged
            auto h2f = [](uint16_t hh) { uint32_t e = (hh >> 10) & 31, m = hh & 1023; float v = e == 0 ? m / 1024.f * 6.103515625e-05f : e == 31 ? (m ? NAN : INFINITY) : (1.f + m / 1024.f) * std::ldexp(1.f, (int)e - 15); return (hh & 0x8000) ? -v : v; };
            unsigned bad = 0; float lo[4] = {1e9f, 1e9f, 1e9f, 1e9f}, hi[4] = {-1e9f, -1e9f, -1e9f, -1e9f};
            for (uint32_t k = 0; k < w * h; k++) for (int c = 0; c < 4; c++) {
                uint16_t hh; memcpy(&hh, lin + (size_t)k * 8 + c * 2, 2); float v = h2f(hh);
                if (std::isnan(v) || std::isinf(v)) { bad++; img[(size_t)k * 4 + c] = c == 3 ? 255 : (c == 0 ? 255 : 0); continue; }
                if (v < lo[c]) lo[c] = v; if (v > hi[c]) hi[c] = v;
                float d = c == 3 ? v : v * 0.5f + 0.5f; d = d < 0 ? 0 : d > 1 ? 1 : d; img[(size_t)k * 4 + c] = (uint8_t)(d * 255.f + 0.5f);
            }
            host_log("gpu: HDR table %08x %ux%u: lowest %.3f %.3f %.3f %.3f highest %.3f %.3f %.3f %.3f, %u values that are not numbers (shown red)", f.key, w, h, lo[0], lo[1], lo[2], lo[3], hi[0], hi[1], hi[2], hi[3], bad);
            hasAlpha = false;
        } break;
        default: return;
    }
    // size for looking at: boxes of k x k pixels averaged when big, enlarged by whole numbers when tiny; then doubled once for write_png_half
    const size_t W = w, H = h; if (img.size() < W * H * 4) return;
    size_t mx = std::max(W, H), k = std::max<size_t>(1, (mx + 191) / 192), up = mx < 48 ? 4 : mx < 96 ? 2 : 1;
    size_t ow = std::max<size_t>(1, W / k), oh = std::max<size_t>(1, H / k);
    auto emit = [&](const char* tag, bool alphaOnly) {
        std::vector<uint8_t> small(ow * oh * 3, 0);                                   // averaged picture: RGB (or the alpha channel in all three)
        for (size_t y = 0; y < oh; y++) for (size_t x = 0; x < ow; x++) {
            size_t acc[4] = {0, 0, 0, 0}, n = 0;
            for (size_t dy = 0; dy < k; dy++) for (size_t dx = 0; dx < k; dx++) {
                size_t ix = x * k + dx, iy = y * k + dy; if (ix >= W || iy >= H) continue;
                const uint8_t* q = &img[(iy * W + ix) * 4]; for (int c = 0; c < 4; c++) acc[c] += q[c]; n++;
            }
            if (!n) n = 1;
            for (int c = 0; c < 3; c++) small[(y * ow + x) * 3 + c] = (uint8_t)((alphaOnly ? acc[3] : acc[c]) / n);
        }
        const size_t sc = up * 2, bw2 = ow * sc, bh2 = oh * sc;                      // enlarged, doubled
        std::vector<uint8_t> big(bw2 * bh2 * 4, 255);
        for (size_t y = 0; y < bh2; y++) for (size_t x = 0; x < bw2; x++) {
            const uint8_t* q = &small[((y / sc) * ow + (x / sc)) * 3]; uint8_t* o = &big[(y * bw2 + x) * 4]; o[0] = q[0]; o[1] = q[1]; o[2] = q[2];
        }
        char nm[128]; snprintf(nm, sizeof nm, "screenshots/tex_%08x_%ux%u_vk%d%s.png", f.key, w, h, vk, tag);
        write_png_half(nm, big.data(), (uint32_t)bw2, (uint32_t)bh2);
    };
    emit("", false); if (hasAlpha) emit("_alpha", true);
    g_tex_dump_n++; g_tex_dump_pending = true;
    if (g_tex_dump_n <= 800) host_log("gpu: texture picture %d: %08x %ux%u format vk%d at %08x block height %u", g_tex_dump_n, f.key, w, h, vk, f.addr, f.bh);
}

// patch 167: on F6, write out what the one-channel font atlases (BC4 pictures with several layers) hold right now, read from the game's memory: shows whether a glyph such as a button icon is really in the atlas
static void dump_font_atlases() {
    static int total = 0; int made = 0;
    for (auto& kv : g_filetex) {
        FileTex& f = kv.second; if (!f.ok || f.im.fmt != VK_FORMAT_BC4_UNORM_BLOCK || f.w < 512 || f.h < 512 || f.w > 2048 || f.h > 2048 || made >= 16 || total >= 64) continue;
        TexFmt tf; if (!tex_format(f.fmtN, &tf) || tf.astc) continue;
        uint32_t wB = (f.w + tf.bw - 1) / tf.bw, hB = (f.h + tf.bh - 1) / tf.bh, gw = gobs_wide(wB, tf.bytes), bh = f.bh;
        for (uint32_t layer = 0; layer < f.layers && layer < 8 && made < 16; layer++) {
            const uint8_t* src = M.base + f.addr + (size_t)layer * f.layerBytes;
            std::vector<uint8_t> img((size_t)f.w * f.h * 4, 255); uint64_t nz = 0;
            for (uint32_t y = 0; y < hB; y++) {
                uint32_t rowBase = (y / (8 * bh)) * bh * 512 * gw + ((y % (8 * bh)) / 8) * 512;
                for (uint32_t x = 0; x < wB; x++) {
                    uint32_t xb = x * tf.bytes; uint8_t q[8]; memcpy(q, src + rowBase + (xb / 64) * bh * 512 + gob_offset(xb, y), 8);
                    uint8_t r0 = q[0], r1 = q[1], pal[8]; pal[0] = r0; pal[1] = r1;
                    if (r0 > r1) for (int i = 1; i < 7; i++) pal[1 + i] = (uint8_t)(((7 - i) * r0 + i * r1) / 7);
                    else { for (int i = 1; i < 5; i++) pal[1 + i] = (uint8_t)(((5 - i) * r0 + i * r1) / 5); pal[6] = 0; pal[7] = 255; }
                    uint64_t bits = 0; for (int i = 0; i < 6; i++) bits |= (uint64_t)q[2 + i] << (8 * i);
                    for (int i = 0; i < 16; i++) { uint32_t px = x * 4 + (i & 3), py = y * 4 + (i >> 2); if (px >= f.w || py >= f.h) continue; uint8_t v = pal[(bits >> (3 * i)) & 7]; if (v) nz++; uint8_t* o = &img[((size_t)py * f.w + px) * 4]; o[0] = o[1] = o[2] = v; o[3] = 255; }
                }
            }
            char nm[96]; snprintf(nm, sizeof nm, "screenshots/font_%08x_layer%u.png", f.addr, layer); write_png_half(nm, img.data(), f.w, f.h); total++; made++;
            host_log("gpu: font atlas picture %s: %llu bright pixels", nm, (unsigned long long)nz);
        }
    }
    if (made) zip_screenshots();
}
// patch 355: the PlayStation symbols for the button cluster: 45 x 45 one-channel masks drawn here (outlines, white on black), 4 x 4 samples a pixel for smooth edges.
// role 0 = the game's A (right-hand button): circle, 1 = B (bottom): cross, 2 = Y (left): square, 3 = X (top): triangle
static void cluster_ps_mask(uint8_t* out, int role) {
    auto tri = [](double x, double y, double sc) {      // inside a triangle (apex up) scaled about its middle
        const double cx = 0, cy = 2, vx[3] = {0, 17.5, -17.5}, vy[3] = {-18, 12, 12}; double ax[3], ay[3];
        for (int i = 0; i < 3; i++) { ax[i] = cx + sc * (vx[i] - cx); ay[i] = cy + sc * (vy[i] - cy); }
        double d[3]; for (int i = 0; i < 3; i++) { int j = (i + 1) % 3; d[i] = (ax[j] - ax[i]) * (y - ay[i]) - (ay[j] - ay[i]) * (x - ax[i]); }
        return (d[0] >= 0 && d[1] >= 0 && d[2] >= 0) || (d[0] <= 0 && d[1] <= 0 && d[2] <= 0);
    };
    for (int py = 0; py < 45; py++) for (int px = 0; px < 45; px++) {
        int hit = 0;
        for (int sy = 0; sy < 4; sy++) for (int sx = 0; sx < 4; sx++) {
            const double x = px + (sx + 0.5) / 4 - 22.5, y = py + (sy + 0.5) / 4 - 22.5; bool in = false;
            if (role == 0) { double r = std::sqrt(x * x + y * y); in = r <= 17.5 && r >= 12.5; }
            else if (role == 1) { double d1 = std::fabs(x - y) * 0.70710678, d2 = std::fabs(x + y) * 0.70710678; in = std::min(d1, d2) <= 2.7 && std::max(std::fabs(x), std::fabs(y)) <= 16.0; }
            else if (role == 2) { double m = std::max(std::fabs(x), std::fabs(y)); in = m <= 16.0 && m >= 11.5; }
            else { in = tri(x, y, 1.0) && !tri(x, y, 0.60); }
            hit += in;
        }
        out[(size_t)py * 45 + px] = (uint8_t)(hit * 255 / 16);
    }
}
bool upload_file_texture(FileTex& f, bool first) {
    TexFmt tf; if (!tex_format(f.fmtN, &tf)) return false;
    bool cluU = false;      // patch 355: this picture is a cluster letter (its colour is set in the shader constants, not blended)
    uint32_t keyTint = 0;      // patch 303
    // patch 295: the game's button pictures (A B X Y, L R ZL ZR, + -) are cells of one 1024x1024 BC7 picture.  That one picture is decoded here (btnicons.cpp) so the cells can be
    // painted over with Xbox / PlayStation ones, and handed to Vulkan as plain RGBA8.  The choice is made when the texture is first made and kept (the image's format cannot change later):
    // a picture whose button area matches the fingerprint, or is still empty, takes this road; every other BC7 picture is untouched.
    std::vector<uint8_t> bcLin; int btnState = 0; bool rgba = false; uint32_t btnEp = 0;
    if ((tf.vk == VK_FORMAT_BC7_UNORM_BLOCK || tf.vk == VK_FORMAT_BC7_SRGB_BLOCK) && f.w == 1024 && f.h == 1024 && f.layers == 1 && !f.arr && (first || f.rgba)) {
        // patch 297: every 1024x1024 BC7 picture takes this road (there is only one in the game that is drawn), and each time it is made again the button area is looked at again:
        // the game may not have filled the memory in yet when the picture is first made.
        if (!M.readable(f.addr, f.bytes)) { if (f.rgba) return false; }
        else {
            f.rgba = true; bcLin.resize((size_t)256 * 256 * 16);
            auto untile = [&](uint32_t bh0) {
                uint32_t gw0 = gobs_wide(256, 16); const uint8_t* src0 = M.base + f.addr;
                for (uint32_t y = 0; y < 256; y++) {
                    uint32_t rowBase = (y / (8 * bh0)) * bh0 * 512 * gw0 + ((y % (8 * bh0)) / 8) * 512;
                    for (uint32_t x = 0; x < 256; x++) { uint32_t xb = x * 16; memcpy(&bcLin[((size_t)y * 256 + x) * 16], src0 + rowBase + (xb / 64) * bh0 * 512 + gob_offset(xb, y), 16); }
                }
            };
            const uint32_t tryBh[6] = {f.bh, 16, 8, 4, 2, 1}; uint32_t usedBh = f.bh; int st0 = 0;
            for (int k = 0; k < 6; k++) {
                if (k && tryBh[k] == f.bh) continue;
                untile(tryBh[k]); btnState = btn_classify(bcLin.data()); if (k == 0) st0 = btnState; usedBh = tryBh[k];
                if (btnState == 1 || (k == 0 && btnState == 2)) break;
            }
            if (btnState != 1 && usedBh != f.bh) { untile(f.bh); btnState = st0; usedBh = f.bh; }
            if (btnState != f.btnPrev) {
                f.btnPrev = btnState;
                host_log("gpu: patch 297: 1024x1024 BC7 picture %08x at %08x (block height %u, used %u): %s", f.key, f.addr, f.bh, usedBh, btnState == 1 ? "the button picture font: its symbols are swapped for Xbox / PlayStation ones when needed" : btnState == 2 ? "button area still empty (the game has not filled it in yet)" : "button area does not match the button picture font");
                static int nrow = 0;
                if (btnState == 0 && nrow++ < 3) {      // a fingerprint of every block row, so it can be compared with the game's own file offline (no picture data is written, only hashes)
                    std::string hs; char t[12];
                    for (uint32_t y = 0; y < 256; y++) { uint32_t h = 2166136261u; const uint8_t* q = &bcLin[(size_t)y * 4096]; for (uint32_t i = 0; i < 4096; i++) h = (h ^ q[i]) * 16777619u; snprintf(t, sizeof t, "%08x ", h); hs += t; }
                    host_log("gpu: patch 297: row hashes of %08x: %s", f.key, hs.c_str());
                }
            }
            rgba = f.rgba;
        }
    }
    if (first && (f.fmtN == 77 || f.fmtN == 78)) { static int nb7 = 0; if (nb7++ < 80) host_log("gpu: patch 296: BC7 picture made: key %08x at %08x, %ux%u, %u layer(s), frame %llu", f.key, f.addr, f.w, f.h, f.layers, (unsigned long long)g_frame_no); }
    if (rgba) { btnEp = btn_epoch(); tf = {tf.vk == VK_FORMAT_BC7_SRGB_BLOCK ? VK_FORMAT_R8G8B8A8_SRGB : VK_FORMAT_R8G8B8A8_UNORM, 1, 1, 4}; }
    uint32_t wB = (f.w + tf.bw - 1) / tf.bw, hB = (f.h + tf.bh - 1) / tf.bh;
    uint32_t dst = tf.astc ? f.w * f.h * 4 : wB * hB * tf.bytes;
    std::vector<uint8_t> blocks; if (tf.astc) blocks.resize((size_t)wB * hB * 16);
    uint32_t off; uint8_t* p;
    if (!up_alloc(dst * f.layers, 16, &off, &p)) { g_ft_nomem++; return false; }
    uint32_t gw = gobs_wide(wB, tf.bytes), bh = f.bh;
    for (uint32_t layer = 0; layer < f.layers; layer++) {          // array textures keep their layers one after another
        const uint8_t* src = M.base + f.addr + (size_t)layer * f.layerBytes;
        uint8_t* lp = p + (size_t)layer * dst;
        if (rgba) { btn_decode_bc7(bcLin.data(), f.w, f.h, lp); if (btnState == 1) btn_apply(lp, f.w, f.h); }
        for (uint32_t y = 0; y < (rgba ? 0u : hB); y++) {
            uint32_t rowBase = (y / (8 * bh)) * bh * 512 * gw + ((y % (8 * bh)) / 8) * 512;
            uint8_t* d = (tf.astc ? blocks.data() : lp) + (size_t)y * wB * tf.bytes;
            for (uint32_t x = 0; x < wB; x++) {
                uint32_t xb = x * tf.bytes;
                memcpy(d + xb, src + rowBase + (xb / 64) * bh * 512 + gob_offset(xb, y), tf.bytes);
            }
        }
        if (!tf.astc && !rgba && tf.vk == VK_FORMAT_BC4_UNORM_BLOCK && f.arr && f.layers == 63 && f.w == 1024 && f.h == 1024 && layer == 60) {
            // patch 299: the game's text font keeps its own button symbols (the ones in "A Confirm", "L Delete / R Copy", "Y + R") in layer 60 of this array: the symbol cells are rewritten here
            const int st = btn_font_classify(lp);
            if (st) { f.btnArr = true; btnEp = btn_epoch(); btn_font_apply(lp); }
            if (st != f.btnPrev || (st && f.btnEpoch != btnEp)) { f.btnPrev = st; host_log("gpu: patch 299: text font %08x, layer 60: %s (showing %d: 0 game, 1 Xbox, 2 PlayStation)", f.key, st ? "the button symbols were found" : "not the button symbols (not touched)", st ? btn_shown() : 0); }
        }
        if (!tf.astc && !rgba && !f.arr && f.layers == 1 && f.w == f.h && (f.w == 84 || f.w == 48) && (tf.vk == VK_FORMAT_BC5_UNORM_BLOCK || tf.vk == VK_FORMAT_R8G8_UNORM)) {
            // patch 300: the game's small key pictures ("Y + R", "L Delete / R Copy", the back "B", + and -) are found by a fingerprint and their symbol is redrawn
            uint64_t hs = 0; const bool bc5 = tf.vk == VK_FORMAT_BC5_UNORM_BLOCK; const int role = btn_key_role(lp, (int)f.w, (int)f.h, bc5, &hs);
            static int nkey = 0, nunk = 0; static std::set<uint64_t> keySaid;
            if (role) { f.btnArr = true; btnEp = btn_epoch(); btn_key_apply(lp, (int)f.w, (int)f.h, bc5, role); keyTint = btn_key_tint(role); if (nkey < 60 && keySaid.insert(hs ^ btn_epoch()).second) { nkey++; host_log("gpu: patch 300: key picture %08x %ux%u (role %d, fingerprint %016llx): showing %d (0 game, 1 Xbox, 2 PlayStation)", f.key, f.w, f.h, role - 1, (unsigned long long)hs, btn_shown()); } }
            else if (nunk < 60 && keySaid.insert(hs).second) { nunk++; host_log("gpu: patch 300: picture %08x %ux%u vk%d is not one of the key pictures (fingerprint %016llx)", f.key, f.w, f.h, (int)tf.vk, (unsigned long long)hs); }
        }
        if (tf.astc) {
            uint32_t first = ~0u, zero = 0, bad = astc_decode_image(blocks.data(), f.w, f.h, (int)tf.bw, (int)tf.bh, lp, &first, &zero);
            static int nb = 0; static std::set<uint64_t> seenBad;
            if (bad && nb < 40 && seenBad.insert(((uint64_t)f.addr << 20) ^ (bad << 1) ^ g_frame_no / 600).second) { nb++; char hx[40] = ""; if (first != ~0u) for (int k = 0; k < 16; k++) snprintf(hx + k * 2, 4, "%02x", blocks[(size_t)first * 16 + k]);
                f.hadBad = true;
                { std::string mp; uint32_t nzg = 0, total = f.layerBytes / 512; for (uint32_t g = 0; g < total; g++) { bool nz = false; const uint8_t* q = M.base + f.addr + (size_t)layer * f.layerBytes + (size_t)g * 512; for (int k = 0; k < 512; k++) if (q[k]) { nz = true; break; } if (nz) nzg++; if (g < 400) mp += nz ? '1' : '0'; }
                  host_log("gpu: ASTC texture at %08x: memory map, one character per 512 bytes (1 = has data), %u of %u have data: %s", f.addr, nzg, total, mp.c_str()); }
                { static int nd = 0; if (nd < 14 && f.w <= 2048 && f.h <= 2048) { nd++; std::vector<uint8_t> big((size_t)f.w * 2 * f.h * 2 * 4); for (uint32_t yy = 0; yy < f.h * 2; yy++) for (uint32_t xx = 0; xx < f.w * 2; xx++) memcpy(&big[((size_t)yy * f.w * 2 + xx) * 4], lp + ((size_t)(yy / 2) * f.w + xx / 2) * 4, 4);
                    char nm[96]; snprintf(nm, sizeof nm, "screenshots/astc_%08x_%ux%u_layer%u.png", f.addr, f.w, f.h, layer); write_png_half(nm, big.data(), f.w * 2, f.h * 2); zip_screenshots(); } }
                host_log("gpu: ASTC texture at %08x (%ux%u, layer %u): %u of %u blocks are not valid (%u of them all zero: memory the game had not filled in); the first is block %u (x %u, y %u): %s", f.addr, f.w, f.h, layer, bad, wB * hB, zero, first, first == ~0u ? 0 : first % wB, first == ~0u ? 0 : first / wB, hx); }
        }
    }
    if (g_diag_enabled && first && !tf.astc && f.w >= 512) {          // how much of a big picture actually holds data, and (for the one-channel font atlases) a picture of the first layers
        static int na = 0, nimg = 0; if (na < 30) { na++;
            const bool bc4 = tf.vk == VK_FORMAT_BC4_UNORM_BLOCK; const uint32_t shown = bc4 ? std::min<uint32_t>(f.layers, 6) : 0, cols = 3, rows = (shown + cols - 1) / cols;
            std::vector<uint8_t> mont; if (shown && nimg < 4) mont.assign((size_t)cols * 1024 * rows * 1024 * 4, 0);
            std::string st; char t[48]; uint32_t totNz = 0, tot = 0;
            for (uint32_t L = 0; L < f.layers; L++) {
                const uint8_t* b = p + (size_t)L * dst; uint32_t nz = 0;
                for (size_t i = 0; i < (size_t)wB * hB; i++) { const uint8_t* q = b + i * tf.bytes; bool z = true; for (uint32_t k = 0; k < tf.bytes; k++) if (q[k]) { z = false; break; } if (!z) nz++; }
                totNz += nz; tot += wB * hB;
                if (f.layers > 1 && st.size() < 700) { snprintf(t, sizeof t, "L%u:%u ", L, nz); st += t; }
                if (!mont.empty() && L < shown) {
                    uint32_t ox = (L % cols) * 1024, oy = (L / cols) * 1024;
                    for (uint32_t y = 0; y < hB; y++) for (uint32_t x = 0; x < wB; x++) {
                        const uint8_t* q = b + ((size_t)y * wB + x) * 8; uint8_t r0 = q[0], r1 = q[1], pal[8]; pal[0] = r0; pal[1] = r1;
                        if (r0 > r1) for (int i = 1; i < 7; i++) pal[1 + i] = (uint8_t)(((7 - i) * r0 + i * r1) / 7);
                        else { for (int i = 1; i < 5; i++) pal[1 + i] = (uint8_t)(((5 - i) * r0 + i * r1) / 5); pal[6] = 0; pal[7] = 255; }
                        uint64_t bits = 0; for (int i = 0; i < 6; i++) bits |= (uint64_t)q[2 + i] << (8 * i);
                        for (int i = 0; i < 16; i++) { uint32_t px = ox + x * 4 + (i & 3), py = oy + y * 4 + (i >> 2); if (px >= cols * 1024 || py >= rows * 1024) continue; uint8_t v = pal[(bits >> (3 * i)) & 7]; uint8_t* o = &mont[((size_t)py * cols * 1024 + px) * 4]; o[0] = o[1] = o[2] = v; o[3] = 255; }
                    }
                }
            }
            host_log("gpu: big texture at %08x (%ux%u, game format %u, %u layers): %u of %u blocks hold data%s%s", f.addr, f.w, f.h, f.fmtN, f.layers, totNz, tot, st.empty() ? "" : "; blocks with data per layer: ", st.c_str());
            if (!mont.empty() && nimg < 4) { nimg++; char nm[96]; snprintf(nm, sizeof nm, "screenshots/atlas_%08x_layers0to%u.png", f.addr, shown - 1); write_png_half(nm, mont.data(), cols * 1024, rows * 1024); zip_screenshots(); }
        }
    }
    if (f.fmtN == 1 && f.w == 45 && f.h == 45 && f.layers == 1 && !tf.astc && !rgba) {      // patch 355: the four letter masks (A B Y X, 45 x 45, one channel) of the X / Y / A / B button cluster on the world map menus are found by a fingerprint
        uint64_t hh = 0xcbf29ce484222325ull; for (size_t i = 0; i < (size_t)45 * 45; i++) hh = (hh ^ p[i]) * 0x100000001b3ull;
        static const uint64_t kLetter[4] = {0xe304a716f298e88dull, 0x71c02f14e36cf4d6ull, 0x927c8b8b214c38caull, 0x606c933364b54721ull};      // A, B, Y, X
        for (int r = 0; r < 4; r++) if (hh == kLetter[r]) {
            cluU = true; g_clu_key[r] = f.key; f.btnArr = true; btnEp = btn_epoch();      // the letters are remade when the Buttons option or the pad changes
            { static const int pos[4] = {0, 1, 3, 2};      // where the game draws each mask: A right (0), B bottom (1), Y left (3), X top (2)
              keyTint = btn_key_tint(1 + pos[r]); }      // the colour of the pad's button at that place, as for the round buttons in the text (0 when the game's own pictures are shown); it is the draw's own mask that carries it, so it stays right when the letters are exchanged
            if (btn_shown() == 2) cluster_ps_mask(p, r);      // PlayStation: A (right) becomes the circle, B (bottom) the cross, Y (left) the square, X (top) the triangle
            static int nl = 0; if (nl++ < 12) host_log("gpu: patch 355: the button cluster letter %c is picture %08x (showing %d: 0 game, 1 Xbox, 2 PlayStation)", "ABYX"[r], f.key, btn_shown());
        }
    }
    if ((first || g_force_dump) && !tf.astc && !rgba) tex_dump(f, tf, p);
    end_rendering();
    VkCommandBuffer cb = gfx_frame_cb();
    if (first) {
        VkImageCreateInfo ci = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        ci.imageType = VK_IMAGE_TYPE_2D; ci.format = tf.vk; ci.extent = {f.w, f.h, 1}; ci.mipLevels = 1; ci.arrayLayers = f.layers;
        ci.samples = VK_SAMPLE_COUNT_1_BIT; ci.tiling = VK_IMAGE_TILING_OPTIMAL; ci.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        ci.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        Img im; im.w = f.w; im.h = f.h; im.fmt = tf.vk; im.nvnFmt = f.fmtN; im.layers = f.layers; im.isArray = f.arr;
        if (vkCreateImage(C->dev, &ci, nullptr, &im.img) != VK_SUCCESS) return false;
        VkMemoryRequirements rq; vkGetImageMemoryRequirements(C->dev, im.img, &rq);
        VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO}; ai.allocationSize = rq.size; ai.memoryTypeIndex = find_mem(rq.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        if (ai.memoryTypeIndex == ~0u || vkAllocateMemory(C->dev, &ai, nullptr, &im.mem) != VK_SUCCESS) { g_alloc_fail++; vkDestroyImage(C->dev, im.img, nullptr); return false; }
        vkBindImageMemory(C->dev, im.img, im.mem, 0);
        VkImageViewCreateInfo vi = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        vi.image = im.img; vi.viewType = f.arr ? VK_IMAGE_VIEW_TYPE_2D_ARRAY : VK_IMAGE_VIEW_TYPE_2D; vi.format = tf.vk; vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, f.layers};
        if (vkCreateImageView(C->dev, &vi, nullptr, &im.view) != VK_SUCCESS) { vkDestroyImage(C->dev, im.img, nullptr); vkFreeMemory(C->dev, im.mem, nullptr); return false; }
        f.im = im;
    }
    image_barrier(cb, f.im, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
    VkBufferImageCopy bc = {}; bc.bufferOffset = off; bc.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, f.layers}; bc.imageExtent = {f.w, f.h, 1};
    vkCmdCopyBufferToImage(cb, slots[cur].buf, f.im.img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &bc);
    image_barrier(cb, f.im, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    f.im.drawn = true; f.im.isFile = true; f.btnEpoch = btnEp; f.im.tint = cluU ? 0u : keyTint; f.im.tintU = cluU ? keyTint : 0u;
    return true;
}
// The picture for a texture the game made from a file (a key from the texture pool), or null when we cannot show it yet.
Img* get_file_texture(uint32_t key) {
    auto it = g_filetex.find(key);
    if (it != g_filetex.end()) {
        FileTex& f = it->second;
        if (f.bad) return nullptr;
        if (g_dump_draw && f.ok && g_dumped_keys.insert(key).second) { g_force_dump = true; upload_file_texture(f, false); g_force_dump = false; }
        if (f.hadBad && f.ok && f.zlogs < 6 && g_frame_no % 180 == 0 && f.zFrame != g_frame_no) {     // does the memory of a half-empty texture fill in later?
            f.zlogs++; f.zFrame = g_frame_no; uint64_t nz = 0, tot = f.bytes / 4; for (uint64_t i = 0; i < tot; i++) { uint32_t w; memcpy(&w, M.base + f.addr + i * 4, 4); if (w) nz++; }
            host_log("gpu: frame %llu: texture at %08x (%ux%u) that had empty blocks: %llu of %llu words now have data", (unsigned long long)g_frame_no, f.addr, f.w, f.h, (unsigned long long)nz, (unsigned long long)tot);
        }
        if (f.ok && f.checked != g_frame_no) {     // patch 277: this used to stop 1200 frames after the texture was made, so when a level was entered again and the game wrote that level's pictures into the same memory we kept showing the old ones. Now it looks every frame, for as long as the texture is used.
            f.checked = g_frame_no;
            bool rd = M.readable(f.addr, f.bytes);
            const bool btnOld = rd && (f.rgba || f.btnArr) && f.btnEpoch != btn_epoch();      // patch 295: the Buttons option (or the pad) changed: paint the symbols again
            uint32_t sum = rd ? texture_checksum(f) : f.sum;
            bool full = rd && (g_frame_no + f.key) % 240 == 0;      // and every few seconds every word is compared too, since the quick look at 512 words can miss a change in one corner of a picture
            uint64_t fs = full ? texture_fullsum(f) : f.fsum;
            if ((sum != f.sum || (full && fs != f.fsum) || btnOld) && upload_file_texture(f, false)) {
                if (g_frame_no >= f.born + 1200) { static int nlate = 0; if (nlate++ < 80) host_log("gpu: patch 277: texture %08x (%ux%u at %08x) was rewritten by the game %llu frames after it was made: decoded again (frame %llu)", f.key, f.w, f.h, f.addr, (unsigned long long)(g_frame_no - f.born), (unsigned long long)g_frame_no); }
                f.sum = sum; f.fsum = rd ? texture_fullsum(f) : f.fsum; g_ft_redone++;
            }
            else if (rd && f.fsum == 0) f.fsum = fs ? fs : texture_fullsum(f);
            { uint32_t qa, qw, qh, qf, ql, qt, qs, qd; static int nmv = 0;      // does this texture number now describe a different picture (other address, size or format)?
              if (nmv < 30 && nvn_texture_storage(f.key, &qa, &qw, &qh, &qf, &ql, &qt, &qs, &qd) && (qa != f.addr || qw != f.w || qh != f.h || qf != f.fmtN)) { nmv++; host_log("gpu: patch 277: texture %08x now describes a different picture: was %ux%u format %u at %08x, now %ux%u format %u at %08x (frame %llu)", f.key, f.w, f.h, f.fmtN, f.addr, qw, qh, qf, qa, (unsigned long long)g_frame_no); } }
        }
        if (!f.ok) {                                                              // an earlier try ran out of upload room: try again
            if (!M.readable(f.addr, f.bytes)) return nullptr;
            if (upload_file_texture(f, true)) { f.ok = true; f.sum = texture_checksum(f); f.fsum = texture_fullsum(f); f.checked = g_frame_no; f.born = g_frame_no; g_ft_made++; g_ft_bytes += f.bytes; } else return nullptr;
        }
        return &f.im;
    }
    uint32_t addr, w, h, fmt, levels, target, stride, depth;
    if (!nvn_texture_storage(key, &addr, &w, &h, &fmt, &levels, &target, &stride, &depth)) return nullptr;
    FileTex f; f.key = key; f.addr = addr; f.w = w; f.h = h; f.fmtN = fmt;
    TexFmt tf;
    static int logged;
    f.arr = target == 4; f.layers = f.arr ? (depth ? depth : 1) : 1;
    if ((target != 1 && target != 4) || (target == 1 && depth > 1) || (f.arr && (levels > 1 || f.layers > 256)) || stride != 0 || !tex_format(fmt, &tf) || w == 0 || h == 0 || w > 8192 || h > 8192) {
        f.bad = true; g_ft_failed++; g_ft_bad_fmt[target != 1 ? 1000 + target : stride ? 2000 : fmt]++;
        static std::set<uint32_t> seenBad; if (seenBad.size() < 200 && seenBad.insert(key).second) host_log("gpu: texture %08x (%ux%u, game format %u, target %u, %u levels, stride %u) cannot be decoded yet [patch 254: every one is listed]", key, w, h, fmt, target, levels, stride); (void)logged;
        if (target == 1 && stride == 0 && w && h && w <= 8192 && h <= 8192 && addr) {      // patch 255: show what the unknown picture holds so its layout can be worked out
            static std::set<uint32_t> seenDump;
            if (seenDump.size() < 8 && seenDump.insert(key).second) {
                const uint8_t* q = M.base + addr; size_t n = (size_t)w * h * 4, nz = 0; for (size_t i = 0; i < n; i++) nz += q[i] != 0;
                char hx[200]; int o = 0; for (int i = 0; i < 48 && o < 190; i++) o += snprintf(hx + o, sizeof hx - o, "%02x%s", q[i], (i & 15) == 15 ? " | " : " ");
                host_log("gpu: texture %08x raw bytes (patch 255): %s; %zu of %zu bytes in the first w*h*4 are not zero", key, hx, nz, n);
            }
        }
        g_filetex[key] = f; return nullptr;
    }
    if (tf.bw > 1 && !tf.astc && !C->features.textureCompressionBC) { f.bad = true; g_filetex[key] = f; return nullptr; }
    uint32_t wB = (w + tf.bw - 1) / tf.bw, hB = (h + tf.bh - 1) / tf.bh;
    f.bh = choose_block_height(addr, wB, hB, tf.bytes); f.layerBytes = source_bytes(wB, hB, tf.bytes, f.bh); f.bytes = f.layerBytes * f.layers;
    if (f.bytes > (64u << 20) || !M.readable(addr, f.bytes)) { if (logged++ < 40) host_log("gpu: texture %08x (%ux%u, format %u): its memory at %08x (%u bytes) cannot be read", key, w, h, fmt, addr, f.bytes); f.bad = true; g_filetex[key] = f; return nullptr; }
    FileTex& slot = (g_filetex[key] = f);
    if (!upload_file_texture(slot, true)) return nullptr;       // ok stays false: tried again next time
    slot.ok = true; slot.sum = texture_checksum(slot); slot.fsum = texture_fullsum(slot); slot.checked = g_frame_no; slot.born = g_frame_no; g_ft_made++; g_ft_bytes += slot.bytes;
    if (logged++ < 150) host_log("gpu: texture %08x: %ux%u, game format %u (Vulkan %d), %u levels, at %08x, block height %u -> decoded %u bytes", key, w, h, fmt, (int)tf.vk, levels, addr, slot.bh, slot.bytes);
    return &slot.im;
}


// nvnTextureWriteTexels: the game writes picture data into a texture (instead of the picture being in the file). The data is rows of texels
// (or of compressed blocks); it goes into the texture's own memory in the block-linear layout, and the picture is uploaded again the next time it is sampled.
bool write_texels_impl(uint32_t key, int32_t rx, int32_t ry, int32_t rz, int32_t rw, int32_t rh, int32_t rd, uint32_t dataAddr, int32_t rowStride, int32_t imgStride) {
    uint32_t addr, w, h, fmt, levels, target, stride, depth;
    if (!key || !nvn_texture_storage(key, &addr, &w, &h, &fmt, &levels, &target, &stride, &depth)) return false;
    TexFmt tf; if (!tex_format(fmt, &tf) || stride != 0 || rw <= 0 || rh <= 0 || rx < 0 || ry < 0) return false;
    uint32_t wB = (w + tf.bw - 1) / tf.bw, hB = (h + tf.bh - 1) / tf.bh, bh = default_block_height(hB), gw = gobs_wide(wB, tf.bytes);
    uint32_t layerBytes = source_bytes(wB, hB, tf.bytes, bh);
    uint32_t bx0 = rx / tf.bw, by0 = ry / tf.bh, nbx = (rw + tf.bw - 1) / tf.bw, nby = (rh + tf.bh - 1) / tf.bh;
    int32_t rowBytes = rowStride > 0 ? rowStride : (int32_t)(nbx * tf.bytes);
    uint32_t layers = target == 4 ? (depth ? depth : 1) : 1; if (target != 4 && target != 1) return false;
    int32_t imgBytes = imgStride > 0 ? imgStride : rowBytes * (int32_t)nby;
    int32_t nz = target == 4 ? (rd > 0 ? rd : 1) : 1;
    uint32_t done = 0;
    for (int32_t zz = 0; zz < nz; zz++) {
        uint32_t layer = (target == 4 ? (uint32_t)(rz + zz) : 0); if (layer >= layers) break;
        uint32_t base = addr + layer * layerBytes;
        for (uint32_t by = 0; by < nby; by++) {
            uint32_t y = by0 + by; if (y >= hB) break;
            uint32_t rowBase = (y / (8 * bh)) * bh * 512 * gw + ((y % (8 * bh)) / 8) * 512;
            for (uint32_t bx = 0; bx < nbx; bx++) {
                uint32_t x = bx0 + bx; if (x >= wB) break;
                uint32_t xb = x * tf.bytes, dst = base + rowBase + (xb / 64) * bh * 512 + gob_offset(xb, y);
                uint32_t src = dataAddr + (uint32_t)zz * (uint32_t)imgBytes + by * (uint32_t)rowBytes + bx * tf.bytes;
                if (!recomp_readable(src, tf.bytes) || !recomp_readable(dst, tf.bytes)) continue;      // (the GPU backend's own memory accessor may not be set up yet: the game writes texels early)
                memcpy(HP(dst), HP(src), tf.bytes); done++;
            }
        }
    }
    auto it = g_filetex.find(key);
    if (it != g_filetex.end()) { it->second.sum ^= 0x9e3779b9u; it->second.born = g_frame_no; it->second.checked = 0; }   // look at the memory again at the next use
    { static int nb; if (nb++ < 600) host_log("gpu: texel write (frame %llu): texture %08x (%ux%u, format %u) region x %d y %d size %dx%d -> %u blocks", (unsigned long long)g_frame_no, key, w, h, fmt, rx, ry, rw, rh, done); }
    static int n; if (n++ < 30) host_log("gpu: nvnTextureWriteTexels: texture %08x (%ux%u, format %u): region x %d y %d z %d size %dx%dx%d from %08x (row stride %d) -> %u blocks written", key, w, h, fmt, rx, ry, rz, rw, rh, rd, dataAddr, rowStride, done);
    return true;
}

// ---- rendering state ------------------------------------------------------------------------
void mip_copy(Img& small, uint32_t parentId, uint32_t level);
void end_rendering() {
    if (S.rendering) { vkCmdEndRendering(gfx_frame_cb()); S.rendering = false; if (S.nrt && S.colorImg[0] && S.rt[0].level > 0) mip_copy(*S.colorImg[0], S.rt[0].parent, S.rt[0].level); if (g_diag_on && S.nrt && S.colorImg[0]) pc_capture(S.colorImg[0], S.rt[0].id, g_pass_draws); if (g_f6_frame == g_frame_no && S.nrt && S.colorImg[0]) f6_capture(S.colorImg[0], S.rt[0].id); if (g_lp_on && S.nrt && S.colorImg[0]) lp_capture(S.colorImg[0], S.rt[0].id); if (S.nrt && S.colorImg[0] && g_pass_draws) preview_update(S.colorImg[0], S.rt[0].id); }
}
// patch 215: the block atlas (2048x512) is a render target on the console, but the game's own processor also fills its memory with the pictures that never change
// (the used block, the ground tiles ...). Our atlas is a separate image that only gets what the draws paint, so the memory is copied into it first (and again when it changes);
// the animated tiles are drawn over it every frame as before.
uint32_t g_atlas_sum = 0; uint64_t g_atlas_last = ~0ull; bool g_atlas_done = false; VkImage g_atlas_img = VK_NULL_HANDLE;
// patch 253: the game makes a NEW block atlas (a new picture id) for each level, so it is recognised by what it is (2048x512, 8 bits per channel), not by the id it had in level 1-1 (0xe0000519)
static inline bool is_atlas_ref(const GpuImageRef& r) { return r.w == 2048 && r.h == 512 && r.fmt == 37; }
void atlas_base_sync(Img& rt, uint32_t atlasId) {
    if (rt.w != 2048 || rt.h != 512 || rt.fmt != VK_FORMAT_R8G8B8A8_UNORM) return;
    bool renewed = rt.fresh || rt.img != g_atlas_img;     // a new image (the old one was freed and made again) has to be filled again whatever the memory says
    if (!renewed && g_atlas_last != ~0ull && g_frame_no >= g_atlas_last && g_frame_no < g_atlas_last + 30) return;
    g_atlas_last = g_frame_no;
    uint32_t aa, aw, ah, af, al, at, as, ad;
    if (!nvn_texture_storage(atlasId, &aa, &aw, &ah, &af, &al, &at, &as, &ad) || aw != 2048 || ah != 512 || as != 0 || !M.readable(aa, 2048 * 512 * 4)) return;
    uint32_t sum = 2166136261u, nz = 0; const uint32_t* mw = (const uint32_t*)(M.base + aa);
    for (uint32_t i = 0; i < 2048 * 512; i += 8) { sum = (sum ^ mw[i]) * 16777619u; if (mw[i]) nz++; }
    if (nz < 20000) return;                                   // the game has not filled it in yet
    if (!renewed && g_atlas_done && sum == g_atlas_sum) return;
    uint32_t off; uint8_t* p; if (!up_alloc(2048 * 512 * 4, 16, &off, &p)) return;
    uint32_t bhh = choose_block_height(aa, 2048, 512, 4), gw = gobs_wide(2048, 4);
    for (uint32_t y = 0; y < 512; y++) {
        uint32_t rowBase = (y / (8 * bhh)) * bhh * 512 * gw + ((y % (8 * bhh)) / 8) * 512;
        for (uint32_t x = 0; x < 2048; x++) { uint32_t xb = x * 4; memcpy(p + ((size_t)y * 2048 + x) * 4, M.base + aa + rowBase + (xb / 64) * bhh * 512 + gob_offset(xb, y), 4); }
    }
    VkCommandBuffer cb = gfx_frame_cb();
    image_barrier(cb, rt, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
    VkBufferImageCopy bc = {}; bc.bufferOffset = off; bc.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}; bc.imageExtent = {2048, 512, 1};
    vkCmdCopyBufferToImage(cb, slots[cur].buf, rt.img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &bc);
    rt.fresh = false; rt.drawn = true; g_atlas_sum = sum; g_atlas_done = true; g_atlas_img = rt.img;
    static int nlog; if (nlog++ < 12) host_log("gpu: patch 215: the block atlas %08x was filled from the game's memory at %08x (frame %llu, %u sampled words with data%s)", atlasId, aa, (unsigned long long)g_frame_no, nz, renewed ? ", new image" : "");
}
// patch 306: the smaller levels of a render-scale picture (a plain 2:1 average each), made just before a pass that draws it into a smaller picture reads it - the game's own blur and
// half-size passes expect to take a 1280x720 picture, and reading a picture several times bigger with a few taps would skip most of its pixels (noise and smears).
void build_mips(Img& im) {
    end_rendering();
    VkCommandBuffer cb = gfx_frame_cb();
    image_barrier(cb, im, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);      // every level, drawn level 0 included, is now a copy source
    auto level_to = [&](uint32_t level, VkImageLayout from, VkImageLayout to, VkAccessFlags2 srcA, VkAccessFlags2 dstA) {
        VkImageMemoryBarrier2 b = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
        b.srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT; b.srcAccessMask = srcA; b.dstStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT; b.dstAccessMask = dstA;
        b.oldLayout = from; b.newLayout = to; b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED; b.image = im.img;
        b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, level, 1, 0, 1};
        VkDependencyInfo d = {VK_STRUCTURE_TYPE_DEPENDENCY_INFO}; d.imageMemoryBarrierCount = 1; d.pImageMemoryBarriers = &b; vkCmdPipelineBarrier2(cb, &d);
    };
    for (uint32_t l = 1; l < im.mips; l++) {
        level_to(l, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_ACCESS_2_TRANSFER_READ_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
        VkImageBlit b = {};
        b.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, l - 1, 0, 1}; b.srcOffsets[1] = {(int32_t)std::max(1u, im.w >> (l - 1)), (int32_t)std::max(1u, im.h >> (l - 1)), 1};
        b.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, l, 0, 1}; b.dstOffsets[1] = {(int32_t)std::max(1u, im.w >> l), (int32_t)std::max(1u, im.h >> l), 1};
        vkCmdBlitImage(cb, im.img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, im.img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &b, VK_FILTER_LINEAR);
        level_to(l, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
    }
    im.mipDirty = false;
    static int nm; if (nm++ < 5) host_log("gpu: patch 306: smaller levels made for a %ux%u render-scale picture (%u levels)", im.w, im.h, im.mips);
}
bool begin_rendering() {
    if (S.rendering) return true;
    VkCommandBuffer cb = gfx_frame_cb();
    VkRenderingAttachmentInfo ca[4] = {}; VkRenderingAttachmentInfo da = {VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    uint32_t w = 0, h = 0;
    S.depthImg = nullptr;
    for (uint32_t i = 0; i < S.nrt && i < 4; i++) {
        Img* im = get_image(S.rt[i]); S.colorImg[i] = im;
        if (!im) return false;
        if (i == 0 && is_atlas_ref(S.rt[0])) atlas_base_sync(*im, S.rt[0].id);
        image_barrier(cb, *im, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
        ca[i].sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO; ca[i].imageView = im->view; ca[i].imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        ca[i].loadOp = im->fresh ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD; ca[i].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        ca[i].clearValue.color = {{0, 0, 0, 0}}; im->fresh = false; im->drawn = true; if (im->k > 1) im->mipDirty = true;
        w = im->w; h = im->h;
    }
    if (S.rt[4].id) {
        Img* im = get_image(S.rt[4]); S.depthImg = im;
        if (im) {
            image_barrier(cb, *im, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT, VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT);
            da.imageView = im->view; da.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
            da.loadOp = im->fresh ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD; da.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
            da.clearValue.depthStencil = {1.0f, 0}; im->fresh = false; im->drawn = true;
            if (!w) { w = im->w; h = im->h; }
        }
    }
    if (!w) return false;
    VkRenderingInfo ri = {VK_STRUCTURE_TYPE_RENDERING_INFO};
    ri.renderArea = {{0, 0}, {w, h}}; ri.layerCount = 1; ri.colorAttachmentCount = S.nrt; ri.pColorAttachments = ca;
    if (S.depthImg) { ri.pDepthAttachment = &da; if (S.depthImg->fmt == VK_FORMAT_D32_SFLOAT_S8_UINT) ri.pStencilAttachment = &da; }
    vkCmdBeginRendering(cb, &ri);
    S.rendering = true; g_pass_draws = 0; g_pass_no++;
    return true;
}

// patch 149: the game draws a blur pyramid into the smaller mip levels of one texture. Each level is drawn as a small picture of its own
// and copied into its level of the parent texture (which keeps a full mip chain) when the pass ends.
void mip_copy(Img& small, uint32_t parentId, uint32_t level) {
    auto it = g_imgs.find(parentId); if (it == g_imgs.end() || it->second.mips <= level || it->second.fmt != small.fmt) { static int n; if (n++ < 6) host_log("gpu: a draw into mip level %u of %08x: the texture has no such level, the picture is dropped", level, parentId); return; }
    Img& par = it->second; VkCommandBuffer cb = gfx_frame_cb();
    image_barrier(cb, small, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
    image_barrier(cb, par, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
    VkImageCopy rg = {}; rg.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}; rg.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, level, 0, 1}; rg.extent = {small.w, small.h, 1};
    vkCmdCopyImage(cb, small.img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, par.img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &rg);
    image_barrier(cb, par, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    par.drawn = true; par.fresh = false;
}

// A draw that reads the very picture it is drawing into (a blur or a glow pass): Vulkan forbids that, so the picture is copied first and the copy is read.
std::map<uint32_t, Img> g_fb_copies; uint64_t g_fb_made = 0;
Img* feedback_copy(Img& src, uint32_t key) {
    if (src.layers > 1) return nullptr;
    Img& c = g_fb_copies[key];
    if (!c.img || c.w != src.w || c.h != src.h || c.fmt != src.fmt) {
        if (c.img) { vkDeviceWaitIdle(C->dev); vkDestroyImageView(C->dev, c.view, nullptr); for (auto& sv : c.swzViews) vkDestroyImageView(C->dev, sv.second, nullptr); vkDestroyImage(C->dev, c.img, nullptr); vkFreeMemory(C->dev, c.mem, nullptr); c = Img(); }
        c.w = src.w; c.h = src.h; c.gw = src.gw; c.gh = src.gh; c.k = src.k; c.fmt = src.fmt; c.nvnFmt = src.nvnFmt; c.depth = src.depth;
        VkImageCreateInfo ci = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        ci.imageType = VK_IMAGE_TYPE_2D; ci.format = c.fmt; ci.extent = {c.w, c.h, 1}; ci.mipLevels = 1; ci.arrayLayers = 1; ci.samples = VK_SAMPLE_COUNT_1_BIT;
        ci.tiling = VK_IMAGE_TILING_OPTIMAL; ci.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED; ci.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        if (vkCreateImage(C->dev, &ci, nullptr, &c.img) != VK_SUCCESS) { c = Img(); return nullptr; }
        VkMemoryRequirements rq; vkGetImageMemoryRequirements(C->dev, c.img, &rq);
        VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO}; ai.allocationSize = rq.size; ai.memoryTypeIndex = find_mem(rq.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        if (ai.memoryTypeIndex == ~0u || vkAllocateMemory(C->dev, &ai, nullptr, &c.mem) != VK_SUCCESS) { vkDestroyImage(C->dev, c.img, nullptr); c = Img(); return nullptr; }
        vkBindImageMemory(C->dev, c.img, c.mem, 0);
        VkImageViewCreateInfo vi = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        vi.image = c.img; vi.viewType = VK_IMAGE_VIEW_TYPE_2D; vi.format = c.fmt; vi.subresourceRange = {c.depth ? (VkImageAspectFlags)VK_IMAGE_ASPECT_DEPTH_BIT : (VkImageAspectFlags)VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        if (vkCreateImageView(C->dev, &vi, nullptr, &c.view) != VK_SUCCESS) { vkDestroyImage(C->dev, c.img, nullptr); vkFreeMemory(C->dev, c.mem, nullptr); c = Img(); return nullptr; }
        if (c.depth) c.sampView = c.view;
        host_log("gpu: feedback copy made for %08x (%ux%u)", key, c.w, c.h);
    }
    end_rendering();
    VkCommandBuffer cb = gfx_frame_cb();
    image_barrier(cb, src, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
    image_barrier(cb, c, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
    VkImageCopy rg = {}; rg.srcSubresource = {c.depth ? (VkImageAspectFlags)VK_IMAGE_ASPECT_DEPTH_BIT : (VkImageAspectFlags)VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}; rg.dstSubresource = rg.srcSubresource; rg.extent = {c.w, c.h, 1};
    vkCmdCopyImage(cb, src.img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, c.img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &rg);
    image_barrier(cb, c, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    c.drawn = true; c.fresh = false; g_fb_made++;
    return &c;
}

// ---- drawing -------------------------------------------------------------------------------------
// The shader names a texture by its hardware slot: 8, 10, 12, 14... are the game's texture bindings 0, 1, 2, 3...
inline uint32_t tex_binding(uint32_t slot) { return slot >= 8 ? (slot - 8) / 2 : slot; }
uint32_t index_size(uint32_t t) { return t == 0 ? 1 : t == 1 ? 2 : 4; }
// kept out of draw(): that function is so large that the compiler crashes on it, so as little as possible is written inside it
// patch 355: the X / Y / A / B cluster at the bottom right of the world map menus is drawn as a picture of two pills plus four letter masks (A right, B bottom, Y left, X top: the Switch layout).
// With Xbox pictures chosen the letters are exchanged in pairs (A <-> B, X <-> Y), which gives the Xbox layout: Y top, X left, B right, A bottom.
Img* cluster_letter(Img* si) {
    if (!si || !si->isFile || si->w != 45 || si->h != 45 || btn_shown() != 1) return si;
    static const int partner[4] = {1, 0, 3, 2};
    for (int r = 0; r < 4; r++) if (g_clu_key[r]) { auto it = g_filetex.find(g_clu_key[r]); if (it != g_filetex.end() && &it->second.im == si) { Img* o = get_file_texture(g_clu_key[partner[r]]); return o ? o : si; } }
    return si;
}
__attribute__((noinline)) VkSampler sampler_for(uint32_t packed, bool compare, const Img* si, uint32_t count) {
    // patch 190: the map's path pieces read a thin ramp (8 wide, 64 high, two-channel) that says how far each path has been drawn in; it must not wrap, or the end of a piece reads the start of the ramp and shows a half-drawn band across the path
    if (si && si->isFile && si->w <= 16 && si->h >= 32) { if (!(packed & 0x80000000u)) packed = 0x80000000u | 0x11; packed = (packed & ~0xFFF00u); }      /* patch 321: patch 316 let the 8x128 water crown ramp repeat; its scroll offset then wrapped the top rim onto the black end and the crown's top vanished, so every thin ramp clamps again; patch 195: plain clamp-to-edge, so a revealed path keeps the lit end of the ramp past the edge */      // patch 192: along the ramp, outside it reads as nothing (border), so a piece whose ramp position is past either end stays undrawn instead of showing the end value
    // patch 376: the world 8 map's reveal pictures come through the game's never-registered sampler slot 0, which repeats here. They are the same kind of thing as the thin ramps above and the fade masks of patches 322 and 349: a piece the game has not revealed yet reads a position outside the picture, and repeating wrapped that onto the visible part, so the curved steps, the rock column, the chain and the path stubs were drawn although the game keeps them hidden. Clamp them.
    if (si && si->isFile && !(packed & 0x80000000u) && ((si->w == 8 && si->h == 8 && si->fmt == VK_FORMAT_BC4_UNORM_BLOCK) || (si->w == 64 && si->h == 64 && si->fmt == VK_FORMAT_BC5_UNORM_BLOCK))) {
        packed = 0x80000011u; static int n376; if (n376++ < 4) host_log("gpu: patch 376: a %ux%u reveal picture on the unregistered sampler slot is clamped instead of repeated", si->w, si->h); }
    // patch 379: the characters' lighting ramp (a 128x32 one-channel picture the game reads to turn "how much a surface faces a light" into a brightness) is read through the game's all-default sampler (wrap 7 7 7, trilinear), which patch 145 reads as repeat for the tiling world pictures. A ramp must not wrap: where a surface faces a light head-on the lookup reaches the ramp's far edge, repeat blended in the dark near end, and every lighting picture got a dark dot (about 4 texels wide) at each light's direction. Any model whose bumps or creases turned through that direction showed black speckles. It clamps like the thin ramps of patch 190.
    if (si && si->isFile && (packed & 0x80000000u) && si->w == 128 && si->h == 32 && si->fmt == VK_FORMAT_R8_UNORM) {
        packed = 0x80000015u; static int n379; if (n379++ < 2) host_log("gpu: patch 379: the 128x32 lighting ramp is clamped at its edges instead of repeated (it put a dark dot in every lighting picture, seen as black speckles on the characters)"); }
    bool meshDraw = si && si->isFile && count > 12;
    if (meshDraw && si->w == 64 && si->h == 64 && count <= 300 && (packed >> 8 & 15) == 7 && (packed >> 12 & 15) == 7 && (packed >> 16 & 15) == 1) meshDraw = false;      // patch 222: the emblem on the end-of-level flag (a 64x64 picture on a small model, sampler wrap 7 7 1) must not repeat: it drew the face several times
    if (meshDraw && si->w == 256 && si->h == 64 && (packed >> 8 & 15) == 7 && (packed >> 12 & 15) == 7 && (packed >> 16 & 15) == 1) meshDraw = false;      // patch 262: the thin wisps in the sky are one lens-shaped piece each (256x64 picture, white with a see-through outline); repeating it drew the lens again past its edges as dashed white lines, so it clamps
    if (meshDraw && si->w >= 1024 && (packed & 0xFFFFFu) == 0x17113u) meshDraw = false;      // patch 268: the two big sky cloud layers (wrap repeat across, 7 down): repeating down wrapped each layer's black bottom edge onto its top edge and drew a thin dashed line there, so down it clamps
    if (meshDraw && si->w == 64 && si->h == 64 && (packed & 0xFFFFFu) == 0x17111u) meshDraw = false;      // patch 322: the water crown's fade mask (64x64, wrap repeat across, 7 down): its scroll offset is a whole 1.0 down, so repeating read the mask's opaque top rows over the crown's top and cut it into scallops; down it clamps (the mask's bottom is clear), like the cloud layers
    if (meshDraw && si->w == 64 && si->h == 64 && (packed & 0xFFFFFu) == 0x77113u) meshDraw = false;      // patch 349: the water spout caps (the three dome pieces on the world 3 water map) read two copies of the 64x64 crown fade mask, scrolled by a per-spout offset, with wrap repeat across and 7 down: the scroll takes the lookup past the bottom edge at the middle of the cap, and repeating wrapped it onto the mask's dark top rows, so the middle was cut out as a blue hole; down it clamps (the mask's bottom is opaque), the same as patch 322 does for the crown
    return get_sampler(packed, compare, si && !si->isFile && si->fmt == VK_FORMAT_B10G11R11_UFLOAT_PACK32, meshDraw);
}

// clang 23.1.7 crashes while optimising this very large function (a different pass each time), so it is compiled without optimisation
__attribute__((optnone, noinline)) void draw(const GpuCmd& c, bool indexed) {
    uint32_t mode = c.u[0];
    uint32_t count = indexed ? c.u[2] : c.u[2];
    uint32_t instances = (uint32_t)c.f[0]; if (!instances) instances = 1;
    uint32_t baseInstance = indexed ? c.u[5] : c.u[4];
    int32_t baseVertex = indexed ? (int32_t)c.u[4] : 0;
    uint32_t first = indexed ? 0 : c.u[1];
    if (!count || mode == 2 || mode > 9) { SKIP(0); }
    // The game's blur effect (patch 178): it draws a full-screen triangle into the top-left corner of one picture, at half, then a quarter of its size, reading that same picture.
    // On the Switch those corners are smaller levels of the picture; here they would be the same picture's top-left corner and would show up in the scene when it is laid over it (the nested image).
    // These draws only feed the soft background haze, so they are left out and the haze reads the full-size picture instead.
    if (count == 3 && S.nrt == 1 && S.vp[0] == 0 && S.vp[1] == 0 && S.rt[0].w >= 320 && S.rt[0].h >= 180) {
        const uint32_t tw = S.rt[0].w, th = S.rt[0].h;
        for (uint32_t k = 1; k <= 3; k++)
            if ((uint32_t)S.vp[2] == (tw >> k) && (uint32_t)S.vp[3] == (th >> k)) {
                static std::set<uint32_t> said; if (said.insert(S.rt[0].id).second) host_log("gpu: blur pyramid: draws of %ux%u (1/%u size) into the corner of %08x (%ux%u) are left out so they do not show up in the scene", (uint32_t)S.vp[2], (uint32_t)S.vp[3], 1u << k, S.rt[0].id, tw, th);
                SKIP(0);
            }
    }
    g_dump_draw = (false && S.nrt && is_atlas_ref(S.rt[0]) && count == 6 && g_frame_no < 3000) || (g_trace_on && S.nrt && S.rt[0].w == 1280 && S.rt[0].h == 720) ||   /* patch 261: while a frame is being traced (F6), every picture the scene draws are written out */ (S.fs == 0x9b912700u && (count == 537 || count == 249 || count == 1038)) || (S.fs == 0x9b919888u && count == 585)
        || (g_trace_on && ((!S.blend.enable && S.nrt && S.rt[0].w == 1280 && S.rt[0].h == 720 && count >= 30 && count <= 2000) || S.vs == 0xbaccd7a8u));   // patch 197: in a traced frame the pictures of the level objects' textures are written too (the blocks' atlas)
    if (S.nrt && S.rt[0].w == 1280 && S.rt[0].h == 720 && (g_sw_collect || g_sw_hide)) {
        const uint64_t key = ((uint64_t)S.vs * 1000003ull) ^ ((uint64_t)S.fs << 20) ^ ((uint64_t)count * 7919ull) ^ ((uint64_t)instances << 44);
        if (g_sw_collect && sw_wanted((uint32_t)S.fs, count) && g_sw_seen.insert(key).second) g_sw_kinds.push_back({key, (uint32_t)S.vs, (uint32_t)S.fs, count, instances});
        if (g_sw_hide && key == g_sw_hide) SKIP(0);
    }
    auto tSh = std::chrono::steady_clock::now();
    ShaderMod* vs = get_shader(S.vs); ShaderMod* fs = get_shader(S.fs);
    g_prof_shader_ms += prof_since(tSh);
    if (!vs || !fs) { static int ns307; if (g_trace_on || ns307++ < 30) host_log("gpu: patch 307: draw skipped, no translated shader: vertex %08x%s fragment %08x%s, into %08x (%ux%u), %u indices", S.vs, vs ? "" : " (missing)", S.fs, fs ? "" : " (missing)", S.rt[0].id, S.rt[0].w, S.rt[0].h, count); SKIP(1); }
    if (S.nrt && S.rt[0].w == 1280 && S.rt[0].h == 720) g_big_draws++;      // patch 225: only the 1280x720 scene pictures count (the last copy into the big output picture does not)
    if ((g_glow_var == 2 && S.fs == 0x90b0f800u) || (g_glow_var == 3 && S.fs == 0x90b510b0u) || (g_shine_off && S.fs == 0x90b62700u)) { SKIP(1); }
    // textures that are really render targets drawn earlier: move them to the sampling layout before the pass starts
    Img* sampled[2][TEX_BINDINGS] = {};
    {
        ShaderMod* sm[2] = {vs, fs};
        for (int stage = 0; stage < 2; stage++) for (uint32_t t = 0; t < TEX_BINDINGS; t++) if (sm[stage]->sh.tex >> t & 1) {
            uint32_t h = S.tex[stage][tex_binding(t)], tex = S.texObj[stage][tex_binding(t)] ? S.texObj[stage][tex_binding(t)] : nvn_pool_texture(h & 0xfffff);
            g_tex_q++; if (!h) g_tex_zero++;
            { static uint64_t changed = 0; uint32_t now = nvn_pool_texture(h & 0xfffff), was = S.texObj[stage][tex_binding(t)]; if (h && was && now != was) { changed++; if (changed <= 12 || changed % 5000 == 0) host_log("gpu: texture slot %u was re-registered between the bind and the draw: the game bound %08x, the slot now holds %08x (%llu draws like this so far)", h & 0xfffff, was, now, (unsigned long long)changed); } }
            if (h) { static int n; if (n++ < 12) host_log("gpu: sampling lookup: stage %d binding %u handle %08x -> pool id %u -> object %08x", stage, t, h, h & 0xfffff, tex); }
            if (!tex) { static std::set<uint64_t> seen3; static int nl3 = 0; if (nl3 < 60 && seen3.insert(((uint64_t)h << 8) | (uint64_t)(stage * 16 + t) | ((uint64_t)S.fs << 40)).second) { nl3++; host_log("gpu: white stand-in: a draw into %08x (%ux%u), shaders %08x %08x, stage %d slot %u: handle %08x (pool id %u) holds no texture", S.rt[0].id, S.rt[0].w, S.rt[0].h, S.vs, S.fs, stage, t, h, h & 0xfffff); } continue; }
            g_tex_pool++;
            auto it = g_imgs.find(tex);
            if (it == g_imgs.end()) { Img* ft = get_file_texture(tex); if (ft) { sampled[stage][t] = ft; continue; } }
            if (it == g_imgs.end() || !it->second.drawn || (it->second.depth && !it->second.sampView)) { if (g_diag_on && g_chain_n < 160 && (uint64_t)S.rt[0].w * S.rt[0].h >= 150000 && g_chain_seen.insert(((uint64_t)S.rt[0].id << 32) | tex | 0x80000000ull).second) { g_chain_n++; host_log("gpu: diag chain: draws into %08x read the image %08x which is %s", S.rt[0].id, tex, it == g_imgs.end() ? "not known (a file texture, not decoded yet, or freed)" : it->second.depth ? "a depth image" : "known but never drawn into"); } { static std::set<uint64_t> seen; static int nl = 0; uint32_t sw = 0, sh = 0; const char* why = it == g_imgs.end() ? "not a known image and not a decodable file texture" : it->second.depth ? "a depth image" : "a render target that was never drawn into";
                if (it != g_imgs.end()) { sw = it->second.w; sh = it->second.h; } else { auto ff = g_filetex.find(tex); if (ff != g_filetex.end()) { sw = ff->second.w; sh = ff->second.h; why = ff->second.bad ? "a file texture that cannot be decoded" : "a file texture that is not ready"; } }
                if (nl < 80 && seen.insert(((uint64_t)tex << 8) | (uint64_t)(stage * 16 + t)).second) { nl++; host_log("gpu: white stand-in: a draw into %08x (%ux%u), shaders %08x %08x, stage %d slot %u samples texture %08x (%ux%u): %s", S.rt[0].id, S.rt[0].w, S.rt[0].h, S.vs, S.fs, stage, t, tex, sw, sh, why); } }
            continue; }
            g_tex_img++;
            bool isTarget = false; for (uint32_t k = 0; k < S.nrt && k < 4; k++) if (S.rt[k].id == tex) isTarget = true;
            if (S.rt[4].id == tex) isTarget = true;
            if (isTarget) { static std::set<uint64_t> seen2; static int nl2 = 0; if (nl2 < 40 && seen2.insert(((uint64_t)tex << 8) | (uint64_t)(stage * 16 + t)).second) { nl2++; host_log("gpu: feedback: a draw into %08x (%ux%u), shaders %08x %08x, stage %d slot %u samples texture %08x which is also being drawn into: a copy is read instead", S.rt[0].id, S.rt[0].w, S.rt[0].h, S.vs, S.fs, stage, t, tex); } { auto fit = g_imgs.find(tex); if (fit != g_imgs.end()) { Img* fc = feedback_copy(fit->second, tex); if (fc) { sampled[stage][t] = fc; g_prof_rt_samples++; continue; } } } continue; }                       // reading what is being drawn into is not allowed: keep the white stand-in
            Img* im = &it->second;
            if (im->k > 1 && im->mips > 1 && !isTarget && stage == 1 && S.nrt && S.rt[0].w < im->gw && (im->mipDirty || im->layout != VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)) { if (im->mipDirty) build_mips(*im); }      // patch 306: this pass draws smaller than the picture it reads
            if (im->layout != VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL) {
                end_rendering();
                image_barrier(gfx_frame_cb(), *im, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
            }
            sampled[stage][t] = im;
            if (g_diag_on && g_chain_n < 160 && (uint64_t)S.rt[0].w * S.rt[0].h >= 150000 && g_chain_seen.insert(((uint64_t)S.rt[0].id << 32) | tex).second) { g_chain_n++; host_log("gpu: diag chain: draws into %08x (%ux%u) read the image %08x (%ux%u)", S.rt[0].id, S.rt[0].w, S.rt[0].h, tex, im->w, im->h); }
            if (stage == 1 && S.nrt && S.rt[0].id == g_display) g_blit_src = tex;
            g_prof_rt_samples++;
        }
    }
    if (S.nrt && is_atlas_ref(S.rt[0]) && count == 6 && instances == 1) {   // patch 205: every new tile that is drawn into the block atlas is logged once (where it lands and which picture it is cut from), so the moment a used-block tile is first drawn shows up in an ordinary log
        uint32_t key = 0; for (uint32_t t = 0; t < TEX_BINDINGS && !key; t++) if (fs->sh.tex >> t & 1) { uint32_t h = S.tex[1][tex_binding(t)]; key = S.texObj[1][tex_binding(t)] ? S.texObj[1][tex_binding(t)] : nvn_pool_texture(h & 0xfffff); }
        float uf[32] = {}; if (S.ubo[0][0].addr && M.readable(S.ubo[0][0].addr, 128)) memcpy(uf, M.base + S.ubo[0][0].addr, 128);
        static std::set<std::string> seenTiles; char kb[200]; snprintf(kb, sizeof kb, "src %08x x %.4f y %.4f w %.4f h %.4f vs %08x", key, uf[7], uf[11], uf[4], uf[9], S.vs);
        if (seenTiles.insert(kb).second && seenTiles.size() < 400) host_log("gpu: atlas tile: %s (frame %llu)", kb, (unsigned long long)g_frame_no);
        { static int nu; if (nu++ < 40) { char ub[700]; int k = 0; for (int i = 0; i < 24; i++) k += snprintf(ub + k, sizeof ub - k, "%g ", uf[i]); host_log("gpu: atlas draw %d: src %08x viewport %d %d %d %d uniform0: %s", nu, key, S.vp[0], S.vp[1], S.vp[2], S.vp[3], ub); } }
    }
    if (S.nrt && is_atlas_ref(S.rt[0])) {   // patch 210: ANY draw into the block atlas (whatever its size) is logged the first time its shaders / size / pictures are seen, with the frame number, so a tile that is only drawn once (at the moment of a hit) shows up
        std::string kt; char tb[120]; snprintf(tb, sizeof tb, "vs %08x fs %08x count %u inst %u mode %u tex", S.vs, S.fs, count, instances, (unsigned)0); kt = tb;
        for (int stg = 0; stg < 2; stg++) for (uint32_t t = 0; t < TEX_BINDINGS; t++) if ((stg ? fs : vs)->sh.tex >> t & 1) { uint32_t h = S.tex[stg][tex_binding(t)], k = S.texObj[stg][tex_binding(t)] ? S.texObj[stg][tex_binding(t)] : nvn_pool_texture(h & 0xfffff); snprintf(tb, sizeof tb, " %08x", k); kt += tb; }
        if (count == 1164) {   // patch 211: is the uniform block of the bake draws sane? if not: where is it and which inline updates touched it
            uint32_t ua = S.ubo[0][1].addr, us = S.ubo[0][1].size; static int nb; bool bad = false; float uu[172] = {};
            if (ua && us >= 688 && M.readable(ua, 688)) { memcpy(uu, M.base + ua, 688); for (int i = 0; i < 172; i++) if (!(fabsf(uu[i]) < 1e20f)) bad = true; }
            if (bad) { for (int i = 0; i < 172; i++) if (!(fabsf(uu[i]) < 1e20f)) uu[i] = 0.0f; memcpy(M.base + ua, uu, 688); static int nfix; if (nfix++ < 3) host_log("gpu: patch 212: stale picture data in the block-atlas bake's uniform block (at %08x) cleared to zero", ua); }   // patch 212: the game never writes some slots of this block (they stay zero on the console); here they held old picture data from the memory's earlier use
            if (bad && nb++ < 12) { host_log("gpu: bake uniform is garbage: draw vs %08x frame %llu uniform1 at %08x size %u, first words %08x %08x, words 50/51 %08x %08x", S.vs, (unsigned long long)g_frame_no, ua, us, *(uint32_t*)&uu[0], *(uint32_t*)&uu[1], *(uint32_t*)&uu[50], *(uint32_t*)&uu[51]);
                uint32_t nu = g_ubo_upd_n < 64 ? g_ubo_upd_n : 64; int shown = 0; for (uint32_t k = 0; k < nu && shown < 6; k++) { const UboUpd& u = g_ubo_upd[(g_ubo_upd_n - 1 - k) % 64]; if (u.addr < ua + 688 && u.addr + u.size > ua) { host_log("gpu:   inline update touching it: at %08x size %u (frame %u, %u updates ago)", u.addr, u.size, u.frame, k); shown++; } }
                if (!shown) host_log("gpu:   no inline update touched it in the last %u updates (total %u)", nu, g_ubo_upd_n); }
        }
        { static uint64_t lastProbe = 0; if (false && (g_frame_no == 1400 || g_frame_no == 2500 || g_frame_no == 4000) && lastProbe != g_frame_no) {   // patch 213: what does the GAME'S MEMORY of the block atlas hold (written by the CPU, not by our draws)? one character per 64x64 slot of the 2048x512 picture
            lastProbe = g_frame_no; uint32_t aa, aw, ah, af, al, at, as, ad; if (nvn_texture_storage(0xe0000519u, &aa, &aw, &ah, &af, &al, &at, &as, &ad) && aw == 2048 && ah == 512 && M.readable(aa, 2048 * 512 * 4)) {
                uint32_t bhh = choose_block_height(aa, 2048, 512, 4), gw = gobs_wide(2048, 4); std::string rows[8]; uint32_t tot = 0, slot1152 = 0;
                for (uint32_t ty = 0; ty < 8; ty++) for (uint32_t tx = 0; tx < 32; tx++) { uint32_t nz = 0; for (uint32_t y = ty * 64; y < ty * 64 + 64; y += 2) for (uint32_t x = tx * 64; x < tx * 64 + 64; x += 2) { uint32_t xb = x * 4, y8 = y; uint32_t rowBase = (y8 / (8 * bhh)) * bhh * 512 * gw + ((y8 % (8 * bhh)) / 8) * 512; uint32_t w; memcpy(&w, M.base + aa + rowBase + (xb / 64) * bhh * 512 + gob_offset(xb, y8), 4); if (w) nz++; }
                    tot += nz; if (tx == 18 && ty == 1) slot1152 = nz; rows[ty] += nz > 512 ? '#' : (nz > 16 ? '+' : (nz ? ':' : '.')); }
                host_log("gpu: atlas MEMORY probe (frame %llu, block height %u, memory at %08x): non-empty words %u; slot (1152,64) has %u of 1024 sampled words", (unsigned long long)g_frame_no, bhh, aa, tot, slot1152);
                for (int r = 0; r < 8; r++) host_log("gpu:   atlas memory row %d: %s", r, rows[r].c_str());
                { std::vector<uint8_t> big((size_t)4096 * 1024 * 4); for (uint32_t y = 0; y < 512; y++) for (uint32_t x = 0; x < 2048; x++) { uint32_t xb = x * 4, rowBase = (y / (8 * bhh)) * bhh * 512 * gw + ((y % (8 * bhh)) / 8) * 512; const uint8_t* q = M.base + aa + rowBase + (xb / 64) * bhh * 512 + gob_offset(xb, y); for (int dy = 0; dy < 2; dy++) for (int dx = 0; dx < 2; dx++) { uint8_t* o2 = &big[((size_t)(y * 2 + dy) * 4096 + x * 2 + dx) * 4]; o2[0] = q[0]; o2[1] = q[1]; o2[2] = q[2]; o2[3] = 255; } }
                  char nm[96]; snprintf(nm, sizeof nm, "screenshots/atlas_memory_frame%llu.png", (unsigned long long)g_frame_no); write_png_half(nm, big.data(), 4096, 1024); zip_screenshots(); } } } }
        static std::set<std::string> seenAny; if (seenAny.size() < 300 && seenAny.insert(kt).second) host_log("gpu: atlas draw kind: %s viewport %d %d %d %d (frame %llu)", kt.c_str(), S.vp[0], S.vp[1], S.vp[2], S.vp[3], (unsigned long long)g_frame_no);
    }
    if (g_trace_on && g_trace_n < 900) {
        char tx[700] = ""; for (int stage = 0; stage < 2; stage++) for (uint32_t t = 0; t < TEX_BINDINGS; t++) if ((stage ? fs : vs)->sh.tex >> t & 1) {
            uint32_t h = S.tex[stage][tex_binding(t)], key = S.texObj[stage][tex_binding(t)] ? S.texObj[stage][tex_binding(t)] : nvn_pool_texture(h & 0xfffff); Img* si = sampled[stage][t]; char q[160];
            if (si && si->isFile) { auto itd = g_filetex.find(key); if (itd != g_filetex.end() && itd->second.ok && itd->second.bytes && itd->second.bytes <= 262144u) {      // patch 317: F6 also saves the raw bytes of every small picture the traced frame reads (logs\texdump), to see what the game really put in them
                static std::set<uint32_t> doneTex; static uint64_t doneFrame = ~0ull; if (doneFrame != g_trace_frame) { doneFrame = g_trace_frame; doneTex.clear(); }
                if (doneTex.size() < 150 && doneTex.insert(key).second) { std::error_code ecd; std::filesystem::create_directories("logs/texdump", ecd); char nmd[160]; snprintf(nmd, sizeof nmd, "logs/texdump/f%llu_tex_%08x_%ux%u_fmt%u_bh%u.bin", (unsigned long long)g_trace_frame, key, itd->second.w, itd->second.h, itd->second.fmtN, itd->second.bh); if (FILE* fd = fopen(nmd, "wb")) { fwrite(M.base + itd->second.addr, 1, itd->second.bytes, fd); fclose(fd); } } } }
            if (si) snprintf(q, sizeof q, "[%c%u %08x %ux%u %s%s vk%d smp %x swz %x @%08x] ", stage ? 'f' : 'v', t, key, si->w, si->h, si->isFile ? "file" : "target", si->isArray ? " array" : "", (int)si->fmt, nvn_pool_sampler(h >> 20), S.texSwz[stage][tex_binding(t)] & 0xffff, [&]() -> uint32_t { auto it = g_filetex.find(key); return it != g_filetex.end() ? it->second.addr : 0u; }());   // patch 198: the guest address of a file texture, to see which ones share memory with a render target else snprintf(q, sizeof q, "[%c%u %08x STAND-IN] ", stage ? 'f' : 'v', t, key);
            if (strlen(tx) + strlen(q) < sizeof tx) strcat(tx, q); }
        host_log("gpu: trace draw %u: into %08x (%ux%u) shaders %08x %08x mode %u count %u x%u viewport %d %d %d %d blend %u (src %u dst %u eq %u) depth %u/%u/%u cull %u front %u a2c %u alpha %u/%.3f offset %u cmask %u nrt %u | %s", g_trace_n, S.rt[0].id, S.rt[0].w, S.rt[0].h, S.vs, S.fs, mode, count, instances, S.vp[0], S.vp[1], S.vp[2], S.vp[3], S.blend.enable, (unsigned)S.blend.srcRGB, (unsigned)S.blend.dstRGB, (unsigned)S.blend.eqRGB, (unsigned)S.depth.test, (unsigned)S.depth.write, (unsigned)S.depth.func, (unsigned)S.ras.cull, (unsigned)S.ras.front, (unsigned)S.blend.a2c, (unsigned)S.blend.alphaFunc, S.blend.alphaRef, (unsigned)S.ras.offEn, (unsigned)S.blend.mask, (unsigned)S.nrt, tx[0] ? tx : "(no textures)");
        static uint32_t s_tri_dump = 0, s_obj_dump = 0, s_big_dump = 0; if (g_trace_n == 0) { s_tri_dump = 0; s_obj_dump = 0; s_big_dump = 0; }
        const bool bigDump = count >= 2000 && instances == 1 && S.nrt && s_big_dump < 24;      // patch 307: the big scene meshes (the smeared background of the world 2 castle): their uniforms too
        bool objDump = ((!S.blend.enable || S.vs == 0xbaccd7a8u) && S.nrt && S.rt[0].w == 1280 && S.rt[0].h == 720 && instances == 1 && count >= 36 && count <= 2000 && s_obj_dump < 60) || (S.nrt && S.rt[0].w == 2048 && S.rt[0].h == 512 && instances == 1 && count >= 6 && count <= 2000 && s_obj_dump < 60);   // patch 196: the level objects (blocks, bricks): their uniforms before and after a block is hit
        static uint32_t s_thin_dump = 0; if (g_trace_n == 0) s_thin_dump = 0; g_thin_now = false;
        bool thinDump = false; for (int stg = 0; stg < 2 && !thinDump; stg++) for (uint32_t t = 0; t < TEX_BINDINGS; t++) if ((stg ? fs : vs)->sh.tex >> t & 1) { Img* si2 = sampled[stg][t]; if (si2 && si2->isFile && si2->w <= 16 && si2->h >= 64 && s_thin_dump < 6) { thinDump = true; break; } }      // patch 319: the water spray column reads a thin 8x128 ramp: its uniforms and vertices too
        if (objDump || thinDump || bigDump || (instances > 1 && g_trace_dump < 14) || S.vs == 0x9b925460u || S.vs == 0x9c3ad4e0u || S.vs == 0x9c3aea10u || S.vs == 0x9c3b25b8u || (count == 3 && S.nrt && S.rt[0].w >= 100 && s_tri_dump < 24 && (S.rt[0].w * 3u < 1280u * 2u || S.vp[2] < (int)S.rt[0].w || g_trace_n >= 40))) {      // instanced draws (text and icons) and the full screen triangles of the blur and composite passes: the numbers the game gave
            if (objDump) s_obj_dump++; else if (thinDump) { s_thin_dump++; g_thin_now = true; } else if (S.vs == 0x9b925460u || S.vs == 0x9c3ad4e0u || S.vs == 0x9c3aea10u || S.vs == 0x9c3b25b8u) {} else if (bigDump) s_big_dump++; else if (instances > 1) g_trace_dump++; else s_tri_dump++;
            auto dumpf = [&](const char* what, uint32_t a, uint32_t sz) {
                std::string o; char t[40]; uint32_t n = std::min<uint32_t>(sz / 4, 420);
                if (!a || !M.readable(a, n * 4)) { host_log("gpu: trace draw %u: %s unreadable", g_trace_n, what); return; }
                for (uint32_t i = 0; i < n; i++) { float f; memcpy(&f, M.base + a + 4 * i, 4); if (f != 0.0f) { snprintf(t, sizeof t, "%u:%.5g ", i, f); o += t; } }
                host_log("gpu: trace draw %u: %s (size %u), non-zero floats by index: %s", g_trace_n, what, sz, o.empty() ? "(all zero)" : o.c_str());
            };
            dumpf("vertex uniform 0", S.ubo[0][0].addr, S.ubo[0][0].size); dumpf("vertex uniform 1", S.ubo[0][1].addr, S.ubo[0][1].size); dumpf("fragment uniform 0", S.ubo[1][0].addr, S.ubo[1][0].size);
            if (thinDump) for (int sg = 0; sg < 2; sg++) for (uint32_t ui = 0; ui < UBO_BINDINGS; ui++) if (S.ubo[sg][ui].addr && S.ubo[sg][ui].size && !(ui < 2 && sg == 0) && !(ui == 0 && sg == 1)) { char nmu[48]; snprintf(nmu, sizeof nmu, "%s buffer slot %u", sg ? "fragment" : "vertex", ui); dumpf(nmu, S.ubo[sg][ui].addr, S.ubo[sg][ui].size); }      // patch 320: every buffer this draw reads, not just the first ones
        }
        g_trace_n++;
    }
    {   // draw stepper (keys [ ] and \): draws numbered like the trace list; those past the limit are skipped
        uint32_t di = g_draw_idx++; int lim = g_gpu_draw_limit;
        if (lim >= 0 && (int)di == lim - 1) { static int lastLogged = -2; if (lastLogged != lim) { lastLogged = lim; host_log("gpu: draw limit %d: the last draw drawn is number %u: into %08x (%ux%u) shaders %08x %08x count %u x%u (this frame has %u draws)", lim, di, S.rt[0].id, S.rt[0].w, S.rt[0].h, S.vs, S.fs, count, instances, g_draws_last_frame); } }
        if (lim >= 0 && (int)di >= lim) SKIP(0);
    }
    if ((vs->sh.globalMem || fs->sh.globalMem) && !C->bda) { static int n; if (n++ < 3) host_log("gpu: skipped a draw that needs global memory access (shader %08x)", S.vs); SKIP(2); }
    if (!begin_rendering()) { static int n; if (n++ < 10) host_log("gpu: draw skipped, cannot start the pass: %u colour targets (first %08x), depth %08x", S.nrt, S.rt[0].id, S.rt[4].id); SKIP(3); }
    VkCommandBuffer cb = gfx_frame_cb();

    // ---- indices
    std::vector<uint32_t> idx; bool haveIdx = false; VkIndexType itype = VK_INDEX_TYPE_UINT32;
    uint32_t maxIndex = 0, minIndex = 0;
    bool quads = mode == 7 || mode == 8;
    uint32_t drawCount = count;
    if (indexed) {
        uint32_t isz = index_size(c.u[1]); uint64_t bytes = (uint64_t)count * isz;
        if (bytes > (64u << 20) || !M.readable(c.u[3], (uint32_t)bytes)) { SKIP(4); }
        const uint8_t* src = M.base + c.u[3];
        idx.resize(count); minIndex = ~0u;
        for (uint32_t i = 0; i < count; i++) {
            uint32_t v = isz == 1 ? src[i] : isz == 2 ? ((const uint16_t*)src)[i] : ((const uint32_t*)src)[i];
            idx[i] = v; if (v > maxIndex) maxIndex = v; if (v < minIndex) minIndex = v;
        }
        haveIdx = true;
    } else { minIndex = first; maxIndex = first + count - 1; }
    if (quads) {
        std::vector<uint32_t> q;
        uint32_t n = count / 4;
        for (uint32_t i = 0; i < n; i++) {
            uint32_t a[4]; for (int k = 0; k < 4; k++) a[k] = haveIdx ? idx[i * 4 + k] : first + i * 4 + k;
            q.push_back(a[0]); q.push_back(a[1]); q.push_back(a[2]); q.push_back(a[0]); q.push_back(a[2]); q.push_back(a[3]);
        }
        idx.swap(q); haveIdx = true; drawCount = (uint32_t)idx.size();
    }
    uint32_t ioff = 0;
    if (haveIdx) {
        uint8_t* p;
        if (!up_alloc(drawCount * 4, 4, &ioff, &p)) { SKIP(5); }
        memcpy(p, idx.data(), drawCount * 4);
    }

    // ---- vertex buffers: only the range of vertices this draw touches is copied
    VkBuffer vbufs[17]; VkDeviceSize voffs[17]; bool used[16] = {};
    for (uint32_t k = 0; k < 16; k++) if (S.at[k].fmt) used[S.at[k].stream & 15] = true;
    uint32_t nbinds = 0; uint32_t bindIdx[17];
    if (g_trace_on && count >= 2000 && S.nrt && g_trace_n > 0) { static int n307a; if (n307a++ < 40) {      // patch 307: which attributes the vertex shader of a big mesh reads, and where the game says they are
        std::string o; char t[80];
        for (uint32_t k = 0; k < 16; k++) if (vs->sh.inputs >> k & 1) { if (S.at[k].fmt) snprintf(t, sizeof t, "a%u=format %u stream %u offset %u; ", k, (unsigned)S.at[k].fmt, (unsigned)(S.at[k].stream & 15), (unsigned)S.at[k].offset); else snprintf(t, sizeof t, "a%u=NOT SET; ", k); o += t; }
        host_log("gpu: patch 307: trace draw %u (shaders %08x %08x, %u indices, index range %u..%u, base vertex %d): the vertex shader reads: %s", g_trace_n - 1, S.vs, S.fs, count, minIndex, maxIndex, (int)baseVertex, o.c_str()); } }
    int64_t gl = indexed ? (int64_t)minIndex + baseVertex : (int64_t)first;       // first and last vertex (in the game's buffer) that the draw reads
    int64_t gh = indexed ? (int64_t)maxIndex + baseVertex : (int64_t)first + count - 1;
    if (gl < 0) gl = 0;
    if (gh < gl) gh = gl;
    for (uint32_t b = 0; b < 16; b++) if (used[b]) {
        const GpuStream& st = S.st[b]; const Ubo& vb = S.vbuf[b];
        uint64_t srcOff = 0, need;
        if (!st.stride) { need = 64; for (uint32_t k = 0; k < 16; k++) if (S.at[k].fmt && (S.at[k].stream & 15) == b) need = std::max<uint64_t>(need, S.at[k].offset + 16u); }
        else if (st.divisor) need = (((uint64_t)instances + st.divisor - 1) / st.divisor + baseInstance) * st.stride;
        else { srcOff = (uint64_t)gl * st.stride; need = (uint64_t)(gh - gl + 1) * st.stride; }
        if (vb.size && srcOff + need > vb.size) need = vb.size > srcOff ? vb.size - srcOff : 0;
        if (!vb.addr || !need || need > (64u << 20) || !M.readable(vb.addr + (uint32_t)srcOff, (uint32_t)need)) { g_skipped++; g_skip_why[10]++; if (g_trace) host_log("gpu: draw skipped: vertex buffer %u not readable (addr %08x need %llu)", b, vb.addr, (unsigned long long)need); return; }
        uint32_t off; uint8_t* p;
        if (!up_alloc((uint32_t)need + 16, 16, &off, &p)) { SKIP(6); }
        if (!g_chk_on) memcpy(p, M.base + vb.addr + srcOff, (size_t)need); else { uint32_t cb = (uint32_t)std::min<size_t>((size_t)need, 4096); const uint8_t* src = M.base + vb.addr + srcOff; uint64_t h0 = chk_hash(src, cb);
          memcpy(p, src, (size_t)need); uint64_t h1 = chk_hash(src, cb), h2 = chk_hash(p, cb); g_chk_copies++;
          if (h0 != h1 || h0 != h2) { g_chk_torn++; if (g_chk_lines++ < 80) host_log("gpu: patch 276: TORN vertex copy at draw %u (trace draw %d, frame %llu): address %08x, %u bytes, shaders %08x %08x - the game was writing it while we read it", g_draw_idx, g_trace_on ? (int)g_trace_n - 1 : -1, (unsigned long long)g_frame_no, vb.addr + srcOff, cb, S.vs, S.fs); }
          if (g_chk.size() < 20000) g_chk.push_back({(uint32_t)(vb.addr + srcOff), cb, g_trace_on ? g_trace_n - 1 : 0xffffffffu, (uint32_t)S.vs, h0, 1}); }
        if (g_trace_on && count >= 2000 && S.nrt && st.stride && st.stride <= 128 && g_trace_n > 0) { static int n307b; if (n307b++ < 80) {      // patch 307: the first vertices of every stream of a big mesh, as raw bytes
            std::string o; char t[16];
            for (uint32_t v = 0; v < 3 && (uint64_t)(v + 1) * st.stride <= need; v++) { o += " |"; for (uint32_t i = 0; i < st.stride; i++) { snprintf(t, sizeof t, "%s%02x", (i & 3) ? "" : " ", p[(size_t)v * st.stride + i]); o += t; } }
            host_log("gpu: patch 307: trace draw %u: stream %u stride %u divisor %u, %u vertices, first vertices as bytes:%s", g_trace_n - 1, b, st.stride, (unsigned)st.divisor, (uint32_t)(gh - gl + 1), o.c_str()); } }
        if (g_trace_on && (S.vs == 0xd223f260u || S.vs == 0xd2231260u) && st.stride <= 128) {      // patch 263: what the game gives the sky wisp and cloud vertex shaders
            static int nw = 0; if (nw++ < 24) {
                std::string o; char t[64];
                for (uint32_t k = 0; k < 16; k++) if (S.at[k].fmt && (S.at[k].stream & 15) == b) { snprintf(t, sizeof t, "[attr %u fmt %u off %u] ", k, (unsigned)S.at[k].fmt, (unsigned)S.at[k].offset); o += t; }
                o += "bytes:"; if (!st.stride) { o += " (stride 0, a constant)"; for (uint32_t i = 0; i < 32 && i < need; i++) { snprintf(t, sizeof t, "%s%02x", (i & 3) ? "" : " ", p[i]); o += t; } } for (uint32_t v = 0; v < 3 && st.stride && (uint64_t)(v + 1) * st.stride <= need; v++) { o += " |"; for (uint32_t i = 0; i < st.stride; i++) { snprintf(t, sizeof t, "%s%02x", (i & 3) ? "" : " ", p[(size_t)v * st.stride + i]); o += t; } }
                host_log("gpu: patch 263: shaders %08x %08x stream %u stride %u vertices %u: %s", S.vs, S.fs, b, st.stride, (uint32_t)(gh - gl + 1), o.c_str());
            }
        }
        if (g_trace_on && S.vs == 0xbacd14a0u && st.stride && st.stride <= 256) {      // patch 273: the lava bubbles' vertices as numbers: every float of the first two vertices, with the byte offset of each attribute
            static int nbv = 0; if (nbv++ < 12) {
                std::string o; char t[64];
                for (uint32_t k = 0; k < 16; k++) if (S.at[k].fmt && (S.at[k].stream & 15) == b) { snprintf(t, sizeof t, "[attr %u fmt %u off %u] ", k, (unsigned)S.at[k].fmt, (unsigned)S.at[k].offset); o += t; }
                for (uint32_t v = 0; v < 2 && (uint64_t)(v + 1) * st.stride <= need; v++) { o += " | vertex:"; for (uint32_t i = 0; i + 4 <= st.stride; i += 4) { float f; memcpy(&f, p + (size_t)v * st.stride + i, 4); snprintf(t, sizeof t, " %.4g", f); o += t; } }
                host_log("gpu: patch 273: bubble vertices (stream %u, stride %u, %u vertices): %s", b, st.stride, (uint32_t)(gh - gl + 1), o.c_str());
            }
        }
        if (!g_trace_on && st.stride && st.stride <= 64 && S.nrt && is_atlas_ref(S.rt[0]) && count == 6 && instances == 1) {   // patch 209: the first atlas draws (the plain fills) show their raw vertices
            static int nv9; if (nv9++ < 40) { std::string o9; char t9[48]; uint32_t nvx = (uint32_t)std::min<uint64_t>(6, need / st.stride), nfx = st.stride / 4; for (uint32_t v = 0; v < nvx; v++) { o9 += "| "; for (uint32_t i = 0; i < nfx && i < 12; i++) { float f; memcpy(&f, p + (size_t)v * st.stride + 4 * i, 4); snprintf(t9, sizeof t9, "%.4g ", f); o9 += t9; } } host_log("gpu: atlas vertices %d: vs %08x fs %08x stream %u stride %u: %s", nv9, S.vs, S.fs, b, st.stride, o9.c_str()); }
        }
        if (g_trace_on && g_trace_n < 900 && st.stride && st.stride <= 64 && S.nrt && g_trace_n > 0 && (g_thin_now || ((S.rt[0].w == 1280 && S.rt[0].h == 720 && (!S.blend.enable || S.vs == 0xbaccd7a8u || S.vs == 0x90bb98e0u) && (count >= 6 || S.vs == 0x90bb98e0u) && count <= 500) || (S.rt[0].w == 2048 && S.rt[0].h == 512 && count >= 6 && count <= 1300)) && (instances == 1 || S.vs == 0x90bb98e0u)) && g_trace_n > 0) {   // patch 217: the glow sprites (vs 90bb98e0) are dumped too   // patch 202: the draws into the 2048x512 tile atlas too   // patch 199: the first vertices of the small object draws (blocks): to see whether the used block's geometry is really where it should be
            std::string o; char t[48]; uint32_t nv = (uint32_t)std::min<uint64_t>(g_thin_now ? 30 : 8, need / st.stride), nf = st.stride / 4; uint32_t hsh = 2166136261u; for (uint64_t k = 0; k < need; k++) hsh = (hsh ^ p[k]) * 16777619u; snprintf(t, sizeof t, "hash %08x ", hsh); o += t;
            for (uint32_t v = 0; v < nv; v++) { o += "| "; for (uint32_t i = 0; i < nf && i < 12; i++) { float f; memcpy(&f, p + (size_t)v * st.stride + 4 * i, 4); snprintf(t, sizeof t, "%.4g ", f); o += t; } }
            host_log("gpu: trace draw %u: vertex stream %u (stride %u, %u vertices in this draw, address %08x): %s", g_trace_n - 1, b, st.stride, (uint32_t)(gh - gl + 1), vb.addr + (uint32_t)srcOff, o.c_str());
            if (S.vs == 0xbaccd7a8u && st.stride == 20 && b == bindIdx[0]) {   // patch 201: every tile quad of the atlas draws: position and picture corners
                std::string q; char t2[96]; uint32_t nq = (uint32_t)(need / st.stride) / 4;
                for (uint32_t k = 0; k < nq && k < 200; k++) { float v0[5], v3[5]; memcpy(v0, p + (size_t)(4 * k) * st.stride, 20); memcpy(v3, p + (size_t)(4 * k + 3) * st.stride, 20); snprintf(t2, sizeof t2, "[%g,%g u%.4f,%.4f..%.4f,%.4f] ", v0[0], v0[1], v0[3], v0[4], v3[3], v3[4]); q += t2; }
                host_log("gpu: trace draw %u: tile quads (%u): %s", g_trace_n - 1, nq, q.c_str());
            }
        }
        bindIdx[nbinds] = b; vbufs[nbinds] = slots[cur].buf; voffs[nbinds] = off; nbinds++;
    }
    if (nbinds) { for (uint32_t i = 0; i < nbinds; i++) vkCmdBindVertexBuffers(cb, bindIdx[i], 1, &vbufs[i], &voffs[i]); }
    if (g_trace_on && S.vs == 0xbacd14a0u) {      // patch 272: the lava bubbles (they came out green): what the game gives their shaders
        static int nb = 0;
        if (nb++ < 14) {
            for (int st = 0; st < 2; st++) for (uint32_t sl = 0; sl < 5; sl++) {
                const Ubo& u = S.ubo[st][sl]; if (!u.addr || !u.size || !M.readable(u.addr, std::min<uint32_t>(u.size, 64))) continue;
                uint32_t n = std::min<uint32_t>(u.size, 320) / 4; std::string o; char t[40];
                for (uint32_t i = 0; i < n && M.readable(u.addr + 4 * i, 4); i++) { float f; memcpy(&f, M.base + u.addr + 4 * i, 4); snprintf(t, sizeof t, "%.4g ", f); o += t; }
                host_log("gpu: patch 272: bubble draw %d: %s uniform %u (address %08x, size %u): %s", nb, st ? "fragment" : "vertex", sl, u.addr, u.size, o.c_str());
            }
            std::string at; char t2[80]; for (uint32_t k = 0; k < 16; k++) if (S.at[k].fmt) { snprintf(t2, sizeof t2, "[attr %u fmt %u stream %u offset %u stride %u] ", k, S.at[k].fmt, (uint32_t)(S.at[k].stream & 15), (uint32_t)S.at[k].offset, (uint32_t)S.st[S.at[k].stream & 15].stride); at += t2; }
            host_log("gpu: patch 272: bubble draw %d: attributes the game set: %s", nb, at.empty() ? "(none)" : at.c_str());
        }
    }
    bool wispDraw = false; for (uint32_t t = 0; t < TEX_BINDINGS; t++) if (fs->sh.tex >> t & 1) { Img* wi = sampled[1][t]; if (wi && wi->isFile && wi->w == 256 && wi->h == 64) wispDraw = true; }      // patch 269: the wisp shader pair also draws the tree leaves (512x512) in level 1-2: only the 256x64 wisp picture gets the white colour and the zero alpha cut-off
    { VkDeviceSize zo = (S.vs == 0xd223f260u && wispDraw) ? 32784 : 32768; vkCmdBindVertexBuffers(cb, 16, 1, &zeroBuf, &zo);
      static std::set<uint32_t> seenUnset; uint32_t unset = 0; for (uint32_t k = 0; k < 16; k++) if (!S.at[k].fmt && (vs->sh.inputs >> k & 1)) unset |= 1u << k;
      if (unset && seenUnset.size() < 80 && seenUnset.insert(S.vs).second) host_log("gpu: patch 267: vertex shader %08x reads attributes the game never set (mask %04x): they read the dummy value", S.vs, unset); }

    // ---- pipeline
    // patch 303: a key picture's symbol is white on black; its colour comes from the blend: source colour x the blend constant (the picture's brightness is the symbol), plus what was behind x (1 - alpha)
    uint32_t tintRGB = 0;
    for (uint32_t t = 0; t < TEX_BINDINGS; t++) if (fs->sh.tex >> t & 1) { Img* ti = sampled[1][t]; if (ti && ti->tint) tintRGB = ti->tint; }
    for (uint32_t t = 0; t < TEX_BINDINGS; t++) { Img* ti = (fs->sh.tex >> t & 1) ? sampled[1][t] : nullptr; g_pipeTexK[t] = ti && ti->k > 1 ? ti->k : 1u; }      // patch 305
    uint32_t tintU = 0;      // patch 355: the cluster letters: the game's pixel shader draws colour = picture x scale + bias (scale and bias are the first two vec4 of its uniform block, the game puts the pill's red or blue there), so multiplying the blend by a tint cannot turn red into green; the colour is written into the block's copy instead
    if (S.fs == 0x8367dd60u) for (uint32_t t = 0; t < TEX_BINDINGS; t++) if (fs->sh.tex >> t & 1) { Img* ti = sampled[1][t]; if (ti && ti->tintU) tintU = ti->tintU; }
    const uint8_t savedSrc = S.blend.srcRGB;
    if (tintRGB && S.blend.enable && S.blend.srcRGB == 5 && S.blend.dstRGB == 6 && S.blend.eqRGB == 1) S.blend.srcRGB = 16; else tintRGB = 0;
    VkPipeline pipe = get_pipeline(vs, fs, quads ? 4 : mode, S.vs, S.fs);
    S.blend.srcRGB = savedSrc;
    if (!pipe) { SKIP(7); }
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);

    // ---- descriptors
    auto tDesc = std::chrono::steady_clock::now();
    Slot& sl = slots[cur];
    if (sl.sets + 4 > MAX_SETS) { SKIP(8); }
    VkDescriptorSet sets[4];
    VkDescriptorSetAllocateInfo dai = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    dai.descriptorPool = sl.dpool; dai.descriptorSetCount = 4; dai.pSetLayouts = setLayout;
    if (vkAllocateDescriptorSets(C->dev, &dai, sets) != VK_SUCCESS) { SKIP(9); }
    sl.sets += 4;
    std::vector<VkWriteDescriptorSet> wr; std::vector<VkDescriptorBufferInfo> bi; std::vector<VkDescriptorImageInfo> ii;
    wr.reserve(64); bi.reserve(32); ii.reserve(64);
    ShaderMod* st2[2] = {vs, fs};
    for (int stage = 0; stage < 2; stage++) {
        for (uint32_t slot = 0; slot < UBO_BINDINGS; slot++) if (st2[stage]->sh.cbufs >> slot & 1) {
            VkDescriptorBufferInfo b = {zeroBuf, 0, 256};
            if (slot == 0 && st2[stage]->sh.globalMem && C->bda) {
                // driver constants: the storage buffers' addresses and sizes, 16 bytes each from 0x110
                uint32_t off; uint8_t* p;
                if (up_alloc(0x400, 256, &off, &p)) {
                    memset(p, 0, 0x400);
                    for (uint32_t k = 0; k < 16; k++) {
                        const Ubo& u = S.sbo[stage][k];
                        if (!u.addr || !u.size) continue;
                        uint32_t sz = std::min<uint32_t>(u.size, 16u << 20);
                        if (!M.readable(u.addr, sz)) { static int n; if (n++ < 5) host_log("gpu: storage buffer %u (%08x, %u bytes) is not readable", k, u.addr, u.size); continue; }
                        auto key = std::make_pair(u.addr, sz); uint64_t da = 0;
                        auto ci = g_sbo_cache.find(key);
                        if (ci != g_sbo_cache.end()) da = ci->second;
                        else {
                            uint32_t o2; uint8_t* p2;
                            if (!up_alloc(sz + 16, 256, &o2, &p2)) continue;
                            memcpy(p2, M.base + u.addr, sz); g_sbo_copied += sz;
                            if (k == 0 && g_frame_no % 20 == 0) {   // is the data the animation is built from changing from frame to frame?
                                static int logged = 0; uint32_t h = 2166136261u; for (uint32_t i = 0; i < sz; i++) h = (h ^ p2[i]) * 16777619u;
                                if (logged++ < 150) host_log("gpu: frame %llu: storage buffer 0 (%08x, %u bytes) content hash %08x", (unsigned long long)g_frame_no, u.addr, sz, h);
                            }
                            VkBufferDeviceAddressInfo dai2 = {VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO}; dai2.buffer = sl.buf;
                            da = vkGetBufferDeviceAddress(C->dev, &dai2) + o2; g_sbo_cache[key] = da;
                            static int n; if (n++ < 6) host_log("gpu: storage buffer %u of %s shader: %08x, %u bytes -> device %llx", k, stage ? "pixel" : "vertex", u.addr, sz, (unsigned long long)da);
                        }
                        uint32_t* w = (uint32_t*)(p + 0x110 + 16 * k);
                        w[0] = (uint32_t)da; w[1] = (uint32_t)(da >> 32); w[2] = sz;
                    }
                    b = {sl.buf, off, 0x400}; g_sbo_draws++;
                }
            } else if (slot == 1 && st2[stage]->sh.c1) {
                // the shader's own constants (corner tables, thresholds...): the data that follows its code
                uint32_t off; uint8_t* p;
                if (up_alloc(0x400, 256, &off, &p)) {
                    memset(p, 0, 0x400);
                    uint32_t a = st2[stage]->sh.c1; if (M.readable(a, 0x400)) memcpy(p, M.base + a, 0x400);
                    b = {sl.buf, off, 0x400};
                }
            } else if (slot >= 3 && slot - 3 < UBO_BINDINGS) {
                const Ubo& u = S.ubo[stage][slot - 3];
                uint32_t sz = std::min<uint32_t>(u.size, 65536);
                uint32_t ext = (st2[stage]->sh.cbExtent[slot] + 15) & ~15u; if (ext && ext < sz) sz = ext;
                uint32_t off; uint8_t* p;
                if (u.addr && sz && M.readable(u.addr, sz) && up_alloc((sz + 255) & ~255u, 256, &off, &p)) {
                    if (!g_chk_on) memcpy(p, M.base + u.addr, sz); else { uint32_t cb = std::min<uint32_t>(sz, 4096); const uint8_t* src = M.base + u.addr; uint64_t h0 = chk_hash(src, cb);
                      memcpy(p, src, sz); uint64_t h1 = chk_hash(src, cb), h2 = chk_hash(p, cb); g_chk_copies++;
                      if (h0 != h1 || h0 != h2) { g_chk_torn++; if (g_chk_lines++ < 80) host_log("gpu: patch 276: TORN uniform copy (stage %d slot %u) at draw %u (trace draw %d, frame %llu): address %08x, %u bytes, shaders %08x %08x - the game was writing it while we read it", stage, slot, g_draw_idx, g_trace_on ? (int)g_trace_n - 1 : -1, (unsigned long long)g_frame_no, u.addr, cb, S.vs, S.fs); }
                      if (g_chk.size() < 20000) g_chk.push_back({(uint32_t)u.addr, cb, g_trace_on ? g_trace_n - 1 : 0xffffffffu, (uint32_t)S.vs, h0, 0}); }
                    b = {sl.buf, off, (sz + 15) & ~15u};
                    if (stage == 1 && slot == 3 && tintU && sz >= 32) { float* q = (float*)p; for (int c = 0; c < 3; c++) { q[c] = 0.f; q[4 + c] = ((tintU >> (16 - 8 * c)) & 255) / 255.f; } static int nu; if (nu++ < 4) host_log("gpu: patch 355: a cluster letter is drawn in colour %06x (the game's scale %g %g %g %g, bias %g %g %g %g)", tintU, ((float*)(M.base + u.addr))[0], ((float*)(M.base + u.addr))[1], ((float*)(M.base + u.addr))[2], ((float*)(M.base + u.addr))[3], ((float*)(M.base + u.addr))[4], ((float*)(M.base + u.addr))[5], ((float*)(M.base + u.addr))[6], ((float*)(M.base + u.addr))[7]); }
                    if (stage == 1 && S.fs == 0xd223faa8u && wispDraw && sz >= 33 * 16 + 4) {      // patch 266: the sky wisp's pixel shader throws away pixels whose alpha is below the number at 33*16 in this block
                        static const char* ev = getenv("NSMBUD_WISPCUT"); if (!ev) ev = "0"; float was; memcpy(&was, p + 33 * 16, 4);      /* patch 267: 0 is the default: the game's 0.5 cut the soft lens edges away and left the wisps grainy */
                        static int nl = 0; if (nl++ < 6) host_log("gpu: patch 266: sky wisp alpha cut-off in the game's data = %g (block %u bytes, slot %u)%s", was, sz, slot, ev ? " - overridden" : "");
                        if (ev) { float v = (float)atof(ev); memcpy(p + 33 * 16, &v, 4); }
                    }
                }
            }
            bi.push_back(b);
        }
    }
    size_t bpos = 0;
    for (int stage = 0; stage < 2; stage++) {
        for (uint32_t slot = 0; slot < UBO_BINDINGS; slot++) if (st2[stage]->sh.cbufs >> slot & 1) {
            VkWriteDescriptorSet w = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            w.dstSet = sets[stage]; w.dstBinding = slot; w.descriptorCount = 1; w.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER; w.pBufferInfo = &bi[bpos++];
            wr.push_back(w);
        }
    }
    // patch 348: the buildings of the world map (the haunted houses, towers) are drawn with a colour picture (BC1), a normal map (BC5) and a mask (BC4) of one size at pixel bindings 8, 10 and 12. Their texture coordinates run well outside 0..1
    // (-0.4 to 1.4 on the house), so the picture must clamp at its edge, which is what the game registers for the house in worlds 4 and 6 (sampler 80076613). In worlds 5 and 7 the game leaves the house on sampler slot 0, which this runtime never saw registered,
    // so the default sampler (repeat) was used and the roof and walls read the wrong parts of the picture. Such a draw now gets the clamp sampler too.
    bool trioMesh = false;
    { Img* a = sampled[1][8]; Img* b = sampled[1][10]; Img* c = sampled[1][12];
      trioMesh = a && b && c && a->isFile && b->isFile && c->isFile && (int)a->fmt == 133 && (int)b->fmt == 142 && (int)c->fmt == 139 && a->w == b->w && a->w == c->w && a->h == b->h && a->h == c->h && a->w >= 64; }
    float uvMax = 0; bool uvTiles = false;      // patch 369: how far the first texture coordinate set of a building mesh reaches (the vertices are read from the game's buffer, at most about 2000 of them)
    if (trioMesh && count > 12 && S.at[5].fmt == 22) {
        const uint32_t sb = S.at[5].stream & 15; const GpuStream& sst = S.st[sb]; const Ubo& svb = S.vbuf[sb];
        if (sst.stride >= 8 && svb.addr && !sst.divisor) {
            const int64_t nv = gh - gl + 1, stp = nv > 2000 ? nv / 2000 : 1;
            for (int64_t v = gl; v <= gh; v += stp) {
                const uint64_t ad = (uint64_t)svb.addr + (uint64_t)v * sst.stride + S.at[5].offset; if (ad + 8 > 0xffffffffull || (svb.size && (uint64_t)v * sst.stride + S.at[5].offset + 8 > svb.size) || !M.readable((uint32_t)ad, 8)) break;
                float uv[2]; memcpy(uv, M.base + ad, 8);
                for (int q = 0; q < 2; q++) if (std::isfinite(uv[q]) && std::fabs(uv[q]) < 1e6f) uvMax = std::max(uvMax, std::fabs(uv[q]));
            }
            uvTiles = uvMax > 2.0f;
        }
    }
    for (int stage = 0; stage < 2; stage++) {            // stage 0 = vertex (set 3), stage 1 = fragment (set 2)
        for (uint32_t t = 0; t < TEX_BINDINGS; t++) if (st2[stage]->sh.tex >> t & 1) {
            bool arr = st2[stage]->sh.texArray >> t & 1;
            Img* si = sampled[stage][t]; if (g_variant == 2 && si && si->drawn && !si->isFile) si = nullptr;
            if (stage == 1 && si) si = cluster_letter(si);      // patch 355
            if (stage == 1 && S.nrt && S.rt[0].w == 1280 && S.rt[0].h == 720) { g_ph_used++; if (si && si->isFile && si->w == 4 && si->h == 4) g_ph_ph++; }
            if (g_strip && stage == 1 && S.nrt && S.rt[0].w >= 1280) { g_tc_used++; if (!si) g_tc_null++; else if (si->isFile && si->w == 4 && si->h == 4) g_tc_ph++; else if (!si->isFile) g_tc_target[0]++; }
            { uint32_t hh = S.tex[stage][tex_binding(t)]; if (hh && !nvn_pool_sampler(hh >> 20)) { static std::set<uint32_t> miss; static int nm; if (nm < 20 && miss.insert(hh >> 20).second) { nm++; host_log("gpu: sampler slot %u (texture handle %08x) was never registered by the game: the default sampler is used", hh >> 20, hh); } } }
            uint32_t spk = nvn_pool_sampler(S.tex[stage][tex_binding(t)] >> 20);
            // patch 378: the curved steps beside the castle-door node on the world 8 map are a house-style piece (BC1 + BC5 + BC4 of 64x64, so trioMesh) whose reveal picture (64x64 BC5, binding 14) is read at a position outside the picture while the piece is still hidden. Patch 348 below gave every unregistered picture of such a piece the mirrored sampler, so the reveal picture mirrored and showed the steps; it keeps the unregistered slot so sampler_for (patch 376) clamps it, as for every other reveal piece
            const bool revealPic = si && si->isFile && ((si->w == 8 && si->h == 8 && si->fmt == VK_FORMAT_BC4_UNORM_BLOCK) || (si->w == 64 && si->h == 64 && si->fmt == VK_FORMAT_BC5_UNORM_BLOCK));
            if (!spk && stage == 1 && revealPic && count > 12 && trioMesh) { static int n378; if (n378++ < 3) host_log("gpu: patch 378: the reveal picture (%ux%u, binding %u) of a building-style map piece (%u indices) is clamped, not mirrored", si->w, si->h, t, count); }
            if (!spk && stage == 1 && si && si->isFile && count > 12 && trioMesh && uvTiles && !revealPic) {      // patch 370: the world 8 rock tiles its pictures (texture coordinates run past 2), so it keeps the repeat sampler; only the houses (coordinates within about -0.5 to 1.5) get the clamp of patch 348
                static int nt2; if (nt2++ < 6) host_log("gpu: patch 370: a map mesh (%u indices, textures %ux%u) tiles its pictures (largest texture coordinate %.2f): it keeps the repeat sampler", count, si->w, si->h, uvMax);
                if (t == 22) { spk = 0x80000013u; static int nt3; if (nt3++ < 3) host_log("gpu: patch 374: the fog picture (%ux%u, binding 22) of a map mesh is clamped at its edges (patch 373 used wrap word 6, which mirrors)", si->w, si->h); }      // patch 373: the boulders blend toward this picture (black where its alpha is high); above the top edge it must read the clear top row (patch 373 picked a sampler whose wrap word 6 mirrors, which still read the dark part, so it is a true clamp now)
            } else if (!spk && stage == 1 && si && si->isFile && count > 12 && trioMesh && !revealPic) {      // patch 348: see trioMesh above (patch 378: not for reveal pictures)
                spk = 0x80076613u;
                static int nt; if (nt++ < 3) host_log("gpu: patch 348: a building mesh (%u indices, textures %ux%u) has no sampler registered for slot %u: it gets the clamp sampler the game gives the same house in other worlds", count, si->w, si->h, S.tex[stage][tex_binding(t)] >> 20);
            }
            // patch 424: the door of Peach's castle on the world 7 map (seen once the game is beaten) came out with red-orange side panels; the game's is dark brown all over. The door is drawn by the castle piece shaders a18cf4f0 / a18cfd38 (2784 indices) from a 128x128 colour picture (a brown strip, red planks and yellow planks side by side) and a 128x128 mask at bindings 8 and 10, both on the unregistered sampler slot 0, which repeats here. Its texture coordinates run from -0.31 to 1.23, so a repeat reads the red planks where an edge read gives the brown strip. These two pictures of this draw are clamped at their edges, like the haunted houses (patch 348). Only this shader pair with a 128x128 picture at binding 8 is touched, so the castle walls, which tile, stay as they are.
            if (!spk && stage == 1 && (t == 8 || t == 10) && si && si->isFile && si->w == 128 && si->h == 128 && count > 2000 && (uint32_t)S.vs == 0xa18cf4f0u && (uint32_t)S.fs == 0xa18cfd38u) {
                spk = 0x80076613u; static int n424; if (n424++ < 4) host_log("gpu: patch 424: a castle door piece (%u indices, %ux%u picture at binding %u) on the unregistered sampler slot is clamped at its edges instead of repeated", count, si->w, si->h, t);
            }
            ii.push_back({sampler_for(spk, (st2[stage]->sh.texDepth >> t & 1) != 0, si, count), si ? adapted_view(*si, arr, glow_swz(stage, S.texSwz[stage][tex_binding(t)])) : (arr ? dummyViewArr : dummyView2D), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL});
        }
    }
    size_t ipos = 0;
    for (int stage = 0; stage < 2; stage++) {
        for (uint32_t t = 0; t < TEX_BINDINGS; t++) if (st2[stage]->sh.tex >> t & 1) {
            VkWriteDescriptorSet w = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            w.dstSet = sets[stage == 0 ? 3 : 2]; w.dstBinding = t; w.descriptorCount = 1; w.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; w.pImageInfo = &ii[ipos++];
            wr.push_back(w);
        }
    }
    if (!wr.empty()) vkUpdateDescriptorSets(C->dev, (uint32_t)wr.size(), wr.data(), 0, nullptr);
    vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeLayout, 0, 4, sets, 0, nullptr);
    g_prof_desc_ms += prof_since(tDesc);

    // ---- dynamic state and the draw itself
    // a negative height turns the picture over, so everything is stored the way the game expects (and the winding order stays as the game gave it)
    const uint32_t pk = pass_k();      // patch 305: the game thinks it draws into its own size; the picture is pk times bigger
    VkViewport v = {(float)S.vp[0] * pk, (float)(S.vp[1] + S.vp[3]) * pk, (float)S.vp[2] * pk, -(float)S.vp[3] * pk, 0.0f, 1.0f};
    VkRect2D sc = {{S.sc[0] * (int32_t)pk, S.sc[1] * (int32_t)pk}, {(uint32_t)std::max(S.sc[2], 1) * pk, (uint32_t)std::max(S.sc[3], 1) * pk}};
    if (sc.offset.x < 0) { sc.extent.width += sc.offset.x; sc.offset.x = 0; }
    if (sc.offset.y < 0) { sc.extent.height += sc.offset.y; sc.offset.y = 0; }
    if (g_diag_on && g_diag_n < 40 && S.nrt && (uint64_t)S.rt[0].w * S.rt[0].h >= 150000 && g_diag_budget[S.rt[0].id]++ < 2) {
        g_diag_n++;
        auto f4 = [&](uint32_t a, int n, char* out) { out[0] = 0; if (!a || !M.readable(a, n * 4)) { strcpy(out, "(unreadable)"); return; }
            for (int i = 0; i < n; i++) { float f; memcpy(&f, M.base + a + 4 * i, 4); char t[24]; snprintf(t, sizeof t, "%.3g ", f); strcat(out, t); } };
        char vb0[200] = "", u0[200] = "", u1[200] = "", fu0[200] = "";
        for (uint32_t k = 0; k < 16; k++) if (S.at[k].fmt) { const Ubo& vb = S.vbuf[S.at[k].stream & 15]; f4(vb.addr + (uint32_t)(gl * S.st[S.at[k].stream & 15].stride) + S.at[k].offset, 4, vb0); break; }
        f4(S.ubo[0][0].addr, 8, u0); f4(S.ubo[0][1].addr, 8, u1); f4(S.ubo[1][0].addr, 8, fu0);
        host_log("gpu: diag draw %u: target %08x %ux%u (%u colour), depth %08x | mode %u count %u %s x%u | viewport %d %d %d %d scissor %d %d %d %d | blend %u src %u dst %u mask %u | depth test %u write %u func %u | cull %u front %u | shaders %08x %08x",
            g_diag_n, S.rt[0].id, S.rt[0].w, S.rt[0].h, S.nrt, S.rt[4].id, mode, count, indexed ? "indexed" : "arrays", instances,
            S.vp[0], S.vp[1], S.vp[2], S.vp[3], S.sc[0], S.sc[1], S.sc[2], S.sc[3], S.blend.enable, S.blend.srcRGB, S.blend.dstRGB, S.blend.mask, S.depth.test, S.depth.write, S.depth.func, S.ras.cull, S.ras.front, S.vs, S.fs);
        { char tx[400] = ""; for (uint32_t t = 0; t < TEX_BINDINGS; t++) if (fs->sh.tex >> t & 1) { uint32_t h = S.tex[1][tex_binding(t)]; char q[100]; snprintf(q, sizeof q, "[slot %u handle %08x %s%s] ", t, h, sampled[1][t] ? "reads a drawn image" : "gets the white stand-in", fs->sh.texArray >> t & 1 ? " (array)" : ""); if (strlen(tx) + strlen(q) < sizeof tx) strcat(tx, q); }
          host_log("gpu: diag draw %u: fragment textures %s", g_diag_n, tx[0] ? tx : "(none)"); }
        {
            auto dump = [&](const char* what, uint32_t a, uint32_t sz) {
                std::string o; char t[40]; uint32_t n = std::min<uint32_t>(sz / 4, 180);
                if (!a || !M.readable(a, n * 4)) { host_log("gpu: diag draw %u: %s (addr %08x size %u): unreadable", g_diag_n, what, a, sz); return; }
                for (uint32_t i = 0; i < n; i++) { float f; memcpy(&f, M.base + a + 4 * i, 4); if (f != 0.0f) { snprintf(t, sizeof t, "%u:%.5g ", i, f); o += t; } }
                host_log("gpu: diag draw %u: %s (addr %08x size %u), non-zero floats by index: %s", g_diag_n, what, a, sz, o.empty() ? "(all zero)" : o.c_str());
            };
            dump("vertex uniform 0", S.ubo[0][0].addr, S.ubo[0][0].size); dump("vertex uniform 1", S.ubo[0][1].addr, S.ubo[0][1].size); dump("fragment uniform 0", S.ubo[1][0].addr, S.ubo[1][0].size);
            std::string vs2; char t[60];
            for (uint32_t k = 0; k < 16 && vs2.size() < 500; k++) if (S.at[k].fmt) {
                const GpuStream& stt = S.st[S.at[k].stream & 15]; const Ubo& vb = S.vbuf[S.at[k].stream & 15];
                snprintf(t, sizeof t, "[attr %u fmt %u off %u stride %u:", k, S.at[k].fmt, S.at[k].offset, stt.stride); vs2 += t;
                for (int v = 0; v < 4; v++) { uint32_t a = vb.addr + (uint32_t)((gl + v) * stt.stride) + S.at[k].offset; if (!M.readable(a, 16)) { vs2 += " ?"; continue; } for (int c = 0; c < 4; c++) { float f; memcpy(&f, M.base + a + 4 * c, 4); snprintf(t, sizeof t, " %.4g", f); vs2 += t; } vs2 += " |"; }
                vs2 += "] ";
            }
            std::string is; for (size_t i = 0; i < idx.size() && i < 12; i++) { snprintf(t, sizeof t, "%u ", idx[i]); is += t; }
            host_log("gpu: diag draw %u: vertices %s| first indices (after quad expansion) %s| index count %zu, first vertex %lld", g_diag_n, vs2.c_str(), is.c_str(), idx.size(), (long long)gl);
        }
        host_log("gpu: diag draw %u: first vertex attribute %s| vertex uniform 0 (addr %08x size %u) %s| vertex uniform 1 (addr %08x size %u) %s| fragment uniform 0 (addr %08x size %u) %s",
            g_diag_n, vb0, S.ubo[0][0].addr, S.ubo[0][0].size, u0, S.ubo[0][1].addr, S.ubo[0][1].size, u1, S.ubo[1][0].addr, S.ubo[1][0].size, fu0);
    }
    float bcv[4] = {S.bc[0], S.bc[1], S.bc[2], S.bc[3]};
    if (tintRGB) { bcv[0] = ((tintRGB >> 16) & 255) / 255.f; bcv[1] = ((tintRGB >> 8) & 255) / 255.f; bcv[2] = (tintRGB & 255) / 255.f; static int nt; if (nt++ < 6) host_log("gpu: patch 303: a key picture is drawn with its colour %06x", tintRGB); }
    vkCmdSetViewport(cb, 0, 1, &v); vkCmdSetScissor(cb, 0, 1, &sc); vkCmdSetBlendConstants(cb, bcv);
    vkCmdSetDepthBias(cb, S.pu, 0.0f, S.pf); vkCmdSetStencilReference(cb, VK_STENCIL_FACE_FRONT_BIT, S.stRef[0]); vkCmdSetStencilReference(cb, VK_STENCIL_FACE_BACK_BIT, S.stRef[1]);
    if (haveIdx) {
        vkCmdBindIndexBuffer(cb, sl.buf, ioff, itype);
        vkCmdDrawIndexed(cb, drawCount, instances, 0, quads ? (int32_t)-gl + baseVertex : baseVertex - (int32_t)gl, baseInstance);
    } else {
        vkCmdDraw(cb, count, instances, 0, baseInstance);
    }
    g_draws++; g_pass_draws++; if (S.nrt) { g_rt_draws[S.rt[0].id]++; g_frame_rt[S.rt[0].id]++; }
}
}  // namespace
bool gpu_write_texels(uint32_t key, int32_t rx, int32_t ry, int32_t rz, int32_t rw, int32_t rh, int32_t rd, uint32_t dataAddr, int32_t rowStride, int32_t imgStride) { return write_texels_impl(key, rx, ry, rz, rw, rh, rd, dataAddr, rowStride, imgStride); }

// ---- public entry points -------------------------------------------------------------------------
bool gpu_ready() { return g_ready; }

bool gpu_init(GpuMemory mem, GpuShaderLookup lookup) {
    if (!gfx_active()) return false;
    C = gfx_core(); M = mem; g_lookup = lookup; screenshots_reset();
    for (uint32_t i = 0; i < C->mem.memoryHeapCount; i++) host_log("vulkan: memory heap %u: %llu MB%s", i, (unsigned long long)(C->mem.memoryHeaps[i].size >> 20), (C->mem.memoryHeaps[i].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) ? " (on the card)" : " (system)");
    for (uint32_t i = 0; i < C->mem.memoryTypeCount; i++) { VkMemoryPropertyFlags f = C->mem.memoryTypes[i].propertyFlags;
        host_log("vulkan: memory type %u: heap %u%s%s%s%s", i, C->mem.memoryTypes[i].heapIndex, (f & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) ? " device-local" : "", (f & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) ? " cpu-visible" : "", (f & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) ? " coherent" : "", (f & VK_MEMORY_PROPERTY_HOST_CACHED_BIT) ? " cached" : ""); }
    for (auto& s : slots) {
        void* m;
        if (!make_buffer(UPLOAD_BYTES, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT | (C->bda ? VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT : 0), true, &s.buf, &s.mem, &m)) { host_log("gpu: cannot allocate upload memory"); return false; }
        s.map = (uint8_t*)m;
        VkDescriptorPoolSize ps[2] = {{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, MAX_SETS * UBO_BINDINGS}, {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, MAX_SETS * TEX_BINDINGS}};
        VkDescriptorPoolCreateInfo pi = {VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        pi.maxSets = MAX_SETS; pi.poolSizeCount = 2; pi.pPoolSizes = ps;
        if (vkCreateDescriptorPool(C->dev, &pi, nullptr, &s.dpool) != VK_SUCCESS) { host_log("gpu: cannot create descriptor pool"); return false; }
    }
    void* zm;
    if (!make_buffer(65536, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, true, &zeroBuf, &zeroMem, &zm)) return false;
    memset(zm, 0, 65536);
    {   // patch 265: the value a vertex shader gets for an attribute the game never set (it was always 0,0,0,0). NSMBUD_DUMMYV="r,g,b,a" changes it for testing.
        float dv[4] = {0, 0, 0, 0}; if (const char* e = getenv("NSMBUD_DUMMYV")) sscanf(e, "%f,%f,%f,%f", &dv[0], &dv[1], &dv[2], &dv[3]);
        const bool envSet = getenv("NSMBUD_DUMMYV") != nullptr; float ones[4] = {1, 1, 1, 1};
        memcpy((uint8_t*)zm + 32768, dv, 16); memcpy((uint8_t*)zm + 32784, envSet ? dv : ones, 16);      // patch 267: 32768 is what an unset attribute reads; 32784 is what the sky wisp's colour attribute reads (white)
        host_log("gpu: patch 265: an attribute the game never sets reads %g %g %g %g (the sky wisp colour reads 1 1 1 1 unless NSMBUD_DUMMYV is set)", dv[0], dv[1], dv[2], dv[3]);
    }
    VkDescriptorSetLayoutBinding lb[TEX_BINDINGS];
    for (int s = 0; s < 4; s++) {
        bool ubo = s < 2; VkShaderStageFlags stage = (s == 0 || s == 3) ? VK_SHADER_STAGE_VERTEX_BIT : VK_SHADER_STAGE_FRAGMENT_BIT;
        uint32_t n = ubo ? UBO_BINDINGS : TEX_BINDINGS;
        for (uint32_t i = 0; i < n; i++) lb[i] = {i, ubo ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER : VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, stage, nullptr};
        VkDescriptorSetLayoutCreateInfo li = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO}; li.bindingCount = n; li.pBindings = lb;
        if (vkCreateDescriptorSetLayout(C->dev, &li, nullptr, &setLayout[s]) != VK_SUCCESS) return false;
    }
    VkPipelineLayoutCreateInfo pl = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO}; pl.setLayoutCount = 4; pl.pSetLayouts = setLayout;
    if (vkCreatePipelineLayout(C->dev, &pl, nullptr, &pipeLayout) != VK_SUCCESS) return false;
    VkSamplerCreateInfo sci = {VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    sci.magFilter = sci.minFilter = VK_FILTER_LINEAR; sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
    sci.addressModeU = sci.addressModeV = sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT; sci.maxLod = 16.0f;
    if (vkCreateSampler(C->dev, &sci, nullptr, &g_sampler) != VK_SUCCESS) return false;
    g_ready = true;
    host_log("gpu: ready (upload memory %u MB per frame)", UPLOAD_BYTES >> 20);
    return true;
}

void loader_prof_report(double frames, double fps);   // loader.cpp (patch 287)
void gpu_on_frame_begin(uint32_t slot) {
    cur = slot;
    if (!g_ready) return;
    g_stat_bytes += slots[cur].used; g_stat_draws += g_draws; g_stat_skipped += g_skipped;
    ++g_stat_frames;
    double el = prof_since(g_prof_t0);
    if (el >= 3000.0) {     // a timing line every 3 seconds
        double n = g_stat_frames ? g_stat_frames : 1;
        host_log("gpu: %.1f fps | per frame: %.0f draws, %.0f skipped, %.1f MB up | ms/frame: replay %.1f (fence wait %.1f, pipelines %.1f for %u new, shaders %.1f, descriptors %.1f) acquire %.1f present %.1f | memory checks %llu, slow %llu | skips [count %llu, shader %llu, global %llu, pass %llu, index %llu, idxmem %llu, vertmem %llu, pipeline %llu, sets %llu, alloc %llu, vbuf %llu] | texture pool registrations %llu | images: %zu alive, %llu freed, %llu allocation failures | textures: %llu looked up (%llu unbound), %llu found in pool, %llu are render targets | game: %llu draws recorded, %llu buffers run (%llu extra, %llu unknown), %llu commands, %llu render-target samples",
                 g_stat_frames * 1000.0 / el, (double)g_stat_draws / n, (double)g_stat_skipped / n, (double)g_stat_bytes / n / 1048576.0,
                 g_stat_ms / n, g_prof_fence_ms / n, g_prof_pipe_ms / n, g_prof_pipes, g_prof_shader_ms / n, g_prof_desc_ms / n, g_prof_acquire_ms / n, g_prof_present_ms / n,
                 (unsigned long long)g_readable_calls, (unsigned long long)g_readable_queries,
                 (unsigned long long)g_skip_why[0], (unsigned long long)g_skip_why[1], (unsigned long long)g_skip_why[2], (unsigned long long)g_skip_why[3], (unsigned long long)g_skip_why[4], (unsigned long long)g_skip_why[5], (unsigned long long)g_skip_why[6], (unsigned long long)g_skip_why[7], (unsigned long long)g_skip_why[8], (unsigned long long)g_skip_why[9], (unsigned long long)g_skip_why[10],
                 (unsigned long long)g_nvn_pool_regs, g_imgs.size(), (unsigned long long)g_freed, (unsigned long long)g_alloc_fail, (unsigned long long)g_tex_q, (unsigned long long)g_tex_zero, (unsigned long long)g_tex_pool, (unsigned long long)g_tex_img,
                 (unsigned long long)g_nvn_rec_draws, (unsigned long long)g_nvn_submitted, (unsigned long long)g_nvn_extra, (unsigned long long)g_nvn_missing, (unsigned long long)g_nvn_cmds, (unsigned long long)g_prof_rt_samples);
        loader_prof_report(n, g_stat_frames * 1000.0 / el);
        { char bad[160] = ""; for (auto& kv : g_ft_bad_fmt) { char q[40]; snprintf(q, sizeof q, "%u:%u ", kv.first, kv.second); if (strlen(bad) + strlen(q) < sizeof bad) strcat(bad, q); }
          host_log("gpu: file textures: %llu decoded (%.1f MB of source data), %llu refreshed after the game changed them, %llu cannot be decoded (format:count %s), %zu alive, %llu times the upload room ran out",
                   (unsigned long long)g_ft_made, (double)g_ft_bytes / 1048576.0, (unsigned long long)g_ft_redone, (unsigned long long)g_ft_failed, bad[0] ? bad : "none", g_filetex.size(), (unsigned long long)g_ft_nomem); }
        g_stat_frames = 0; g_stat_bytes = g_stat_draws = g_stat_skipped = 0; g_stat_ms = 0;
        g_prof_fence_ms = g_prof_acquire_ms = g_prof_present_ms = g_prof_pipe_ms = g_prof_shader_ms = g_prof_desc_ms = 0; g_prof_pipes = 0;
        g_readable_calls = g_readable_queries = 0; g_nvn_rec_draws = g_nvn_submitted = g_nvn_missing = g_nvn_cmds = g_nvn_extra = 0; g_prof_rt_samples = 0; memset(g_skip_why, 0, sizeof g_skip_why); g_tex_q = g_tex_pool = g_tex_img = g_tex_zero = 0; g_prof_t0 = std::chrono::steady_clock::now();
    }
    if (g_tex_dump_pending && g_frame_no % 600 == 599) { g_tex_dump_pending = false; zip_screenshots(); }
    if (g_hiccup) { g_hiccup = 0; host_log("F4: pausing this frame for 0.3 s, with no logging, to see whether a slow frame alone changes the game"); std::this_thread::sleep_for(std::chrono::milliseconds(300)); }
    if (g_burst > 0) { g_burst--; if (!g_shot_req && !g_grab.pending) { g_shot_req = 1; g_burst_req = true; } }
    if (g_strip) { host_log("strip: frame %llu: %u draws, %u passes, big-target textures sampled %u (placeholder 4x4 %u, not found %u, render targets %u), last display source %08x", (unsigned long long)g_frame_no, g_draw_idx, (unsigned)(g_pass_no - g_strip_pass0), g_tc_used, g_tc_ph, g_tc_null, g_tc_target[0], g_blit_src); g_strip_pass0 = g_pass_no; g_tc_used = g_tc_null = g_tc_ph = g_tc_target[0] = 0; if (--g_strip == 0) host_log("strip: done"); }
    if (g_chk_on) {   // patch 276: did the game rewrite any block we used in this frame before the frame was over?
        uint32_t cu = 0, cv = 0; std::string first;
        for (const ChkRec& r : g_chk) if (M.readable(r.addr, r.bytes) && chk_hash(M.base + r.addr, r.bytes) != r.hash) {
            if (r.kind) cv++; else cu++;
            if (g_chk_lines < 80 && first.size() < 400) { char q[96]; snprintf(q, sizeof q, "%s %08x(vs %08x%s) ", r.kind ? "vertex" : "uniform", r.addr, r.vs, r.draw != 0xffffffffu ? "" : ""); first += q; } }
        g_chk_changed_u += cu; g_chk_changed_v += cv;
        if (cu + cv) { g_chk_bad_frames++; if (g_chk_lines++ < 80) host_log("gpu: patch 276: frame %llu: %u uniform and %u vertex blocks were rewritten by the game before the frame ended (of %zu copied): %s", (unsigned long long)g_frame_no, cu, cv, g_chk.size(), first.c_str()); }
        if (g_frame_no % 600 == 0) host_log("gpu: patch 276: data check totals at frame %llu: %llu copies, %llu torn while copying, %llu uniform and %llu vertex blocks rewritten before frame end, in %llu frames", (unsigned long long)g_frame_no, (unsigned long long)g_chk_copies, (unsigned long long)g_chk_torn, (unsigned long long)g_chk_changed_u, (unsigned long long)g_chk_changed_v, (unsigned long long)g_chk_bad_frames);
        g_chk.clear(); }
    g_frame_no++; g_frame_rt.clear(); g_scene_best = 0; g_draws_last_frame = g_draw_idx; g_draw_idx = 0;
    if (false && g_gpu_trace_req == 0 && (g_frame_no == 70 || g_frame_no == 500 || g_frame_no == 800 || g_frame_no == 5200 || g_frame_no == 8000 || g_frame_no == 11000 || g_frame_no == 14000)) g_gpu_trace_req = 1;      // patch 222: the traces without pressing F6 are off (they made the game stutter);      // two traces without pressing F6, while the title waits
    if (g_atlas_req) { g_atlas_req = 0; dump_font_atlases(); g_f6_frame = g_frame_no; }
    if (g_gpu_trace_req == 1) { g_gpu_trace_req = 2; g_trace_frame = g_frame_no; g_trace_n = 0; g_trace_dump = 0; host_log("gpu: trace of frame %llu starts (wrap reading %d)", (unsigned long long)g_frame_no, g_gpu_wrap_alt); }
    g_trace_on = g_gpu_trace_req == 2 && g_frame_no == g_trace_frame;
    if (g_gpu_trace_req == 2 && g_frame_no > g_trace_frame) { g_gpu_trace_req = 0; host_log("gpu: trace of frame %llu ends: %u draws listed", (unsigned long long)g_trace_frame, g_trace_n); }
    if (g_diag_enabled && g_frame_no % 240 == g_diag_at) { g_variant = (uint32_t)((g_frame_no / 240) % 4); host_log("gpu: diag variant %u at frame %llu (0 normal, 1 no culling, 2 no culling and no render-target sampling, 3 opposite winding)", g_variant, (unsigned long long)g_frame_no); g_diag_on = true; g_diag_n = 0; g_diag_budget.clear(); g_rt_draws.clear(); g_chain_seen.clear(); g_chain_n = 0; g_pass_no = 0; }
    if (g_diag_enabled && g_diag_on && g_frame_no % 240 == g_diag_at + 1) {
        g_diag_on = false; g_variant = 0;
        for (auto& kv : g_rt_draws) { auto it = g_imgs.find(kv.first); host_log("gpu: diag frame: %u draws went into target %08x (%ux%u, game format %u)%s", kv.second, kv.first, it == g_imgs.end() ? 0 : it->second.w, it == g_imgs.end() ? 0 : it->second.h, it == g_imgs.end() ? 0 : it->second.nvnFmt, kv.first == g_display ? " <- the window picture" : ""); }
    }
    if (g_grab.pending && g_frame_no >= g_grab.frame + GFX_FRAMES + 2) grab_finish();
    if (g_pcPending && g_frame_no >= g_pcFrame + GFX_FRAMES + 2) pc_finish();
    if (g_f6_pending && g_frame_no >= g_f6_done + GFX_FRAMES + 2) f6_finish();
    sweep_tick();
    g_lp_on = false;      // patch 222: off
    if (g_lpPending && !g_lp_on && g_frame_no >= g_lpFrame + GFX_FRAMES + 2) lp_finish();
    for (size_t i = 0; i < g_dead.size();) { if (g_dead[i].frame + GFX_FRAMES + 1 < g_frame_no) { vkDestroyImageView(C->dev, g_dead[i].view, nullptr); for (auto v : g_dead[i].extra) vkDestroyImageView(C->dev, v, nullptr); vkDestroyImage(C->dev, g_dead[i].img, nullptr); vkFreeMemory(C->dev, g_dead[i].mem, nullptr); g_dead[i] = g_dead.back(); g_dead.pop_back(); g_freed++; } else i++; }
    slots[cur].used = 0; g_sbo_cache.clear();
    if (slots[cur].sets) { vkResetDescriptorPool(C->dev, slots[cur].dpool, 0); slots[cur].sets = 0; }
    S.rendering = false;
    if (g_trace && (g_draws || g_skipped)) host_log("gpu: previous frame: %u draws, %u skipped", g_draws, g_skipped);
    g_draws = g_skipped = 0;
}

void gpu_set_display(uint32_t id) { g_display = id; }
void gpu_free_image(uint32_t key) {
    if (!g_ready) return;
    { auto ft = g_filetex.find(key); if (ft != g_filetex.end()) { if (ft->second.ok) { Dead dd = {ft->second.im.img, ft->second.im.view, ft->second.im.mem, g_frame_no}; for (auto& sv : ft->second.im.swzViews) dd.extra.push_back(sv.second); g_dead.push_back(dd); } g_filetex.erase(ft); return; } }
    auto it = g_imgs.find(key); if (it == g_imgs.end() || key == g_display) return;
    if (S.rendering) { for (uint32_t k = 0; k < 5; k++) if (S.rt[k].id == key) return; }
    Img& im = it->second;
    for (uint32_t k = 0; k < 4; k++) if (S.colorImg[k] == &im) return;      // a render pass still points at it: keep it
    if (S.depthImg == &im) return;
    { Dead dd = {im.img, im.view, im.mem, g_frame_no}; if (im.sampView) dd.extra.push_back(im.sampView); for (auto& sv : im.swzViews) dd.extra.push_back(sv.second); g_dead.push_back(dd); } g_imgs.erase(it);
}

void gpu_execute(const GpuCmd* cmds, size_t count) {
    if (!g_ready) return;
    struct Timer { std::chrono::steady_clock::time_point t0 = std::chrono::steady_clock::now(); ~Timer() { g_stat_ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count(); } } timer;
    gfx_frame_cb();            // makes sure the frame has begun (and its upload memory is free)
    if (!S.rendering) ensure_dummy();      // uploads must not happen inside a rendering pass
    for (size_t i = 0; i < count; i++) {
        const GpuCmd& c = cmds[i];
        switch (c.op) {
            case G_RT:
                end_rendering();
                for (int k = 0; k < 5; k++) S.rt[k] = c.rt[k];
                S.nrt = c.u[0];
                break;
            case G_VIEWPORT: for (int k = 0; k < 4; k++) S.vp[k] = (int32_t)c.u[k]; break;
            case G_SCISSOR: for (int k = 0; k < 4; k++) S.sc[k] = (int32_t)c.u[k]; break;
            case G_CLEAR_COLOR: {
                if (!begin_rendering()) break;
                uint32_t t = c.u[0]; if (t >= S.nrt) break;
                if (g_trace_on) host_log("gpu: trace clear colour of target %u (%08x %ux%u) to %.3f %.3f %.3f %.3f, after trace draw %u", t, S.rt[t].id, S.rt[t].w, S.rt[t].h, c.f[0], c.f[1], c.f[2], c.f[3], g_trace_n);
                VkClearAttachment ca = {}; ca.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT; ca.colorAttachment = t;
                ca.clearValue.color = {{c.f[0], c.f[1], c.f[2], c.f[3]}};
                Img* im = S.colorImg[t]; if (!im) break;
                VkClearRect cr = {{{0, 0}, {im->w, im->h}}, 0, 1};
                vkCmdClearAttachments(gfx_frame_cb(), 1, &ca, 1, &cr);
                break; }
            case G_CLEAR_DEPTH: {
                if (!begin_rendering() || !S.depthImg) break;
                VkClearAttachment ca = {}; ca.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT | (S.depthImg->fmt == VK_FORMAT_D32_SFLOAT_S8_UINT ? VK_IMAGE_ASPECT_STENCIL_BIT : 0);
                ca.clearValue.depthStencil = {c.f[0], c.u[1]};
                VkClearRect cr = {{{0, 0}, {S.depthImg->w, S.depthImg->h}}, 0, 1};
                vkCmdClearAttachments(gfx_frame_cb(), 1, &ca, 1, &cr);
                break; }
            case G_PROGRAM: S.vs = c.u[0]; S.fs = c.u[1]; break;
            case G_SBO: if (c.u[0] < 2 && c.u[1] < 16) S.sbo[c.u[0]][c.u[1]] = {c.u[2], c.u[3]}; break;
            case G_UBO: if (c.u[0] < 2 && c.u[1] < UBO_BINDINGS) S.ubo[c.u[0]][c.u[1]] = {c.u[2], c.u[3]}; break;
            case G_UBO_UPDATE:
                { static uint32_t& wi = g_ubo_upd_n; g_ubo_upd[wi % 64] = {c.u[0] + c.u[1], (uint32_t)c.blob.size(), (uint32_t)g_frame_no}; wi++; }   // patch 211: remember the last inline uniform updates
                if (!c.blob.empty() && M.readable(c.u[0] + c.u[1], (uint32_t)c.blob.size())) memcpy(M.base + c.u[0] + c.u[1], c.blob.data(), c.blob.size());
                break;
            case G_VBUF: if (c.u[0] < 16) S.vbuf[c.u[0]] = {c.u[1], c.u[2]}; break;
            case G_ATTRIBS: if (c.blob.size() >= sizeof S.at) memcpy(S.at, c.blob.data(), sizeof S.at); break;
            case G_STREAMS: if (c.blob.size() >= sizeof S.st) memcpy(S.st, c.blob.data(), sizeof S.st); break;
            case G_BLEND: S.blend = c.blend; break;
            case G_DEPTH: S.depth = c.depth; break;
            case G_STENCIL: for (int i = 0; i < 2; i++) if (c.u[0] >> i & 1) { uint8_t v = (uint8_t)(c.u[2] & 0xff); if (c.u[1] == 0) S.stRef[i] = v; else if (c.u[1] == 1) S.stCmp[i] = v; else S.stWr[i] = v; } break;
            case G_POLYOFF: S.pf = c.f[0]; S.pu = c.f[1]; break;
            case G_RASTER: S.ras = c.raster; break;
            case G_BLEND_COLOR: for (int k = 0; k < 4; k++) S.bc[k] = c.f[k]; break;
            case G_TEX: if (c.u[0] < 2 && c.u[1] < TEX_BINDINGS) { S.tex[c.u[0]][c.u[1]] = c.u[2]; S.texObj[c.u[0]][c.u[1]] = c.u[3]; S.texSwz[c.u[0]][c.u[1]] = c.u[4]; } break;
            case G_DRAW_ELEMENTS: draw(c, true); break;
            case G_DRAW_ARRAYS: draw(c, false); break;
        }
    }
}


namespace {
// ---- screen grabs: every few seconds the picture in the window (and what it was made from) is saved to logs\screen.png / logs\scene.png ----
VkBuffer g_grabBuf[2]; VkDeviceMemory g_grabMem[2]; uint8_t* g_grabMap[2]; bool g_grabReady = false;
const VkDeviceSize GRAB_BYTES = 3840u * 2160u * 4u;      // patch 350: was 1920 x 1080, which left every F12 picture undone on a bigger window or a render scale above 1
bool grab_init() {
    if (g_grabReady) return true;
    for (int i = 0; i < 2; i++) {
        VkBufferCreateInfo bi = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO}; bi.size = GRAB_BYTES; bi.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT; bi.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        if (vkCreateBuffer(C->dev, &bi, nullptr, &g_grabBuf[i]) != VK_SUCCESS) return false;
        VkMemoryRequirements rq; vkGetBufferMemoryRequirements(C->dev, g_grabBuf[i], &rq);
        const VkMemoryPropertyFlags want[2] = {VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT};
        bool done = false;
        for (int k = 0; k < 2 && !done; k++) {
            uint32_t t = find_mem(rq.memoryTypeBits, want[k]); if (t == ~0u) continue;
            VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO}; ai.allocationSize = rq.size; ai.memoryTypeIndex = t;
            if (vkAllocateMemory(C->dev, &ai, nullptr, &g_grabMem[i]) != VK_SUCCESS) continue;
            vkBindBufferMemory(C->dev, g_grabBuf[i], g_grabMem[i], 0);
            void* p = nullptr; if (vkMapMemory(C->dev, g_grabMem[i], 0, VK_WHOLE_SIZE, 0, &p) != VK_SUCCESS) { vkFreeMemory(C->dev, g_grabMem[i], nullptr); continue; }
            g_grabMap[i] = (uint8_t*)p; done = true;
        }
        if (!done) return false;
    }
    return g_grabReady = true;
}
uint32_t crc32_of(const uint8_t* d, size_t n, uint32_t crc = 0) {
    static uint32_t tab[256]; static bool init = false;
    if (!init) { for (uint32_t i = 0; i < 256; i++) { uint32_t c = i; for (int k = 0; k < 8; k++) c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1; tab[i] = c; } init = true; }
    crc = ~crc; for (size_t i = 0; i < n; i++) crc = tab[(crc ^ d[i]) & 255] ^ (crc >> 8); return ~crc;
}
void put_be32(std::vector<uint8_t>& v, uint32_t x) { v.push_back(x >> 24); v.push_back(x >> 16); v.push_back(x >> 8); v.push_back(x); }
void png_chunk(FILE* f, const char* type, const std::vector<uint8_t>& data) {
    std::vector<uint8_t> h; put_be32(h, (uint32_t)data.size()); fwrite(h.data(), 1, 4, f);
    std::vector<uint8_t> td(type, type + 4); td.insert(td.end(), data.begin(), data.end());
    fwrite(td.data(), 1, td.size(), f);
    std::vector<uint8_t> c; put_be32(c, crc32_of(td.data(), td.size())); fwrite(c.data(), 1, 4, f);
}
// a PNG without compression (stored blocks), the picture halved in size so the file stays small

// ---- screenshots: every picture the game writes goes into the "screenshots" folder, and is also bundled into screenshots/a.screenshots.zip
static uint32_t crc32_buf(const uint8_t* p, size_t n) {
    static uint32_t t[256]; static bool init = false;
    if (!init) { for (uint32_t i = 0; i < 256; i++) { uint32_t c = i; for (int k = 0; k < 8; k++) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1; t[i] = c; } init = true; }
    uint32_t c = ~0u; for (size_t i = 0; i < n; i++) c = t[(c ^ p[i]) & 255] ^ (c >> 8); return ~c;
}
static void put16(std::string& o, uint32_t v) { o.push_back((char)(v & 255)); o.push_back((char)((v >> 8) & 255)); }
static void put32(std::string& o, uint32_t v) { put16(o, v & 0xffff); put16(o, v >> 16); }
void zip_screenshots() {
    if (!debug_pictures()) return;
    namespace fs = std::filesystem; std::error_code ec;
    std::vector<std::string> names;
    for (auto& e : fs::directory_iterator("screenshots", ec)) if (e.is_regular_file() && e.path().extension() == ".png") names.push_back(e.path().filename().string());
    if (names.empty()) return;
    std::sort(names.begin(), names.end());
    std::string out, cd; uint32_t count = 0;
    for (auto& n : names) {
        FILE* f = fopen(("screenshots/" + n).c_str(), "rb"); if (!f) continue;
        std::string data; char buf[65536]; size_t r; while ((r = fread(buf, 1, sizeof buf, f)) > 0) data.append(buf, r); fclose(f);
        uint32_t crc = crc32_buf((const uint8_t*)data.data(), data.size()), off = (uint32_t)out.size();
        put32(out, 0x04034b50); put16(out, 20); put16(out, 0); put16(out, 0); put16(out, 0); put16(out, 0x21); put32(out, crc); put32(out, (uint32_t)data.size()); put32(out, (uint32_t)data.size()); put16(out, (uint32_t)n.size()); put16(out, 0);
        out += n; out += data;
        put32(cd, 0x02014b50); put16(cd, 20); put16(cd, 20); put16(cd, 0); put16(cd, 0); put16(cd, 0); put16(cd, 0x21); put32(cd, crc); put32(cd, (uint32_t)data.size()); put32(cd, (uint32_t)data.size()); put16(cd, (uint32_t)n.size()); put16(cd, 0); put16(cd, 0); put16(cd, 0); put16(cd, 0); put32(cd, 0); put32(cd, off);
        cd += n; count++;
    }
    uint32_t cdOff = (uint32_t)out.size(); out += cd;
    put32(out, 0x06054b50); put16(out, 0); put16(out, 0); put16(out, count); put16(out, count); put32(out, (uint32_t)cd.size()); put32(out, cdOff); put16(out, 0);
    if (FILE* z = fopen("screenshots/a.screenshots.zip", "wb")) { fwrite(out.data(), 1, out.size(), z); fclose(z); }
}
void screenshots_reset() {
    if (!debug_pictures()) return;   // a player's F12 pictures are kept between runs
    namespace fs = std::filesystem; std::error_code ec; fs::create_directories("screenshots", ec);
    for (auto& e : fs::directory_iterator("screenshots", ec)) { auto x = e.path().extension(); if (x == ".png" || x == ".zip") fs::remove(e.path(), ec); }
}
bool write_png_half(const char* path, const uint8_t* rgba, uint32_t w, uint32_t h) {
    if (!debug_pictures()) return false;
    uint32_t ow = w / 2, oh = h / 2; if (!ow || !oh) return false;
    std::vector<uint8_t> raw; raw.reserve((size_t)oh * (ow * 3 + 1));
    for (uint32_t y = 0; y < oh; y++) {
        raw.push_back(0);
        for (uint32_t x = 0; x < ow; x++) for (int c = 0; c < 3; c++) {
            uint32_t s = 0; for (int dy = 0; dy < 2; dy++) for (int dx = 0; dx < 2; dx++) s += rgba[((size_t)(y * 2 + dy) * w + (x * 2 + dx)) * 4 + c];
            raw.push_back((uint8_t)(s / 4));
        }
    }
    std::vector<uint8_t> z; z.push_back(0x78); z.push_back(0x01);
    size_t pos = 0; uint32_t a = 1, b = 0;
    for (size_t i = 0; i < raw.size(); i++) { a = (a + raw[i]) % 65521; b = (b + a) % 65521; }
    while (pos < raw.size() || raw.empty()) {
        size_t n = std::min<size_t>(65535, raw.size() - pos); bool last = pos + n >= raw.size();
        z.push_back(last ? 1 : 0); z.push_back(n & 255); z.push_back(n >> 8); z.push_back(~n & 255); z.push_back((~n >> 8) & 255);
        z.insert(z.end(), raw.begin() + pos, raw.begin() + pos + n); pos += n; if (last) break;
    }
    put_be32(z, (b << 16) | a);
    FILE* f = fopen(path, "wb"); if (!f) return false;
    static const uint8_t sig[8] = {0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a}; fwrite(sig, 1, 8, f);
    std::vector<uint8_t> ih; put_be32(ih, ow); put_be32(ih, oh); ih.push_back(8); ih.push_back(2); ih.push_back(0); ih.push_back(0); ih.push_back(0);
    png_chunk(f, "IHDR", ih); png_chunk(f, "IDAT", z); png_chunk(f, "IEND", {});
    fclose(f); return true;
}

bool write_png_full(const char* path, const uint8_t* rgba, uint32_t w, uint32_t h) {      // patch 174: the same writer without the halving, for the F12 pictures
    if (!w || !h) return false;
    std::vector<uint8_t> raw; raw.reserve((size_t)h * (w * 3 + 1));
    for (uint32_t y = 0; y < h; y++) { raw.push_back(0); for (uint32_t x = 0; x < w; x++) for (int c = 0; c < 3; c++) raw.push_back(rgba[((size_t)y * w + x) * 4 + c]); }
    std::vector<uint8_t> z; z.push_back(0x78); z.push_back(0x01);
    size_t pos = 0; uint32_t a = 1, b = 0;
    for (size_t i = 0; i < raw.size(); i++) { a = (a + raw[i]) % 65521; b = (b + a) % 65521; }
    while (pos < raw.size()) {
        size_t n = std::min<size_t>(65535, raw.size() - pos); bool last = pos + n >= raw.size();
        z.push_back(last ? 1 : 0); z.push_back(n & 255); z.push_back(n >> 8); z.push_back(~n & 255); z.push_back((~n >> 8) & 255);
        z.insert(z.end(), raw.begin() + pos, raw.begin() + pos + n); pos += n; if (last) break;
    }
    put_be32(z, (b << 16) | a);
    FILE* f = fopen(path, "wb"); if (!f) return false;
    static const uint8_t sig[8] = {0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a}; fwrite(sig, 1, 8, f);
    std::vector<uint8_t> ih; put_be32(ih, w); put_be32(ih, h); ih.push_back(8); ih.push_back(2); ih.push_back(0); ih.push_back(0); ih.push_back(0);
    png_chunk(f, "IHDR", ih); png_chunk(f, "IDAT", z); png_chunk(f, "IEND", {});
    fclose(f); return true;
}

const int PC_MAX = 12;
struct PassCap { uint32_t id = 0, w = 0, h = 0, draws = 0, no = 0, variant = 0; bool ok = false; } g_pc[PC_MAX];
VkBuffer g_pcBuf[PC_MAX]; VkDeviceMemory g_pcMem[PC_MAX]; uint8_t* g_pcMap[PC_MAX]; bool g_pcReady = false; int g_pcN = 0;
bool pc_init() {
    if (g_pcReady) return true;
    for (int i = 0; i < PC_MAX; i++) {
        VkBufferCreateInfo bi = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO}; bi.size = GRAB_BYTES; bi.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT; bi.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        if (vkCreateBuffer(C->dev, &bi, nullptr, &g_pcBuf[i]) != VK_SUCCESS) return false;
        VkMemoryRequirements rq; vkGetBufferMemoryRequirements(C->dev, g_pcBuf[i], &rq);
        const VkMemoryPropertyFlags want[2] = {VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT};
        bool done = false;
        for (int k = 0; k < 2 && !done; k++) {
            uint32_t t = find_mem(rq.memoryTypeBits, want[k]); if (t == ~0u) continue;
            VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO}; ai.allocationSize = rq.size; ai.memoryTypeIndex = t;
            if (vkAllocateMemory(C->dev, &ai, nullptr, &g_pcMem[i]) != VK_SUCCESS) continue;
            vkBindBufferMemory(C->dev, g_pcBuf[i], g_pcMem[i], 0);
            void* p = nullptr; if (vkMapMemory(C->dev, g_pcMem[i], 0, VK_WHOLE_SIZE, 0, &p) != VK_SUCCESS) { vkFreeMemory(C->dev, g_pcMem[i], nullptr); continue; }
            g_pcMap[i] = (uint8_t*)p; done = true;
        }
        if (!done) return false;
    }
    return g_pcReady = true;
}
void pc_finish() {
    for (int i = 0; i < g_pcN; i++) {
        PassCap& pc = g_pc[i]; if (!pc.ok) continue;
        const uint8_t* p = g_pcMap[i]; uint64_t n = (uint64_t)pc.w * pc.h, sum[4] = {0, 0, 0, 0}, lit = 0; uint8_t mx[3] = {0, 0, 0};
        for (uint64_t k = 0; k < n; k++) { bool l = false; for (int c = 0; c < 4; c++) { uint8_t v = p[k * 4 + c]; sum[c] += v; if (c < 3) { if (v > mx[c]) mx[c] = v; if (v > 8) l = true; } } if (l) lit++; }
        char name[64]; snprintf(name, sizeof name, "screenshots/pass_v%u_%02d.png", pc.variant, i + 1);
        bool wrote = (lit * 200 > n) && write_png_half(name, p, pc.w, pc.h);
        host_log("gpu: diag pass %d [variant %u] (pass number %u of the frame): target %08x %ux%u, %u draws: average colour %llu %llu %llu alpha %llu, brightest %u %u %u, %.1f%% of pixels are not black%s%s",
                 i + 1, pc.variant, pc.no, pc.id, pc.w, pc.h, pc.draws, (unsigned long long)(sum[0] / n), (unsigned long long)(sum[1] / n), (unsigned long long)(sum[2] / n), (unsigned long long)(sum[3] / n), mx[0], mx[1], mx[2], 100.0 * lit / n, wrote ? ", saved to " : "", wrote ? name : "");
    }
    g_pcPending = false; g_pcN = 0;
    zip_screenshots();
}
void preview_update(Img* src, uint32_t id) {
    if (g_show_window_only || !src || src->depth || id == g_display || id == 0xfffffff0u || id == 0xfffffff1u) return;
    if (src->fmt != VK_FORMAT_R8G8B8A8_UNORM && src->fmt != VK_FORMAT_R8G8B8A8_SRGB) return;
    if (src->w < g_preview_min_w) return;
    uint32_t total = g_frame_rt[id];
    if (total < g_preview_min_draws) return;
    if (total >= g_scene_best) { g_scene_best = total; g_scene_id = id; }
    if (id != g_scene_id) return;
    GpuImageRef r; r.id = 0xfffffff1u; r.w = g_preview_min_w < 1280 ? src->gw : 1280; r.h = g_preview_min_w < 1280 ? src->gh : 720; r.fmt = 37;
    Img* pv = get_image(r); if (!pv) return;
    g_preview = pv;
    VkCommandBuffer cb = gfx_frame_cb();
    image_barrier(cb, *src, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
    image_barrier(cb, *pv, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
    VkImageBlit b = {};
    b.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}; b.srcOffsets[1] = {(int32_t)src->w, (int32_t)src->h, 1};
    b.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}; b.dstOffsets[1] = {(int32_t)pv->w, (int32_t)pv->h, 1};
    vkCmdBlitImage(cb, src->img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, pv->img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &b, VK_FILTER_LINEAR);
    pv->drawn = true; pv->fresh = false; g_preview_frame = g_frame_no;
    static uint64_t lastLog; if (g_frame_no >= lastLog + 600 || !lastLog) { lastLog = g_frame_no ? g_frame_no : 1; host_log("gpu: scene preview: copying the game's biggest drawing pass (target %08x, %ux%u, %u draws this frame) to show in the window", id, src->w, src->h, total); }
}
// ---- patch 136: look inside the small (48x48 and the like) lighting pictures the characters sample: the last picture each one holds in frames 505, 5205 and 8005 is copied back, written as a picture
// (enlarged 4 times, values above 1 shown as 1) and its average and brightest values are logged
const int LP_MAX = 28; const VkDeviceSize LP_SLOT = 32768;
struct LpCap { uint32_t id = 0, w = 0, h = 0, bp = 0; VkFormat fmt = VK_FORMAT_UNDEFINED; } g_lp[LP_MAX]; int g_lpN = 0;
VkBuffer g_lpBuf = VK_NULL_HANDLE; VkDeviceMemory g_lpMem = VK_NULL_HANDLE; uint8_t* g_lpMap = nullptr; bool g_lpReady = false;
bool lp_init() {
    if (g_lpReady) return true;
    VkBufferCreateInfo bi = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO}; bi.size = LP_SLOT * LP_MAX; bi.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT; bi.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (vkCreateBuffer(C->dev, &bi, nullptr, &g_lpBuf) != VK_SUCCESS) return false;
    VkMemoryRequirements rq; vkGetBufferMemoryRequirements(C->dev, g_lpBuf, &rq);
    VkPhysicalDeviceMemoryProperties mp; vkGetPhysicalDeviceMemoryProperties(C->phys, &mp);
    for (uint32_t t = 0; t < mp.memoryTypeCount; t++) {
        if (!(rq.memoryTypeBits & (1u << t))) continue;
        const VkMemoryPropertyFlags need = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT; if ((mp.memoryTypes[t].propertyFlags & need) != need) continue;
        VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO}; ai.allocationSize = rq.size; ai.memoryTypeIndex = t;
        if (vkAllocateMemory(C->dev, &ai, nullptr, &g_lpMem) != VK_SUCCESS) continue;
        vkBindBufferMemory(C->dev, g_lpBuf, g_lpMem, 0);
        void* p = nullptr; if (vkMapMemory(C->dev, g_lpMem, 0, VK_WHOLE_SIZE, 0, &p) != VK_SUCCESS) { vkFreeMemory(C->dev, g_lpMem, nullptr); g_lpMem = VK_NULL_HANDLE; continue; }
        g_lpMap = (uint8_t*)p; return g_lpReady = true;
    }
    return false;
}
void lp_capture(Img* im, uint32_t id) {
    if (!im || im->depth || id == 0xfffffff0u || im->w > 64 || im->h > 64 || im->w < 4) return;
    uint32_t bp = 0;
    switch (im->fmt) { case VK_FORMAT_R8G8B8A8_UNORM: case VK_FORMAT_R8G8B8A8_SRGB: case VK_FORMAT_B10G11R11_UFLOAT_PACK32: bp = 4; break; case VK_FORMAT_R16G16B16A16_SFLOAT: bp = 8; break; case VK_FORMAT_R8_UNORM: bp = 1; break; default: return; }
    if ((VkDeviceSize)im->w * im->h * bp > LP_SLOT || !lp_init()) return;
    int slot = -1; for (int i = 0; i < g_lpN; i++) if (g_lp[i].id == id) slot = i;
    if (slot < 0) { if (g_lpN >= LP_MAX) return; slot = g_lpN++; }
    VkCommandBuffer cb = gfx_frame_cb();
    image_barrier(cb, *im, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
    VkBufferImageCopy rg = {}; rg.bufferOffset = LP_SLOT * (VkDeviceSize)slot; rg.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}; rg.imageExtent = {im->w, im->h, 1};
    vkCmdCopyImageToBuffer(cb, im->img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, g_lpBuf, 1, &rg);
    g_lp[slot].id = id; g_lp[slot].w = im->w; g_lp[slot].h = im->h; g_lp[slot].bp = bp; g_lp[slot].fmt = im->fmt;
    g_lpFrame = g_frame_no; g_lpPending = true;
}
static float half_to_f(uint16_t h) { uint32_t e = (h >> 10) & 31, m = h & 1023; float v = e == 0 ? m / 1024.f * 6.103515625e-05f : e == 31 ? 65504.f : (1.f + m / 1024.f) * std::ldexp(1.f, (int)e - 15); return (h & 0x8000) ? -v : v; }
static float u11_to_f(uint32_t v) { uint32_t e = v >> 6, m = v & 63; return e == 0 ? m / 64.f * 6.103515625e-05f : e == 31 ? 65504.f : (1.f + m / 64.f) * std::ldexp(1.f, (int)e - 15); }
static float u10_to_f(uint32_t v) { uint32_t e = v >> 5, m = v & 31; return e == 0 ? m / 32.f * 6.103515625e-05f : e == 31 ? 65504.f : (1.f + m / 32.f) * std::ldexp(1.f, (int)e - 15); }
void lp_finish() {
    static int round = 0; round++;
    for (int i = 0; i < g_lpN; i++) {
        const LpCap& pc = g_lp[i]; const uint8_t* b = g_lpMap + LP_SLOT * (VkDeviceSize)i; uint32_t w = pc.w, h = pc.h;
        std::vector<float> f((size_t)w * h * 4);
        for (uint32_t k = 0; k < w * h; k++) {
            float* o = &f[(size_t)k * 4]; o[3] = 1.f;
            if (pc.fmt == VK_FORMAT_B10G11R11_UFLOAT_PACK32) { uint32_t v; memcpy(&v, b + k * 4, 4); o[0] = u11_to_f(v & 2047); o[1] = u11_to_f((v >> 11) & 2047); o[2] = u10_to_f(v >> 22); }
            else if (pc.fmt == VK_FORMAT_R16G16B16A16_SFLOAT) { uint16_t v[4]; memcpy(v, b + k * 8, 8); for (int c = 0; c < 4; c++) o[c] = half_to_f(v[c]); }
            else if (pc.fmt == VK_FORMAT_R8_UNORM) { o[0] = o[1] = o[2] = b[k] / 255.f; }
            else { for (int c = 0; c < 4; c++) o[c] = b[k * 4 + c] / 255.f; }
        }
        double sum[4] = {0, 0, 0, 0}; float mx[4] = {-1e9f, -1e9f, -1e9f, -1e9f}, mn[4] = {1e9f, 1e9f, 1e9f, 1e9f};
        for (uint32_t k = 0; k < w * h; k++) for (int c = 0; c < 4; c++) { float v = f[(size_t)k * 4 + c]; sum[c] += v; if (v > mx[c]) mx[c] = v; if (v < mn[c]) mn[c] = v; }
        const uint32_t S8 = 8; std::vector<uint8_t> big((size_t)w * S8 * h * S8 * 4);
        for (uint32_t y = 0; y < h * S8; y++) for (uint32_t x = 0; x < w * S8; x++) for (int c = 0; c < 4; c++) { float v = f[((size_t)(y / S8) * w + x / S8) * 4 + c]; v = v < 0 ? 0 : v > 1 ? 1 : v; big[((size_t)y * w * S8 + x) * 4 + c] = (uint8_t)(v * 255.f + 0.5f); }
        char name[96]; snprintf(name, sizeof name, "screenshots/probe_r%d_%08x_%ux%u.png", round, pc.id, w, h);
        bool ok = write_png_half(name, big.data(), w * S8, h * S8);
        uint32_t cx = (h / 2) * w + w / 2;
        host_log("gpu: probe round %d: target %08x %ux%u Vulkan format %d: average %.3f %.3f %.3f %.3f, lowest %.3f %.3f %.3f %.3f, highest %.3f %.3f %.3f %.3f, middle pixel %.3f %.3f %.3f %.3f%s",
                 round, pc.id, w, h, (int)pc.fmt, sum[0] / (w * h), sum[1] / (w * h), sum[2] / (w * h), sum[3] / (w * h), mn[0], mn[1], mn[2], mn[3], mx[0], mx[1], mx[2], mx[3], f[cx * 4], f[cx * 4 + 1], f[cx * 4 + 2], f[cx * 4 + 3], ok ? "" : " (picture not saved)");
    }
    g_lpN = 0; g_lpPending = false;
}

// ---- patch 170: F6 also saves a picture of every drawing pass of the traced frame (what each one holds when it ends), so the broken button icon can be followed from the label pictures to the window
const int F6_MAX = 48; const VkDeviceSize F6_BYTES = 112u << 20;
struct F6Cap { uint32_t id = 0, w = 0, h = 0, no = 0, afterDraw = 0, draws = 0; VkDeviceSize off = 0; } g_f6c[F6_MAX]; int g_f6N = 0; VkDeviceSize g_f6Used = 0;
VkBuffer g_f6Buf = VK_NULL_HANDLE; VkDeviceMemory g_f6Mem = VK_NULL_HANDLE; uint8_t* g_f6Map = nullptr; bool g_f6Ready = false;
bool f6_init() {
    if (g_f6Ready) return true;
    VkBufferCreateInfo bi = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO}; bi.size = F6_BYTES; bi.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT; bi.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (vkCreateBuffer(C->dev, &bi, nullptr, &g_f6Buf) != VK_SUCCESS) return false;
    VkMemoryRequirements rq; vkGetBufferMemoryRequirements(C->dev, g_f6Buf, &rq);
    VkPhysicalDeviceMemoryProperties mp; vkGetPhysicalDeviceMemoryProperties(C->phys, &mp);
    for (uint32_t t = 0; t < mp.memoryTypeCount; t++) {
        if (!(rq.memoryTypeBits & (1u << t))) continue;
        const VkMemoryPropertyFlags need = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT; if ((mp.memoryTypes[t].propertyFlags & need) != need) continue;
        VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO}; ai.allocationSize = rq.size; ai.memoryTypeIndex = t;
        if (vkAllocateMemory(C->dev, &ai, nullptr, &g_f6Mem) != VK_SUCCESS) continue;
        vkBindBufferMemory(C->dev, g_f6Buf, g_f6Mem, 0);
        void* pp = nullptr; if (vkMapMemory(C->dev, g_f6Mem, 0, VK_WHOLE_SIZE, 0, &pp) != VK_SUCCESS) { vkFreeMemory(C->dev, g_f6Mem, nullptr); g_f6Mem = VK_NULL_HANDLE; continue; }
        g_f6Map = (uint8_t*)pp; return g_f6Ready = true;
    }
    return false;
}
void f6_capture(Img* im, uint32_t id) {
    if (!im || im->depth || id == 0xfffffff0u || g_f6N >= F6_MAX || im->w < 8 || im->h < 8) return;
    if (im->fmt != VK_FORMAT_R8G8B8A8_UNORM && im->fmt != VK_FORMAT_R8G8B8A8_SRGB) return;
    VkDeviceSize need = (VkDeviceSize)im->w * im->h * 4; if (g_f6Used + need > F6_BYTES || !f6_init()) return;
    VkCommandBuffer cb = gfx_frame_cb();
    image_barrier(cb, *im, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
    VkBufferImageCopy rg = {}; rg.bufferOffset = g_f6Used; rg.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}; rg.imageExtent = {im->w, im->h, 1};
    vkCmdCopyImageToBuffer(cb, im->img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, g_f6Buf, 1, &rg);
    F6Cap& c = g_f6c[g_f6N++]; c.id = id; c.w = im->w; c.h = im->h; c.no = g_pass_no; c.afterDraw = g_trace_n; c.draws = g_pass_draws; c.off = g_f6Used; g_f6Used += need;
    g_f6_done = g_frame_no; g_f6_pending = true;
}
void f6_finish() {
    for (int i = 0; i < g_f6N; i++) {
        const F6Cap& c = g_f6c[i]; const uint8_t* p = g_f6Map + c.off; uint64_t n = (uint64_t)c.w * c.h, lit = 0;
        for (uint64_t k = 0; k < n; k++) if (p[k * 4] > 8 || p[k * 4 + 1] > 8 || p[k * 4 + 2] > 8) lit++;
        // the picture writer halves what it is given, so every pixel is written twice each way to keep the real size
        std::vector<uint8_t> big((size_t)c.w * 2 * c.h * 2 * 4);
        for (uint32_t y = 0; y < c.h * 2; y++) for (uint32_t x = 0; x < c.w * 2; x++) memcpy(&big[((size_t)y * c.w * 2 + x) * 4], p + ((size_t)(y / 2) * c.w + x / 2) * 4, 4);
        char name[96]; snprintf(name, sizeof name, "screenshots/f6_f%llu_p%02d_%08x_%ux%u.png", (unsigned long long)g_f6_frame, i + 1, c.id, c.w, c.h);      // patch 173: the frame number is in the name, so one F6 press never overwrites another
        bool wrote = write_png_half(name, big.data(), c.w * 2, c.h * 2);
        host_log("gpu: F6 pass %d (pass %u): target %08x %ux%u, %u draws, finished after trace draw %u, %.1f%% of pixels are not black%s%s", i + 1, c.no, c.id, c.w, c.h, c.draws, c.afterDraw, 100.0 * lit / n, wrote ? ", saved to " : ", could not be saved", wrote ? name : "");
    }
    g_f6N = 0; g_f6Used = 0; g_f6_pending = false; zip_screenshots();
}
void pc_capture(Img* im, uint32_t id, uint32_t drawsInPass) {
    if (g_pcN >= PC_MAX || !im || im->depth || id == 0xfffffff0u || (uint64_t)im->w * im->h < 150000) return;   // small targets (icons, 48x48 bakes) are not interesting
    if (im->fmt != VK_FORMAT_R8G8B8A8_UNORM && im->fmt != VK_FORMAT_R8G8B8A8_SRGB) return;
    if ((VkDeviceSize)im->w * im->h * 4 > GRAB_BYTES || !pc_init()) return;
    VkCommandBuffer cb = gfx_frame_cb();
    image_barrier(cb, *im, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
    VkBufferImageCopy rg = {}; rg.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}; rg.imageExtent = {im->w, im->h, 1};
    vkCmdCopyImageToBuffer(cb, im->img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, g_pcBuf[g_pcN], 1, &rg);
    PassCap& pc = g_pc[g_pcN++]; pc.id = id; pc.w = im->w; pc.h = im->h; pc.draws = drawsInPass; pc.no = g_pass_no; pc.variant = g_variant; pc.ok = true;
    g_pcFrame = g_frame_no; g_pcPending = true;
}
void sweep_tick() {
    if (g_sweep_req) {
        const int reqKind = g_sweep_req; g_sweep_req = 0; g_sw_manual = (reqKind == 2);
        if (g_sw_state == 0) { g_sw_state = 1; g_sw_kinds.clear(); g_sw_seen.clear(); g_sw_collect = true; g_sw_hide = 0; g_sw_at = g_frame_no; g_sw_idx = 0; host_log("F3: the draw finder starts: it gathers the draw groups of the scene (keep the picture still for about a minute)"); }
        else { g_sw_state = 0; g_sw_hide = 0; g_sw_collect = false; host_log("F3: the draw finder stops"); }
    }
    if (g_sw_state == 1 && g_frame_no >= g_sw_at + 3) {
        g_sw_collect = false;
        host_log("F3: the draw finder found %u draw groups in the scene", (unsigned)g_sw_kinds.size());
        if (g_sw_kinds.empty()) g_sw_state = 0; else if (g_sw_manual) { g_sw_state = 6; g_sw_idx = 0; host_log_hi("MANUAL DRAW FINDER READY: Page Down hides the next draw group, Page Up the previous one, End shows everything. Watch the streak and tell me the group number where it disappears."); } else { g_sw_state = 2; g_sw_at = g_frame_no; }
    }
    if (g_sw_state == 6 && g_sweep_step) {
        const int st = g_sweep_step; g_sweep_step = 0; const int n = (int)g_sw_kinds.size();
        if (st == 99) { g_sw_hide = 0; host_log("manual draw finder: nothing hidden"); }
        else { int k = (int)g_sw_idx + st; if (g_sw_hide == 0 && st > 0) k = (int)g_sw_idx; if (k < 0) k = n - 1; if (k >= n) k = 0; g_sw_idx = (size_t)k;
               const SwKind& kd = g_sw_kinds[k]; g_sw_hide = kd.key; host_log("manual draw finder: hiding group %d of %d: shaders %08x %08x, %u vertices x%u", k + 1, n, kd.vs, kd.fs, kd.count, kd.inst); }
    }
}
void sweep_result() {
    if (!g_grab.ok[0]) { host_log("F3: the window picture could not be copied, the draw finder stops"); g_sw_state = 0; g_sw_hide = 0; return; }
    const uint32_t w = g_grab.w[0], h = g_grab.h[0]; const uint8_t* p = g_grabMap[0];
    int32_t cx = 0, cy = 0, cw = (int32_t)w, ch = (int32_t)h;
    if (g_grab.crop[2] > 0 && g_grab.crop[3] > 0) { cx = std::max(0, g_grab.crop[0]); cy = std::max(0, g_grab.crop[1]); cw = std::min(g_grab.crop[2], (int32_t)w - cx); ch = std::min(g_grab.crop[3], (int32_t)h - cy); if (cw <= 0 || ch <= 0) { cx = cy = 0; cw = (int32_t)w; ch = (int32_t)h; } }
    std::vector<uint8_t> cur((size_t)cw * ch * 4);
    for (int32_t y = 0; y < ch; y++) memcpy(&cur[(size_t)y * cw * 4], p + ((size_t)(cy + y) * w + cx) * 4, (size_t)cw * 4);
    if (g_sw_state == 3) { g_sw_base.swap(cur); g_sw_hide = g_sw_kinds[g_sw_idx].key; g_sw_state = 4; g_sw_at = g_frame_no; return; }
    if (cur.size() == g_sw_base.size()) {
        if (g_sw_idx == 0) write_png_half("screenshots/sweep_00_base.png", g_sw_base.data(), (uint32_t)cw, (uint32_t)ch);
        uint32_t cells[16 * 9] = {}; uint64_t changed = 0, sb[3] = {0, 0, 0}, sc[3] = {0, 0, 0};
        for (int32_t y = 0; y < ch; y++) for (int32_t x = 0; x < cw; x++) {
            const uint8_t* a = &g_sw_base[((size_t)y * cw + x) * 4]; const uint8_t* b = &cur[((size_t)y * cw + x) * 4];
            int d = abs((int)a[0] - b[0]) + abs((int)a[1] - b[1]) + abs((int)a[2] - b[2]);
            if (d > 48) { changed++; cells[(y * 9 / ch) * 16 + (x * 16 / cw)]++; for (int k = 0; k < 3; k++) { sb[k] += a[k]; sc[k] += b[k]; } }
        }
        if (changed >= 200 && changed < 420000) {      // patch 188: a picture of just what this group paints: the changed pixels in full colour, everything else dimmed
            std::vector<uint8_t> dp((size_t)cw * ch * 4);
            for (int32_t y = 0; y < ch; y++) for (int32_t x = 0; x < cw; x++) {
                const uint8_t* a = &g_sw_base[((size_t)y * cw + x) * 4]; const uint8_t* b = &cur[((size_t)y * cw + x) * 4]; uint8_t* o2 = &dp[((size_t)y * cw + x) * 4];
                int d = abs((int)a[0] - b[0]) + abs((int)a[1] - b[1]) + abs((int)a[2] - b[2]);
                if (d > 48) { o2[0] = a[0]; o2[1] = a[1]; o2[2] = a[2]; } else { o2[0] = a[0] / 4; o2[1] = a[1] / 4; o2[2] = a[2] / 4; } o2[3] = 255;
            }
            char nm[96]; snprintf(nm, sizeof nm, "screenshots/sweep_%03u_diff.png", (unsigned)g_sw_idx + 1); {   // quarter size keeps a hundred pictures small enough to send
                const int32_t qw = cw / 2, qh = ch / 2; std::vector<uint8_t> q((size_t)qw * qh * 4);
                for (int32_t y = 0; y < qh; y++) for (int32_t x = 0; x < qw; x++) for (int k = 0; k < 4; k++) {
                    int s2 = 0; for (int dy = 0; dy < 2; dy++) for (int dx = 0; dx < 2; dx++) s2 += dp[((size_t)(y * 2 + dy) * cw + (x * 2 + dx)) * 4 + k];
                    q[((size_t)y * qw + x) * 4 + k] = (uint8_t)(s2 / 4);
                }
                write_png_half(nm, q.data(), (uint32_t)qw, (uint32_t)qh);
            }
        }
        if (changed >= 60) {
            const SwKind& k = g_sw_kinds[g_sw_idx]; const double cellPx = (double)cw * ch / (16.0 * 9.0);
            char list[400] = ""; int len = 0;
            for (int i = 0; i < 16 * 9 && len < 360; i++) if (cells[i] * 100.0 / cellPx >= 4.0) len += snprintf(list + len, sizeof list - len, " %d,%d:%d%%", i % 16, i / 16, (int)(cells[i] * 100.0 / cellPx));
            host_log("gpu: sweep kind %u of %u (shaders %08x %08x, %u vertices x%u): %llu pixels change when it is hidden, their mean colour %d %d %d -> %d %d %d; cells (column,row of 16x9, percent):%s",
                     (unsigned)g_sw_idx + 1, (unsigned)g_sw_kinds.size(), k.vs, k.fs, k.count, k.inst, (unsigned long long)changed,
                     (int)(sb[0] / changed), (int)(sb[1] / changed), (int)(sb[2] / changed), (int)(sc[0] / changed), (int)(sc[1] / changed), (int)(sc[2] / changed), list);
        }
    }
    g_sw_hide = 0; g_sw_idx++;
    if (g_sw_idx >= g_sw_kinds.size()) { g_sw_state = 0; host_log_hi("THE DRAW FINDER IS FINISHED - press F10 now to save and exit"); zip_screenshots(); }
    else { g_sw_state = 2; g_sw_at = g_frame_no; }
}
void grab_finish() {
    if (g_grab.sweep) { g_grab.sweep = false; g_grab.pending = false; sweep_result(); return; }
    if (g_grab.shot) {      // patch 174: an F12 picture: the window picture at full size, cut to the part the game shows
        g_grab.shot = false; g_grab.pending = false;
        static int shotN = 0;
        if (g_grab.ok[0]) {
            uint32_t w = g_grab.w[0], h = g_grab.h[0]; const uint8_t* p = g_grabMap[0];
            int32_t cx = 0, cy = 0, cw = (int32_t)w, ch = (int32_t)h;
            if (g_grab.crop[2] > 0 && g_grab.crop[3] > 0) { cx = std::max(0, g_grab.crop[0]); cy = std::max(0, g_grab.crop[1]); cw = std::min(g_grab.crop[2], (int32_t)w - cx); ch = std::min(g_grab.crop[3], (int32_t)h - cy); if (cw <= 0 || ch <= 0) { cx = 0; cy = 0; cw = (int32_t)w; ch = (int32_t)h; } }
            std::vector<uint8_t> out((size_t)cw * ch * 4);
            for (int32_t y = 0; y < ch; y++) memcpy(&out[(size_t)y * cw * 4], p + ((size_t)(cy + y) * w + cx) * 4, (size_t)cw * 4);
            char name[64];
            if (g_cur_burst) { snprintf(name, sizeof name, "screenshots/burst_f%llu.png", (unsigned long long)g_grab.frame); bool wb = write_png_half(name, out.data(), (uint32_t)cw, (uint32_t)ch); g_cur_burst = false; host_log("burst picture of frame %llu%s", (unsigned long long)g_grab.frame, wb ? "" : " could not be saved"); return; }
            { std::error_code ec; std::filesystem::create_directories("screenshots", ec);
              time_t now = time(nullptr); struct tm lt; localtime_s(&lt, &now); ++shotN;
              snprintf(name, sizeof name, "screenshots/NSMBUD_%04d%02d%02d_%02d%02d%02d_%d.png", lt.tm_year + 1900, lt.tm_mon + 1, lt.tm_mday, lt.tm_hour, lt.tm_min, lt.tm_sec, shotN); }
            bool wrote = write_png_full(name, out.data(), (uint32_t)cw, (uint32_t)ch);
            if (wrote) { audio_screenshot_click(); }   // patch 281: a shutter click, so people know the picture was taken
            host_log("F12: picture %d of the window (%dx%d, frame %llu)%s%s", shotN, cw, ch, (unsigned long long)g_grab.frame, wrote ? " saved to " : " could not be saved", wrote ? name : "");
        } else host_log("F12: the window picture could not be copied (its format is not one the picture writer knows)");
        zip_screenshots();
        return;
    }
    static const char* names[2] = {"screenshots/screen.png", "screenshots/scene.png"}; static const char* what[2] = {"window picture", "image the window picture is made from"};
    for (int i = 0; i < 2; i++) {
        if (!g_grab.ok[i]) continue;
        uint32_t w = g_grab.w[i], h = g_grab.h[i]; const uint8_t* p = g_grabMap[i];
        uint64_t sum[4] = {0, 0, 0, 0}, lit = 0, n = (uint64_t)w * h; uint8_t mx[4] = {0, 0, 0, 0};
        for (uint64_t k = 0; k < n; k++) { bool l = false; for (int c = 0; c < 4; c++) { uint8_t v = p[k * 4 + c]; sum[c] += v; if (v > mx[c]) mx[c] = v; if (c < 3 && v > 8) l = true; } if (l) lit++; }
        bool wrote = write_png_half(names[i], p, w, h);
        host_log("gpu: screen grab of the %s (%ux%u): average colour %llu %llu %llu alpha %llu, brightest %u %u %u, %.1f%% of pixels are not black%s%s",
                 what[i], w, h, (unsigned long long)(sum[0] / n), (unsigned long long)(sum[1] / n), (unsigned long long)(sum[2] / n), (unsigned long long)(sum[3] / n), mx[0], mx[1], mx[2], 100.0 * lit / n,
                 wrote ? ", saved to " : ", could not be saved", wrote ? names[i] : "");
    }
    g_grab.pending = false;
    zip_screenshots();
}

}  // namespace

void gpu_set_crop(int32_t x, int32_t y, uint32_t w, uint32_t h) { g_crop[0] = x; g_crop[1] = y; g_crop[2] = (int32_t)w; g_crop[3] = (int32_t)h; }
// patch 350: an F12 picture. The picture the game shows is drawn at the render scale (11520 x 6480 at 6x), far more than the grab buffer holds, so
// F12 never saved anything on a render scale above 1 or a window bigger than 1080p. The part the game shows is now blitted (smoothly scaled) into a
// picture of at most 3840 x 2160 first, turned the way the window shows it, and that one is copied out.
Img g_shotImg;
__attribute__((noinline)) bool shot_copy(VkCommandBuffer cb, Img& shown, bool usePreview, uint32_t& ow, uint32_t& oh) {
    if (shown.depth || shown.isArray || (shown.fmt != VK_FORMAT_R8G8B8A8_UNORM && shown.fmt != VK_FORMAT_R8G8B8A8_SRGB)) return false;
    int32_t cx = 0, cy = 0, cw = (int32_t)shown.w, ch = (int32_t)shown.h;
    if (!usePreview && g_crop[2] > 0 && g_crop[3] > 0) {
        const int32_t ck = (int32_t)std::max(1u, shown.k);
        int32_t x0 = std::max(0, g_crop[0] * ck), y0 = std::max(0, g_crop[1] * ck), w0 = std::min(g_crop[2] * ck, (int32_t)shown.w - x0), h0 = std::min(g_crop[3] * ck, (int32_t)shown.h - y0);
        if (w0 > 0 && h0 > 0) { cx = x0; cy = y0; cw = w0; ch = h0; }
    }
    double sc = std::min(1.0, std::min(3840.0 / cw, 2160.0 / ch));
    ow = std::max(1u, (uint32_t)(cw * sc)); oh = std::max(1u, (uint32_t)(ch * sc));
    if (!g_shotImg.img || g_shotImg.w != ow || g_shotImg.h != oh || g_shotImg.fmt != shown.fmt) {
        vkDeviceWaitIdle(C->dev);
        if (g_shotImg.img) { vkDestroyImage(C->dev, g_shotImg.img, nullptr); vkFreeMemory(C->dev, g_shotImg.mem, nullptr); g_shotImg = Img(); }
        Img n; n.w = ow; n.h = oh; n.fmt = shown.fmt;
        VkImageCreateInfo ci = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        ci.imageType = VK_IMAGE_TYPE_2D; ci.format = n.fmt; ci.extent = {ow, oh, 1}; ci.mipLevels = 1; ci.arrayLayers = 1; ci.samples = VK_SAMPLE_COUNT_1_BIT; ci.tiling = VK_IMAGE_TILING_OPTIMAL;
        ci.usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT; ci.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        if (vkCreateImage(C->dev, &ci, nullptr, &n.img) != VK_SUCCESS) return false;
        VkMemoryRequirements rq; vkGetImageMemoryRequirements(C->dev, n.img, &rq);
        VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO}; ai.allocationSize = rq.size; ai.memoryTypeIndex = find_mem(rq.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        if (ai.memoryTypeIndex == ~0u || vkAllocateMemory(C->dev, &ai, nullptr, &n.mem) != VK_SUCCESS) { vkDestroyImage(C->dev, n.img, nullptr); return false; }
        vkBindImageMemory(C->dev, n.img, n.mem, 0);
        g_shotImg = n;
    }
    image_barrier(cb, g_shotImg, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
    VkImageBlit b = {};
    b.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}; b.srcOffsets[0] = {cx, cy, 0}; b.srcOffsets[1] = {cx + cw, cy + ch, 1};
    b.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}; const bool flipY = g_gpu_flip_y;
    b.dstOffsets[0] = {0, flipY ? (int32_t)oh : 0, 0}; b.dstOffsets[1] = {(int32_t)ow, flipY ? 0 : (int32_t)oh, 1};
    vkCmdBlitImage(cb, shown.img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, g_shotImg.img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &b, VK_FILTER_LINEAR);
    image_barrier(cb, g_shotImg, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
    return true;
}
bool gpu_record_present(void* commandBuffer, void* dstImage, uint32_t dstW, uint32_t dstH, int32_t x, int32_t y, uint32_t w, uint32_t h) {
    if (!g_ready) return false;
    auto it = g_imgs.find(g_display);
    if (it == g_imgs.end() || !it->second.drawn || it->second.depth) return false;
    end_rendering();
    Img& im = it->second;
    VkCommandBuffer cb = (VkCommandBuffer)commandBuffer;
    { static bool logged; if (!logged) { logged = true; host_log("gpu: first picture on screen: %ux%u, game format %u (Vulkan format %d)", im.w, im.h, im.nvnFmt, (int)im.fmt); } }
    image_barrier(cb, im, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
    bool usePreview = g_gpu_prefer_preview && !g_show_window_only && g_preview && g_preview->drawn && g_frame_no <= g_preview_frame + 10;
    Img* shownp = usePreview ? g_preview : &im;
    if (!usePreview && !g_hold_off) {      // patch 224: keep a copy of every picture that was really drawn; a frame that drew nothing into the big scene pictures shows the copy again
        GpuImageRef hr; hr.id = 0xfffffff2u; hr.w = im.gw; hr.h = im.gh; hr.fmt = im.nvnFmt;
        Img* hold = get_image(hr);
        if (hold && hold->w == im.w && hold->h == im.h && hold->fmt == im.fmt) {
            bool brown = g_ph_ph >= 4 && g_ph_ph * 20 >= g_ph_used;      // patch 227: a frame that still samples the game's 4x4 placeholder for even a twentieth of its textures is a half-loaded frame (the flat brown or grey flash); normal frames sample none
            bool thin = (g_big_draws == 0 || brown) && hold->drawn && g_frame_no > 60;
            if (thin) {
                image_barrier(cb, *hold, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
                shownp = hold;
                static int nh; if (nh++ < 30) host_log("gpu: patch 224: frame %llu drew nothing real into the scene pictures (%u of %u textures were placeholders); the last picture is shown again", (unsigned long long)g_frame_no, g_ph_ph, g_ph_used);
            } else {
                image_barrier(cb, *hold, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
                VkImageCopy cp = {}; cp.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}; cp.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}; cp.extent = {im.w, im.h, 1};
                vkCmdCopyImage(cb, im.img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, hold->img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &cp);
                hold->drawn = true; hold->fresh = false;
            }
        }
    }
    g_big_draws = 0; g_ph_used = g_ph_ph = 0;
    Img& shown = *shownp;
    if (usePreview) image_barrier(cb, shown, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
    static const bool s_grabs_on = getenv("NSMBUD_GRABS") != nullptr;   // periodic window screenshots are off unless asked for (they crashed the game once)
    const bool wantShot = g_shot_req && !g_grab.pending;
    const bool wantSweep = (g_sw_state == 2 || g_sw_state == 4) && !g_grab.pending && !wantShot && g_frame_no >= g_sw_at + 2;
    if (((s_grabs_on && !g_grab.pending && g_frame_no % 240 == 120) || wantShot || wantSweep) && grab_init()) {
        g_grab.ok[0] = g_grab.ok[1] = false; g_grab.shot = wantShot; g_cur_burst = wantShot && g_burst_req; if (wantShot) g_burst_req = false; g_grab.sweep = wantSweep; if (wantSweep) { g_sw_state = g_sw_state == 2 ? 3 : 5; for (int i = 0; i < 4; i++) g_grab.crop[i] = g_crop[i]; } if (wantShot) { g_shot_req = 0; for (int i = 0; i < 4; i++) g_grab.crop[i] = g_crop[i]; }
        auto copy_out = [&](Img& src, int slot) {
            if (src.fmt != VK_FORMAT_R8G8B8A8_UNORM && src.fmt != VK_FORMAT_R8G8B8A8_SRGB) return;
            if ((VkDeviceSize)src.w * src.h * 4 > GRAB_BYTES) return;
            image_barrier(cb, src, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
            VkBufferImageCopy rg = {}; rg.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}; rg.imageExtent = {src.w, src.h, 1};
            vkCmdCopyImageToBuffer(cb, src.img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, g_grabBuf[slot], 1, &rg);
            g_grab.w[slot] = src.w; g_grab.h[slot] = src.h; g_grab.ok[slot] = true;
        };
        bool shotDone = false;
        if (wantShot || wantSweep) {      // patch 350; patch 392: the draw finder takes its pictures the same way (it copied the raw window picture, which is too big since the game is drawn at 3840x2160, so every F3 stopped with 'the window picture could not be copied')
            uint32_t ow = 0, oh = 0;
            if (shot_copy(cb, shown, usePreview, ow, oh)) {
                VkBufferImageCopy rg = {}; rg.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}; rg.imageExtent = {ow, oh, 1};
                vkCmdCopyImageToBuffer(cb, g_shotImg.img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, g_grabBuf[0], 1, &rg);
                g_grab.w[0] = ow; g_grab.h[0] = oh; g_grab.ok[0] = true; for (int i = 0; i < 4; i++) g_grab.crop[i] = 0; shotDone = true;
            }
        }
        if (!shotDone) copy_out(shown, 0);
        auto sit = g_blit_src ? g_imgs.find(g_blit_src) : g_imgs.end();
        if (!wantShot && !wantSweep && sit != g_imgs.end() && !sit->second.depth && sit->second.drawn && &sit->second != &im) copy_out(sit->second, 1);
        g_grab.pending = true; g_grab.frame = g_frame_no;
    }
    VkImageBlit b = {};
    bool flipY = g_gpu_flip_y;   // pictures are stored the way the game expects them: turned over only when F8 is pressed
    b.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}; b.srcOffsets[1] = {(int32_t)shown.w, (int32_t)shown.h, 1};
    if (!usePreview && g_crop[2] > 0 && g_crop[3] > 0) {   // the game asked for only part of its picture to be shown
        const int32_t ck = (int32_t)std::max(1u, shown.k);      // patch 305: the crop is in the game's pixels
        int32_t cx = std::max(0, g_crop[0] * ck), cy = std::max(0, g_crop[1] * ck), cw = std::min(g_crop[2] * ck, (int32_t)shown.w - cx), ch = std::min(g_crop[3] * ck, (int32_t)shown.h - cy);
        if (cw > 0 && ch > 0) { b.srcOffsets[0] = {cx, cy, 0}; b.srcOffsets[1] = {cx + cw, cy + ch, 1}; }
    }
    {   // patch 283: the scalers (Options screen).  They only look at the finished picture; if one cannot run, the plain blit below is used as before.
        const uint32_t sw = (uint32_t)(b.srcOffsets[1].x - b.srcOffsets[0].x), sh = (uint32_t)(b.srcOffsets[1].y - b.srcOffsets[0].y);
        if (!shown.depth && !shown.isArray && shown.view && upscale_will_run(w, h, sw, sh)) {
            image_barrier(cb, shown, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
            if (upscale_record(cb, (void*)shown.view, shown.w, shown.h, b.srcOffsets[0].x, b.srcOffsets[0].y, sw, sh, dstImage, x, y, w, h, flipY)) { (void)dstW; (void)dstH; return true; }
            image_barrier(cb, shown, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
        }
    }
    b.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}; b.dstOffsets[0] = {x, flipY ? y + (int32_t)h : y, 0}; b.dstOffsets[1] = {x + (int32_t)w, flipY ? y : y + (int32_t)h, 1};
    vkCmdBlitImage(cb, shown.img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, (VkImage)dstImage, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &b, VK_FILTER_LINEAR);
    (void)dstW; (void)dstH;
    return true;
}

bool gpu_debug_read_begin(uint32_t id, uint32_t* w, uint32_t* h, uint32_t* off) {
    auto it = g_imgs.find(id);
    if (!g_ready || it == g_imgs.end() || it->second.depth) return false;
    end_rendering();
    Img& im = it->second;
    VkCommandBuffer cb = gfx_frame_cb();
    uint8_t* p;
    if (!up_alloc(im.w * im.h * 4, 16, off, &p)) return false;
    image_barrier(cb, im, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
    VkBufferImageCopy bc = {}; bc.bufferOffset = *off; bc.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}; bc.imageExtent = {im.w, im.h, 1};
    vkCmdCopyImageToBuffer(cb, im.img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, slots[cur].buf, 1, &bc);
    *w = im.w; *h = im.h;
    return true;
}
const uint8_t* gpu_debug_upload(uint32_t off) { return slots[cur].map + off; }
void gpu_report_mode_on() { g_report_on = true; }   // visible to display.cpp: F6 turns the picture and texture saving on
void gpu_zip_screenshots() { zip_screenshots(); }   // visible to display.cpp (the real one is in an unnamed namespace)
