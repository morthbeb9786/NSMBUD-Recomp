// The picture scalers (patch 283): see upscale.h.
#include "vk_funcs.h"
#include "host.h"
#include "upscale.h"
#include "upscale_spv.h"
#include <atomic>
#include <cstring>
#include <algorithm>
#include <cmath>

namespace {
std::atomic<bool> g_aa{true};              // patch 292: edge anti-aliasing (aa.comp), on by default; options.ini "aa=" and the Options screen change it
std::atomic<int> g_sharp{1};            // patch 301: 0 soft (1 stop), 1 normal (0.2 stops: AMD's suggested start), 2 sharp (0 stops: the most RCAS gives)
std::atomic<int> g_mode{SCALER_FSR1};      // patch 284: AMD FSR 1.0 is the normal picture; options.ini can change it

struct Tgt { VkImage img = nullptr; VkImageView view = nullptr; VkDeviceMemory mem = nullptr; uint32_t w = 0, h = 0; };
struct State {
    bool tried = false, ok = false;
    VkDescriptorSetLayout dsl = nullptr; VkPipelineLayout pl = nullptr; VkSampler samp = nullptr; VkDescriptorPool pool = nullptr;
    VkPipeline pEasu = nullptr, pRcas = nullptr, pSharp = nullptr, pAA = nullptr;
    VkDescriptorSet sets[GFX_FRAMES][3] = {};
    Tgt a, b, c;                       // a, b: the scaled picture (window size).  c: the anti-aliased game picture (game size)
};
State S;

uint32_t f2u(float f) { uint32_t u; memcpy(&u, &f, 4); return u; }

void bar(VkCommandBuffer cb, VkImage img, VkImageLayout from, VkImageLayout to, VkPipelineStageFlags2 srcS, VkAccessFlags2 srcA, VkPipelineStageFlags2 dstS, VkAccessFlags2 dstA) {
    VkImageMemoryBarrier2 m = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
    m.srcStageMask = srcS; m.srcAccessMask = srcA; m.dstStageMask = dstS; m.dstAccessMask = dstA;
    m.oldLayout = from; m.newLayout = to; m.srcQueueFamilyIndex = m.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    m.image = img; m.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    VkDependencyInfo d = {VK_STRUCTURE_TYPE_DEPENDENCY_INFO}; d.imageMemoryBarrierCount = 1; d.pImageMemoryBarriers = &m;
    vkCmdPipelineBarrier2(cb, &d);
}

bool make_pipeline(VkDevice dev, const uint32_t* code, size_t words, VkPipeline* out) {
    VkShaderModuleCreateInfo sm = {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO}; sm.codeSize = words * 4; sm.pCode = code;
    VkShaderModule mod = nullptr;
    if (vkCreateShaderModule(dev, &sm, nullptr, &mod) != VK_SUCCESS) return false;
    VkComputePipelineCreateInfo ci = {VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    ci.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO}; ci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT; ci.stage.module = mod; ci.stage.pName = "main";
    ci.layout = S.pl;
    VkResult r = vkCreateComputePipelines(dev, VK_NULL_HANDLE, 1, &ci, nullptr, out);
    vkDestroyShaderModule(dev, mod, nullptr);
    return r == VK_SUCCESS;
}

bool init_once() {
    if (S.tried) return S.ok;
    S.tried = true;
    const GfxCore* C = gfx_core(); if (!C || !C->dev) return false;
    VkDevice dev = C->dev;
    VkDescriptorSetLayoutBinding bd[3] = {};
    bd[0].binding = 0; bd[0].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE; bd[0].descriptorCount = 1; bd[0].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
    bd[1].binding = 1; bd[1].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER; bd[1].descriptorCount = 1; bd[1].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
    bd[2].binding = 2; bd[2].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE; bd[2].descriptorCount = 1; bd[2].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
    VkDescriptorSetLayoutCreateInfo dl = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO}; dl.bindingCount = 3; dl.pBindings = bd;
    if (vkCreateDescriptorSetLayout(dev, &dl, nullptr, &S.dsl) != VK_SUCCESS) return false;
    VkPushConstantRange pc = {VK_SHADER_STAGE_COMPUTE_BIT, 0, 80};
    VkPipelineLayoutCreateInfo pli = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO}; pli.setLayoutCount = 1; pli.pSetLayouts = &S.dsl; pli.pushConstantRangeCount = 1; pli.pPushConstantRanges = &pc;
    if (vkCreatePipelineLayout(dev, &pli, nullptr, &S.pl) != VK_SUCCESS) return false;
    VkSamplerCreateInfo si = {VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    si.magFilter = si.minFilter = VK_FILTER_LINEAR; si.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    si.addressModeU = si.addressModeV = si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE; si.maxLod = 0.25f;
    if (vkCreateSampler(dev, &si, nullptr, &S.samp) != VK_SUCCESS) return false;
    VkDescriptorPoolSize ps[3] = {{VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, GFX_FRAMES * 3}, {VK_DESCRIPTOR_TYPE_SAMPLER, GFX_FRAMES * 3}, {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, GFX_FRAMES * 3}};
    VkDescriptorPoolCreateInfo dp = {VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO}; dp.maxSets = GFX_FRAMES * 3; dp.poolSizeCount = 3; dp.pPoolSizes = ps;
    if (vkCreateDescriptorPool(dev, &dp, nullptr, &S.pool) != VK_SUCCESS) return false;
    VkDescriptorSetLayout lay[GFX_FRAMES * 3]; for (auto& l : lay) l = S.dsl;
    VkDescriptorSetAllocateInfo ai = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO}; ai.descriptorPool = S.pool; ai.descriptorSetCount = GFX_FRAMES * 3; ai.pSetLayouts = lay;
    VkDescriptorSet all[GFX_FRAMES * 3];
    if (vkAllocateDescriptorSets(dev, &ai, all) != VK_SUCCESS) return false;
    for (uint32_t f = 0; f < GFX_FRAMES; f++) { S.sets[f][0] = all[f * 3]; S.sets[f][1] = all[f * 3 + 1]; S.sets[f][2] = all[f * 3 + 2]; }
    if (!make_pipeline(dev, spv_fsr_easu, sizeof spv_fsr_easu / 4, &S.pEasu)) return false;
    if (!make_pipeline(dev, spv_fsr_rcas, sizeof spv_fsr_rcas / 4, &S.pRcas)) return false;
    if (!make_pipeline(dev, spv_sharp, sizeof spv_sharp / 4, &S.pSharp)) return false;
    if (!make_pipeline(dev, spv_aa, sizeof spv_aa / 4, &S.pAA)) { S.pAA = nullptr; host_log("upscale: the edge anti-aliasing shader could not be made; the picture is shown without it"); }
    S.ok = true;
    host_log("upscale: scalers ready (Sharp, AMD FSR 1.0%s)", S.pAA ? ", edge anti-aliasing" : "");
    return true;
}

