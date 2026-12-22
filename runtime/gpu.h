// What the game's graphics commands turn into, and the Vulkan code that runs them.
// nvn_gpu.cpp records the game's NVN calls as GpuCmd lists; gpu_vk.cpp replays them into Vulkan images.
#pragma once
#include <cstdint>
#include <vector>

struct GpuAttrib { uint8_t fmt = 0, stream = 0; uint16_t offset = 0; };       // fmt 0 = attribute unused
struct GpuStream { uint32_t stride = 0, divisor = 0; };
struct GpuBlend  { uint8_t enable = 0, srcRGB = 2, dstRGB = 1, srcA = 2, dstA = 1, eqRGB = 1, eqA = 1, mask = 15, alphaFunc = 8, a2c = 0; float alphaRef = 0.5f; };
struct GpuDepth  { uint8_t test = 0, write = 1, func = 2, sten = 0, sfunc[2] = {8, 8}, sfail[2] = {1, 1}, szfail[2] = {1, 1}, spass[2] = {1, 1}; };
struct GpuRaster { uint8_t cull = 2, front = 1, mode = 2, offEn = 0; };
struct GpuImageRef { uint32_t id = 0, w = 0, h = 0, fmt = 0, level = 0, parent = 0, mips = 1; };      // level > 0: a draw into that mip level of texture "parent" (kept as a small image of its own, copied into the level when the pass ends)                // id = the game's texture object; 0 = none

enum GpuOp : uint8_t {
    G_RT, G_VIEWPORT, G_SCISSOR, G_CLEAR_COLOR, G_CLEAR_DEPTH, G_PROGRAM, G_UBO, G_UBO_UPDATE, G_VBUF,
    G_ATTRIBS, G_STREAMS, G_BLEND, G_DEPTH, G_RASTER, G_BLEND_COLOR, G_TEX, G_DRAW_ELEMENTS, G_DRAW_ARRAYS, G_SBO, G_STENCIL, G_POLYOFF,
};
struct GpuCmd {
    GpuOp op;
    uint32_t u[6] = {0, 0, 0, 0, 0, 0};
    float f[4] = {0, 0, 0, 0};
    GpuImageRef rt[5];                    // G_RT: colour targets 0..3 and the depth target in [4]
    GpuBlend blend; GpuDepth depth; GpuRaster raster;
    std::vector<uint8_t> blob;            // G_UBO_UPDATE data, G_ATTRIBS / G_STREAMS arrays
};
// u[] meaning per op:
//  G_RT: u[0] = colour target count
//  G_VIEWPORT / G_SCISSOR: u[0..3] = x y w h (as int32)
//  G_CLEAR_COLOR: u[0] = target index, f[0..3] = rgba, u[1] = channel mask
//  G_CLEAR_DEPTH: f[0] = depth, u[0] = depth mask, u[1] = stencil, u[2] = stencil mask
//  G_PROGRAM: u[0] = vertex shader control address, u[1] = fragment shader control address
//  G_SBO: u[0] = stage, u[1] = binding, u[2] = guest address, u[3] = size   (storage buffer: raw memory a shader reads through its own pointers)
//  G_UBO: u[0] = stage, u[1] = binding, u[2] = guest address, u[3] = size
//  G_UBO_UPDATE: u[0] = guest address of the buffer, u[1] = offset; blob = data
//  G_VBUF: u[0] = binding, u[1] = guest address, u[2] = size
//  G_BLEND: the 'blend' member;  G_DEPTH: 'depth';  G_RASTER: 'raster';  G_BLEND_COLOR: f[0..3]
//  G_STENCIL: u[0] = face bits (1 front, 2 back), u[1] = 0 reference / 1 compare mask / 2 write mask, u[2] = value;  G_POLYOFF: f[0] = factor, f[1] = units, f[2] = clamp
//  G_TEX: u[0] = stage, u[1] = binding, u[2] = handle
//  G_DRAW_ELEMENTS: u[0] = mode, u[1] = index type, u[2] = count, u[3] = index address, u[4] = base vertex, u[5] = base instance; f[0] = instance count (as float to keep the struct small)
//  G_DRAW_ARRAYS:   u[0] = mode, u[1] = first, u[2] = count, u[4] = base instance, f[0] = instance count