void free_tgt(Tgt& t) {
    VkDevice dev = gfx_core()->dev;
    if (t.view) vkDestroyImageView(dev, t.view, nullptr);
    if (t.img) vkDestroyImage(dev, t.img, nullptr);
    if (t.mem) vkFreeMemory(dev, t.mem, nullptr);
    t = Tgt();
}
bool make_tgt(Tgt& t, uint32_t w, uint32_t h) {
    const GfxCore* C = gfx_core(); VkDevice dev = C->dev;
    VkImageCreateInfo ci = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ci.imageType = VK_IMAGE_TYPE_2D; ci.format = VK_FORMAT_R8G8B8A8_UNORM; ci.extent = {w, h, 1}; ci.mipLevels = 1; ci.arrayLayers = 1;
    ci.samples = VK_SAMPLE_COUNT_1_BIT; ci.tiling = VK_IMAGE_TILING_OPTIMAL; ci.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    ci.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    if (vkCreateImage(dev, &ci, nullptr, &t.img) != VK_SUCCESS) return false;
    VkMemoryRequirements mr; vkGetImageMemoryRequirements(dev, t.img, &mr);
    uint32_t type = ~0u;
    for (uint32_t i = 0; i < C->mem.memoryTypeCount; i++)
        if ((mr.memoryTypeBits & (1u << i)) && (C->mem.memoryTypes[i].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)) { type = i; break; }
    if (type == ~0u) { free_tgt(t); return false; }
    VkMemoryAllocateInfo ma = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO}; ma.allocationSize = mr.size; ma.memoryTypeIndex = type;
    if (vkAllocateMemory(dev, &ma, nullptr, &t.mem) != VK_SUCCESS || vkBindImageMemory(dev, t.img, t.mem, 0) != VK_SUCCESS) { free_tgt(t); return false; }
    VkImageViewCreateInfo vi = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vi.image = t.img; vi.viewType = VK_IMAGE_VIEW_TYPE_2D; vi.format = VK_FORMAT_R8G8B8A8_UNORM; vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    if (vkCreateImageView(dev, &vi, nullptr, &t.view) != VK_SUCCESS) { free_tgt(t); return false; }
    t.w = w; t.h = h;
    return true;
}
bool ensure_targets(uint32_t w, uint32_t h) {
    if (S.a.img && S.a.w == w && S.a.h == h) return true;
    if (S.a.img) vkDeviceWaitIdle(gfx_core()->dev);      // the window changed size: nothing is using the old ones any more after this
    free_tgt(S.a); free_tgt(S.b);
    if (!make_tgt(S.a, w, h) || !make_tgt(S.b, w, h)) { free_tgt(S.a); free_tgt(S.b); return false; }
    return true;
}

bool ensure_aa_target(uint32_t w, uint32_t h) {
    if (S.c.img && S.c.w == w && S.c.h == h) return true;
    if (S.c.img) vkDeviceWaitIdle(gfx_core()->dev);      // the game picture changed size: nothing is using the old one any more after this
    free_tgt(S.c);
    if (!make_tgt(S.c, w, h)) { free_tgt(S.c); return false; }
    return true;
}

void write_set(VkDescriptorSet set, VkImageView in, VkImageView out) {
    VkDescriptorImageInfo ii[3] = {};
    ii[0].imageView = in; ii[0].imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    ii[1].sampler = S.samp;
    ii[2].imageView = out; ii[2].imageLayout = VK_IMAGE_LAYOUT_GENERAL;
    VkWriteDescriptorSet w[3] = {};
    const VkDescriptorType ty[3] = {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, VK_DESCRIPTOR_TYPE_SAMPLER, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE};
    for (int i = 0; i < 3; i++) { w[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET; w[i].dstSet = set; w[i].dstBinding = i; w[i].descriptorCount = 1; w[i].descriptorType = ty[i]; w[i].pImageInfo = &ii[i]; }
    vkUpdateDescriptorSets(gfx_core()->dev, 3, w, 0, nullptr);
}

// AMD's own constant set-up (FsrEasuConOffset / FsrRcasCon from ffx_fsr1.h), written out for the CPU side.
void easu_con(uint32_t c[16], float inW, float inH, float texW, float texH, float outW, float outH, float offX, float offY) {
    c[0] = f2u(inW / outW); c[1] = f2u(inH / outH);
    c[2] = f2u(0.5f * inW / outW - 0.5f + offX); c[3] = f2u(0.5f * inH / outH - 0.5f + offY);
    c[4] = f2u(1.0f / texW); c[5] = f2u(1.0f / texH);
    c[6] = f2u(1.0f / texW); c[7] = f2u(-1.0f / texH);
    c[8] = f2u(-1.0f / texW); c[9] = f2u(2.0f / texH);
    c[10] = f2u(1.0f / texW); c[11] = f2u(2.0f / texH);
    c[12] = f2u(0.0f); c[13] = f2u(4.0f / texH); c[14] = 0; c[15] = 0;
}
}  // namespace