struct GpuShader {
    const uint32_t* spv = nullptr; uint32_t words = 0; bool fragment = false;
    uint32_t cbufs = 0, tex = 0, texArray = 0, texDepth = 0, inputs = 0; bool globalMem = false;
    uint32_t cbExtent[32] = {0};          // bytes of each constant buffer the shader reads
    uint32_t c1 = 0;                      // guest address of the shader's own constant data (constant bank 1): it follows the code
};
typedef bool (*GpuShaderLookup)(uint32_t control, GpuShader* out);

struct GpuMemory { uint8_t* base; bool (*readable)(uint32_t addr, uint32_t size); };

extern volatile int g_gpu_flip_face, g_gpu_flip_y, g_gpu_prefer_preview, g_gpu_trace_req, g_gpu_draw_limit, g_gpu_wrap_alt;
extern uint64_t g_nvn_rec_draws, g_nvn_submitted, g_nvn_missing, g_nvn_cmds, g_nvn_extra;
extern uint64_t g_nvn_pool_regs;
uint32_t nvn_pool_texture(uint32_t id);
uint32_t nvn_pool_sampler(uint32_t id);     // the sampler the game put in the pool at this slot: bit 31 set, then min filter | mag filter << 4 | wrap s << 8 | wrap t << 12 | wrap r << 16 (0 = not known)
uint32_t nvn_pool_swizzle(uint32_t id);              // channel swizzle of what a texture pool slot holds (0 = normal), see imports_nvn.cpp
uint32_t nvn_view_swizzle(uint32_t view);
uint32_t nvn_texture_object_swizzle(uint32_t addr);
void gpu_set_crop(int32_t x, int32_t y, uint32_t w, uint32_t h);   // nvnWindowSetCrop: the part of the window picture that is shown
bool nvn_is_mip_parent(uint32_t id);      // nvn_gpu.cpp: the game has drawn into a smaller mip level of this texture (so it needs a mip chain)
bool nvn_texture_storage(uint32_t key, uint32_t* addr, uint32_t* w, uint32_t* h, uint32_t* fmt, uint32_t* levels, uint32_t* target, uint32_t* stride, uint32_t* depth);   // imports_nvn.cpp: where a game texture's pixels are
void gpu_free_image(uint32_t key);             // the game finalized a texture: release its picture memory once the GPU is done with it        // nvn_gpu.cpp: the game texture object registered under a texture pool id (0 if none)   // recorder counters for the timing lines (nvn_gpu.cpp)
extern double g_prof_fence_ms, g_prof_acquire_ms, g_prof_present_ms;   // timing lines (gpu_vk.cpp prints them)      // F7 / F8 in the window: if triangles come out inside-out or the picture upside-down
bool gpu_init(GpuMemory mem, GpuShaderLookup lookup);          // after gfx_init; false = no drawing (the window keeps clearing)
bool gpu_ready();
void gpu_execute(const GpuCmd* cmds, size_t count);            // replay into the current frame
void gpu_set_display(uint32_t imageId);                         // the image the game is about to present
void gpu_on_frame_begin(uint32_t slot);                         // gfx_vk.cpp: a new frame's command buffer was just begun
struct GpuBlitTarget;
bool gpu_record_present(void* commandBuffer, void* dstImage, uint32_t dstW, uint32_t dstH, int32_t x, int32_t y, uint32_t w, uint32_t h);   // blit the display image into the swapchain image (already in TRANSFER_DST)

// For the offline tests only: copy a render target out to the frame's upload memory, then read it back after the frame has finished.
bool gpu_debug_read_begin(uint32_t imageId, uint32_t* w, uint32_t* h, uint32_t* uploadOffset);
const uint8_t* gpu_debug_upload(uint32_t offset);