int upscale_mode() { return g_mode.load(); }
namespace { std::atomic<int> g_rscale{1}, g_rActive{0}, g_rWanted{0}; }
int upscale_render_scale() { return g_rscale.load(); }
void upscale_set_render_scale(int v) { (void)v; g_rscale = 1; }      // patch 419: render scale is switched off: whatever options.ini or the menu says, the game draws at its own size (1x)
int upscale_render_active(int* wanted) { if (wanted) *wanted = g_rWanted.load(); return g_rActive.load(); }
void upscale_note_render_active(int active, int wanted) { g_rActive = active; g_rWanted = wanted; }
int upscale_sharp() { return g_sharp.load(); }
void upscale_set_sharp(int v) { g_sharp = std::max(0, std::min(2, v)); }
void upscale_set_mode(int m) { if (m < 0 || m >= SCALER_COUNT) m = SCALER_STANDARD; g_mode = m; }
const char* upscale_name(int m) {
    switch (m) { case SCALER_SHARP: return "SHARP"; case SCALER_FSR1: return "AMD FSR 1.0"; default: return "STANDARD"; }
}
bool upscale_aa() { return g_aa.load(); }
void upscale_set_aa(bool on) { g_aa = on; }
bool upscale_will_run(uint32_t outW, uint32_t outH, uint32_t srcW, uint32_t srcH) {
    const bool aa = g_aa.load();
    if (g_mode.load() == SCALER_STANDARD && !aa) return false;
    if (S.tried && !S.ok) return false;
    if (aa) return true;                      // the anti-aliasing runs on the game picture whatever the window size is
    return outW > srcW || outH > srcH;       // nothing to gain when the window picture is not bigger
}

bool upscale_record(void* cbp, void* srcViewp, uint32_t texW, uint32_t texH, int32_t cx, int32_t cy, uint32_t cw, uint32_t ch,
                    void* dstImage, int32_t x, int32_t y, uint32_t w, uint32_t h, bool flipY) {
    const int mode = g_mode.load();
    const bool wantAA = g_aa.load();
    if ((mode == SCALER_STANDARD && !wantAA) || !init_once()) return false;
    const bool scaleUp = mode != SCALER_STANDARD && (w > cw || h > ch);     // the scalers only ever enlarge
    const bool aaOK = wantAA && S.pAA && ensure_aa_target(cw, ch);
    if (!scaleUp && !aaOK) return false;
    if (scaleUp && !ensure_targets(w, h)) return false;
    VkCommandBuffer cb = (VkCommandBuffer)cbp; VkImageView src = (VkImageView)srcViewp;
    const uint32_t f = gfx_frame_index();
    const VkPipelineStageFlags2 CS = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
    uint32_t pc[20] = {};
    VkImage result = nullptr; uint32_t rw = w, rh = h;
    if (aaOK) {
        // pass 0: edge anti-aliasing, game picture (the part of it that is shown) -> c, at the game's own size
        pc[0] = (uint32_t)cx; pc[1] = (uint32_t)cy; pc[2] = cw; pc[3] = ch; pc[4] = f2u(1.0f / (float)texW); pc[5] = f2u(1.0f / (float)texH);
        write_set(S.sets[f][2], src, S.c.view);
        bar(cb, S.c.img, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, 0, CS, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
        vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, S.pAA);
        vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, S.pl, 0, 1, &S.sets[f][2], 0, nullptr);
        vkCmdPushConstants(cb, S.pl, VK_SHADER_STAGE_COMPUTE_BIT, 0, 80, pc);
        vkCmdDispatch(cb, (cw + 7) / 8, (ch + 7) / 8, 1);
        if (scaleUp) bar(cb, S.c.img, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, CS, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, CS, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        else bar(cb, S.c.img, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, CS, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
        src = S.c.view; texW = cw; texH = ch; cx = cy = 0;      // from here on the picture is the smoothed copy: it starts at (0,0) and is exactly the shown part
        memset(pc, 0, sizeof pc);
    }
    if (!scaleUp) {
        result = S.c.img; rw = cw; rh = ch;                       // anti-aliasing only: the window is not bigger than the game picture
    } else if (mode == SCALER_SHARP) {
        pc[0] = f2u((float)cw / (float)w); pc[1] = f2u((float)ch / (float)h); pc[2] = f2u((float)cx); pc[3] = f2u((float)cy);
        pc[4] = f2u(1.0f / (float)texW); pc[5] = f2u(1.0f / (float)texH); pc[6] = w; pc[7] = h;
        write_set(S.sets[f][0], src, S.a.view);
        bar(cb, S.a.img, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, 0, CS, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
        vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, S.pSharp);
        vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, S.pl, 0, 1, &S.sets[f][0], 0, nullptr);
        vkCmdPushConstants(cb, S.pl, VK_SHADER_STAGE_COMPUTE_BIT, 0, 80, pc);
        vkCmdDispatch(cb, (w + 7) / 8, (h + 7) / 8, 1);
        bar(cb, S.a.img, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, CS, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
        result = S.a.img;
    } else {
        // pass 1: EASU, game picture -> a
        easu_con(pc, (float)cw, (float)ch, (float)texW, (float)texH, (float)w, (float)h, (float)cx, (float)cy);
        pc[16] = w; pc[17] = h;
        write_set(S.sets[f][0], src, S.a.view);
        bar(cb, S.a.img, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, 0, CS, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
        vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, S.pEasu);
        vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, S.pl, 0, 1, &S.sets[f][0], 0, nullptr);
        vkCmdPushConstants(cb, S.pl, VK_SHADER_STAGE_COMPUTE_BIT, 0, 80, pc);
        vkCmdDispatch(cb, (w + 15) / 16, (h + 15) / 16, 1);
        // pass 2: RCAS, a -> b  (0.2 stops of sharpness reduction: AMD's suggested starting point)
        bar(cb, S.a.img, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, CS, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, CS, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        bar(cb, S.b.img, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, 0, CS, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
        uint32_t rc[20] = {};
        { static const float stops[3] = {1.0f, 0.2f, 0.0f}; float sharp = std::exp2(-stops[g_sharp.load()]); rc[0] = f2u(sharp); /* rc[1] is the packed-half copy; the 32-bit shader does not read it */ }
        rc[16] = w; rc[17] = h;
        write_set(S.sets[f][1], S.a.view, S.b.view);
        vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, S.pRcas);
        vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, S.pl, 0, 1, &S.sets[f][1], 0, nullptr);
        vkCmdPushConstants(cb, S.pl, VK_SHADER_STAGE_COMPUTE_BIT, 0, 80, rc);
        vkCmdDispatch(cb, (w + 15) / 16, (h + 15) / 16, 1);
        bar(cb, S.b.img, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, CS, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
        result = S.b.img;
    }
    // the result goes into the window image (the blit also swaps the colour order for the window's format).  Same size: no scaling.
    // With anti-aliasing only and a window of a different size, the smoothed picture is stretched the way the plain blit would have done.
    VkImageBlit bl = {};
    bl.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}; bl.srcOffsets[1] = {(int32_t)rw, (int32_t)rh, 1};
    bl.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    bl.dstOffsets[0] = {x, flipY ? y + (int32_t)h : y, 0}; bl.dstOffsets[1] = {x + (int32_t)w, flipY ? y : y + (int32_t)h, 1};
    vkCmdBlitImage(cb, result, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, (VkImage)dstImage, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &bl, (rw == w && rh == h) ? VK_FILTER_NEAREST : VK_FILTER_LINEAR);
    static bool logged; if (!logged) { logged = true; host_log("upscale: %s%s running: %ux%u (crop %ux%u) -> %ux%u", scaleUp ? upscale_name(mode) : "no scaling", aaOK ? " + edge anti-aliasing" : "", texW, texH, cw, ch, w, h); }
    return true;
}
