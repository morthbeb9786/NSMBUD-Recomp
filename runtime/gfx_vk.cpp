#include "gfx_vk.h"
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <vector>
#include <chrono>
#define VKF_DEFINE
#include "vk_funcs.h"
#include "gpu.h"
#include "pause_menu.h"
void host_log(const char* fmt, ...);

#ifdef _WIN32
static HMODULE g_lib;
#else
#include <dlfcn.h>
static void* g_lib;
#endif
PFN_vkGetInstanceProcAddr vkGetInstanceProcAddr;

namespace {
struct Gfx {
    bool up = false;
    bool windowed = false;
#ifdef _WIN32
    HWND hwnd = nullptr;
#endif
    VkInstance inst = nullptr;
    VkSurfaceKHR surf = nullptr;
    VkPhysicalDevice phys = nullptr;
    VkDevice dev = nullptr;
    VkQueue queue = nullptr;
    uint32_t qfam = 0;
    char name[256] = "";
    VkSwapchainKHR sc = nullptr;
    VkFormat scFormat = VK_FORMAT_UNDEFINED;
    VkExtent2D scExtent = {0, 0};
    std::vector<VkImage> scImages;
    std::vector<VkSemaphore> renderDone;      // one per swapchain image
    VkCommandPool pool = nullptr;
    VkCommandBuffer cmd[GFX_FRAMES] = {};
    VkSemaphore acquire[GFX_FRAMES] = {};
    VkFence fence[GFX_FRAMES] = {};
    bool begun[GFX_FRAMES] = {}, submitted[GFX_FRAMES] = {};
    uint32_t frame = 0;
    float clear[3] = {0, 0, 0};
    GfxCore core = {};
};
Gfx g;

bool fail(const char* what, VkResult r) { host_log("vulkan: %s failed (%d)", what, (int)r); return false; }

void destroy_swapchain() {
    if (!g.dev) return;
    vkDeviceWaitIdle(g.dev);
    for (auto s : g.renderDone) vkDestroySemaphore(g.dev, s, nullptr);
    g.renderDone.clear();
    g.scImages.clear();
    if (g.sc) { vkDestroySwapchainKHR(g.dev, g.sc, nullptr); g.sc = nullptr; }
}

#ifdef _WIN32
bool create_swapchain() {
    VkSurfaceCapabilitiesKHR caps;
    VkResult r = vkGetPhysicalDeviceSurfaceCapabilitiesKHR(g.phys, g.surf, &caps);
    if (r != VK_SUCCESS) return fail("surface capabilities", r);
    VkExtent2D ext = caps.currentExtent;
    if (ext.width == 0xffffffffu) {
        RECT cr; GetClientRect(g.hwnd, &cr);
        ext.width = (uint32_t)(cr.right - cr.left); ext.height = (uint32_t)(cr.bottom - cr.top);
    }
    if (ext.width == 0 || ext.height == 0) { g.scExtent = ext; return true; }   // minimised: try again later
    uint32_t n = 0;
    vkGetPhysicalDeviceSurfaceFormatsKHR(g.phys, g.surf, &n, nullptr);
    std::vector<VkSurfaceFormatKHR> fmts(n);
    vkGetPhysicalDeviceSurfaceFormatsKHR(g.phys, g.surf, &n, fmts.data());
    VkSurfaceFormatKHR sf = fmts.empty() ? VkSurfaceFormatKHR{VK_FORMAT_B8G8R8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR} : fmts[0];
    for (auto& f : fmts) if (f.format == VK_FORMAT_B8G8R8A8_UNORM && f.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) sf = f;
    uint32_t images = caps.minImageCount + 1;
    if (caps.maxImageCount && images > caps.maxImageCount) images = caps.maxImageCount;
    VkSwapchainCreateInfoKHR ci = {VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
    ci.surface = g.surf; ci.minImageCount = images; ci.imageFormat = sf.format; ci.imageColorSpace = sf.colorSpace;
    ci.imageExtent = ext; ci.imageArrayLayers = 1;
    ci.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    ci.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    ci.preTransform = caps.currentTransform; ci.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    ci.presentMode = VK_PRESENT_MODE_FIFO_KHR; ci.clipped = VK_TRUE;
    r = vkCreateSwapchainKHR(g.dev, &ci, nullptr, &g.sc);
    if (r != VK_SUCCESS) return fail("create swapchain", r);
    g.scFormat = sf.format; g.scExtent = ext;
    { static uint32_t lw = 0, lh = 0; if (ext.width != lw || ext.height != lh) { lw = ext.width; lh = ext.height; host_log("window: the game picture area is now %ux%u", ext.width, ext.height); } }
    vkGetSwapchainImagesKHR(g.dev, g.sc, &n, nullptr);
    g.scImages.resize(n);
    vkGetSwapchainImagesKHR(g.dev, g.sc, &n, g.scImages.data());
    for (uint32_t i = 0; i < n; i++) {
        VkSemaphoreCreateInfo si = {VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        VkSemaphore s; r = vkCreateSemaphore(g.dev, &si, nullptr, &s);
        if (r != VK_SUCCESS) return fail("create semaphore", r);
        g.renderDone.push_back(s);
    }
    return true;
}
#else
bool create_swapchain() { return false; }
#endif

void barrier(VkCommandBuffer cb, VkImage img, VkImageLayout from, VkImageLayout to,
             VkPipelineStageFlags2 s0, VkAccessFlags2 a0, VkPipelineStageFlags2 s1, VkAccessFlags2 a1) {
    VkImageMemoryBarrier2 b = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
    b.srcStageMask = s0; b.srcAccessMask = a0; b.dstStageMask = s1; b.dstAccessMask = a1;
    b.oldLayout = from; b.newLayout = to; b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = img; b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    VkDependencyInfo d = {VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    d.imageMemoryBarrierCount = 1; d.pImageMemoryBarriers = &b;
    vkCmdPipelineBarrier2(cb, &d);
}

// patch 279: the pause menu picture (made by the CPU in pause_menu.cpp) is copied over the game picture.  One host-visible buffer per frame slot.
struct OvBuf { VkBuffer buf = nullptr; VkDeviceMemory mem = nullptr; void* map = nullptr; VkDeviceSize cap = 0; };
OvBuf g_ov[GFX_FRAMES];
bool ov_ensure(OvBuf& b, VkDeviceSize need) {
    if (b.cap >= need) return true;
    if (b.buf) { vkUnmapMemory(g.dev, b.mem); vkDestroyBuffer(g.dev, b.buf, nullptr); vkFreeMemory(g.dev, b.mem, nullptr); b = OvBuf(); }   // (this slot's last frame is finished: gfx_frame_cb waited for its fence)
    VkBufferCreateInfo bi = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO}; bi.size = need; bi.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT; bi.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (vkCreateBuffer(g.dev, &bi, nullptr, &b.buf) != VK_SUCCESS) { b = OvBuf(); return false; }
    VkMemoryRequirements mr; vkGetBufferMemoryRequirements(g.dev, b.buf, &mr);
    const VkMemoryPropertyFlags want = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    uint32_t type = 0xffffffffu;
    for (uint32_t i = 0; i < g.core.mem.memoryTypeCount; i++) if ((mr.memoryTypeBits >> i & 1) && (g.core.mem.memoryTypes[i].propertyFlags & want) == want) { type = i; break; }
    bool ok = type != 0xffffffffu;
    if (ok) {
        VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO}; ai.allocationSize = mr.size; ai.memoryTypeIndex = type;
        ok = vkAllocateMemory(g.dev, &ai, nullptr, &b.mem) == VK_SUCCESS;
        if (ok) ok = vkBindBufferMemory(g.dev, b.buf, b.mem, 0) == VK_SUCCESS;
        if (ok) ok = vkMapMemory(g.dev, b.mem, 0, VK_WHOLE_SIZE, 0, &b.map) == VK_SUCCESS;
    }
    if (!ok) { if (b.mem) vkFreeMemory(g.dev, b.mem, nullptr); vkDestroyBuffer(g.dev, b.buf, nullptr); b = OvBuf(); return false; }
    b.cap = need; return true;
}
void draw_menu(VkCommandBuffer cb, VkImage img, uint32_t f) {
    int px = 0, py = 0; uint32_t pw = 0, ph = 0;
    const uint32_t* pix = menu_picture(g.scExtent.width, g.scExtent.height, &px, &py, &pw, &ph);
    if (!pix || !pw || !ph || px < 0 || py < 0 || (uint32_t)px + pw > g.scExtent.width || (uint32_t)py + ph > g.scExtent.height) return;
    VkDeviceSize bytes = (VkDeviceSize)pw * ph * 4;
    OvBuf& b = g_ov[f];
    if (!ov_ensure(b, bytes)) return;
    memcpy(b.map, pix, (size_t)bytes);
    VkImageMemoryBarrier2 mb = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};     // the picture copy before this one wrote the same pixels
    mb.srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT; mb.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    mb.dstStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT; mb.dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    mb.oldLayout = mb.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL; mb.srcQueueFamilyIndex = mb.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    mb.image = img; mb.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    VkDependencyInfo di = {VK_STRUCTURE_TYPE_DEPENDENCY_INFO}; di.imageMemoryBarrierCount = 1; di.pImageMemoryBarriers = &mb;
    vkCmdPipelineBarrier2(cb, &di);
    VkBufferImageCopy rg = {}; rg.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}; rg.imageOffset = {px, py, 0}; rg.imageExtent = {pw, ph, 1};
    vkCmdCopyBufferToImage(cb, b.buf, img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &rg);
}

bool load_loader() {
#ifdef _WIN32
    g_lib = LoadLibraryA("vulkan-1.dll");
    if (!g_lib) { host_log("vulkan: vulkan-1.dll not found (is the graphics driver installed?)"); return false; }
    vkGetInstanceProcAddr = (PFN_vkGetInstanceProcAddr)GetProcAddress(g_lib, "vkGetInstanceProcAddr");
#else
    g_lib = dlopen("libvulkan.so.1", RTLD_NOW);
    if (!g_lib) { host_log("vulkan: libvulkan.so.1 not found"); return false; }
    vkGetInstanceProcAddr = (PFN_vkGetInstanceProcAddr)dlsym(g_lib, "vkGetInstanceProcAddr");
#endif
    if (!vkGetInstanceProcAddr) { host_log("vulkan: vkGetInstanceProcAddr missing"); return false; }
#define LOADG(n) n = (PFN_##n)vkGetInstanceProcAddr(nullptr, #n);
    VKF_GLOBAL(LOADG)
#undef LOADG
    if (!vkCreateInstance) { host_log("vulkan: loader gave no vkCreateInstance"); return false; }
    return true;
}

// The part shared by the window and the headless (test) start-up: instance, device, queue, command pool, frame objects.
bool create_device(bool withSurface) {
    VkApplicationInfo app = {VK_STRUCTURE_TYPE_APPLICATION_INFO};
    app.pApplicationName = "nsmbud-recomp"; app.apiVersion = VK_API_VERSION_1_3;
    std::vector<const char*> iext, layers;
    if (withSurface) { iext.push_back("VK_KHR_surface"); iext.push_back("VK_KHR_win32_surface"); }
    if (getenv("NSMBUD_VK_VALIDATE")) layers.push_back("VK_LAYER_KHRONOS_validation");
    VkInstanceCreateInfo ici = {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    ici.pApplicationInfo = &app; ici.enabledExtensionCount = (uint32_t)iext.size(); ici.ppEnabledExtensionNames = iext.data();
    ici.enabledLayerCount = (uint32_t)layers.size(); ici.ppEnabledLayerNames = layers.data();
    VkResult r = vkCreateInstance(&ici, nullptr, &g.inst);
    if (r != VK_SUCCESS) return fail("create instance", r);
#define LOADI(n) n = (PFN_##n)vkGetInstanceProcAddr(g.inst, #n);
    VKF_INSTANCE(LOADI) VKF_INSTANCE_OS(LOADI)
#undef LOADI
#ifdef _WIN32
    if (withSurface) {
        VkWin32SurfaceCreateInfoKHR sci = {VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR};
        sci.hinstance = GetModuleHandleW(nullptr); sci.hwnd = g.hwnd;
        r = vkCreateWin32SurfaceKHR(g.inst, &sci, nullptr, &g.surf);
        if (r != VK_SUCCESS) return fail("create surface", r);
    }
#endif
    uint32_t nd = 0;
    vkEnumeratePhysicalDevices(g.inst, &nd, nullptr);
    std::vector<VkPhysicalDevice> devs(nd);
    vkEnumeratePhysicalDevices(g.inst, &nd, devs.data());
    int bestScore = -1;
    for (auto d : devs) {
        VkPhysicalDeviceProperties p; vkGetPhysicalDeviceProperties(d, &p);
        uint32_t nq = 0; vkGetPhysicalDeviceQueueFamilyProperties(d, &nq, nullptr);
        std::vector<VkQueueFamilyProperties> qs(nq); vkGetPhysicalDeviceQueueFamilyProperties(d, &nq, qs.data());
        int fam = -1;
        for (uint32_t i = 0; i < nq; i++) {
            VkBool32 sup = VK_TRUE;
            if (withSurface) { sup = VK_FALSE; vkGetPhysicalDeviceSurfaceSupportKHR(d, i, g.surf, &sup); }
            if ((qs[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) && sup) { fam = (int)i; break; }
        }
        host_log("vulkan: found %s (api %u.%u.%u)%s", p.deviceName, VK_VERSION_MAJOR(p.apiVersion), VK_VERSION_MINOR(p.apiVersion),
                 VK_VERSION_PATCH(p.apiVersion), fam < 0 ? "  (cannot present to the window)" : "");
        {   // patch 252: who made the card and its driver, so logs from different machines can be compared
            char drv[VK_MAX_DRIVER_NAME_SIZE + VK_MAX_DRIVER_INFO_SIZE + 8] = "unknown";
            if (p.apiVersion >= VK_API_VERSION_1_2) {
                VkPhysicalDeviceVulkan12Properties v12 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_PROPERTIES};
                VkPhysicalDeviceProperties2 p2 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2}; p2.pNext = &v12;
                vkGetPhysicalDeviceProperties2(d, &p2);
                snprintf(drv, sizeof drv, "%s %s", v12.driverName, v12.driverInfo);
            }
            host_log("vulkan:   vendor 0x%04x device 0x%04x, driver version 0x%08x (%u.%u.%u if NVIDIA), driver \"%s\", type %d",
                     p.vendorID, p.deviceID, p.driverVersion, p.driverVersion >> 22, (p.driverVersion >> 14) & 0xff, (p.driverVersion >> 6) & 0xff, drv, (int)p.deviceType);
        }
        if (fam < 0 || p.apiVersion < VK_API_VERSION_1_3) continue;
        int score = p.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU ? 100 : p.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU ? 50 : 10;
        if (score > bestScore) { bestScore = score; g.phys = d; g.qfam = (uint32_t)fam; snprintf(g.name, sizeof g.name, "%s", p.deviceName); }
    }
    if (!g.phys) { host_log("vulkan: no graphics device with Vulkan 1.3 that can present to the window"); return false; }

    VkPhysicalDeviceFeatures have; vkGetPhysicalDeviceFeatures(g.phys, &have);
    VkPhysicalDeviceFeatures2 f2 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
    f2.features.robustBufferAccess = have.robustBufferAccess;
    f2.features.fillModeNonSolid = have.fillModeNonSolid;
    f2.features.independentBlend = have.independentBlend;
    f2.features.dualSrcBlend = have.dualSrcBlend;
    f2.features.depthClamp = have.depthClamp;
    f2.features.depthBiasClamp = have.depthBiasClamp;
    f2.features.samplerAnisotropy = have.samplerAnisotropy;
    f2.features.shaderInt64 = have.shaderInt64;
    f2.features.textureCompressionBC = have.textureCompressionBC;
    float prio = 1.0f;
    VkDeviceQueueCreateInfo qci = {VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    qci.queueFamilyIndex = g.qfam; qci.queueCount = 1; qci.pQueuePriorities = &prio;
    VkPhysicalDeviceVulkan13Features f13 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    f13.dynamicRendering = VK_TRUE; f13.synchronization2 = VK_TRUE;
    VkPhysicalDeviceVulkan12Features f12 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
    {   // can the card give buffers addresses the shaders can read through? (the game's vertex-pulling shaders need that)
        VkPhysicalDeviceVulkan12Features q12 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
        VkPhysicalDeviceFeatures2 q2 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2}; q2.pNext = &q12;
        vkGetPhysicalDeviceFeatures2(g.phys, &q2);
        g.core.bda = q12.bufferDeviceAddress && have.shaderInt64;
        f12.bufferDeviceAddress = g.core.bda ? VK_TRUE : VK_FALSE;
        host_log("vulkan: buffer device address %s", g.core.bda ? "available" : "NOT available (draws that read raw memory will be skipped)");
    }
    f13.pNext = &f12;
    f2.pNext = &f13;
    std::vector<const char*> dext;
    if (withSurface) dext.push_back("VK_KHR_swapchain");
    VkDeviceCreateInfo dci = {VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    dci.pNext = &f2; dci.queueCreateInfoCount = 1; dci.pQueueCreateInfos = &qci;
    dci.enabledExtensionCount = (uint32_t)dext.size(); dci.ppEnabledExtensionNames = dext.data();
    r = vkCreateDevice(g.phys, &dci, nullptr, &g.dev);
    if (r != VK_SUCCESS) return fail("create device", r);
#define LOADD(n) n = (PFN_##n)vkGetDeviceProcAddr(g.dev, #n);
    VKF_DEVICE(LOADD)
#undef LOADD
    vkGetDeviceQueue(g.dev, g.qfam, 0, &g.queue);
    g.core.inst = g.inst; g.core.phys = g.phys; g.core.dev = g.dev; g.core.queue = g.queue; g.core.qfam = g.qfam;
    g.core.features = f2.features;
    vkGetPhysicalDeviceMemoryProperties(g.phys, &g.core.mem);

    VkCommandPoolCreateInfo pci = {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    pci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT; pci.queueFamilyIndex = g.qfam;
    r = vkCreateCommandPool(g.dev, &pci, nullptr, &g.pool);
    if (r != VK_SUCCESS) return fail("create command pool", r);
    VkCommandBufferAllocateInfo cai = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    cai.commandPool = g.pool; cai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY; cai.commandBufferCount = GFX_FRAMES;
    r = vkAllocateCommandBuffers(g.dev, &cai, g.cmd);
    if (r != VK_SUCCESS) return fail("allocate command buffers", r);
    for (uint32_t i = 0; i < GFX_FRAMES; i++) {
        VkSemaphoreCreateInfo si = {VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        VkFenceCreateInfo fi = {VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        if ((r = vkCreateSemaphore(g.dev, &si, nullptr, &g.acquire[i])) != VK_SUCCESS) return fail("create semaphore", r);
        if ((r = vkCreateFence(g.dev, &fi, nullptr, &g.fence[i])) != VK_SUCCESS) return fail("create fence", r);
    }
    return true;
}
}  // namespace

const GfxCore* gfx_core() { return &g.core; }
uint32_t gfx_frame_index() { return g.frame; }
VkCommandBuffer gfx_frame_cb() {
    uint32_t f = g.frame;
    if (!g.begun[f]) {
        if (g.submitted[f]) { auto t0 = std::chrono::steady_clock::now(); vkWaitForFences(g.dev, 1, &g.fence[f], VK_TRUE, UINT64_MAX); vkResetFences(g.dev, 1, &g.fence[f]); g.submitted[f] = false; g_prof_fence_ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count(); }
        vkResetCommandBuffer(g.cmd[f], 0);
        VkCommandBufferBeginInfo bi = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        vkBeginCommandBuffer(g.cmd[f], &bi);
        g.begun[f] = true;
        gpu_on_frame_begin(f);
    }
    return g.cmd[f];
}
// End the frame's command buffer and send it to the GPU.
static bool frame_submit(VkSemaphore wait, VkSemaphore signal) {
    uint32_t f = g.frame;
    VkCommandBuffer cb = g.cmd[f];
    vkEndCommandBuffer(cb);
    VkPipelineStageFlags waitStage = VK_PIPELINE_STAGE_TRANSFER_BIT;
    VkSubmitInfo si = {VK_STRUCTURE_TYPE_SUBMIT_INFO};
    if (wait) { si.waitSemaphoreCount = 1; si.pWaitSemaphores = &wait; si.pWaitDstStageMask = &waitStage; }
    si.commandBufferCount = 1; si.pCommandBuffers = &cb;
    if (signal) { si.signalSemaphoreCount = 1; si.pSignalSemaphores = &signal; }
    VkResult r = vkQueueSubmit(g.queue, 1, &si, g.fence[f]);
    g.begun[f] = false; g.submitted[f] = r == VK_SUCCESS;
    g.frame = (g.frame + 1) % GFX_FRAMES;
    if (r != VK_SUCCESS) return fail("submit", r);
    return true;
}
void gfx_headless_end_frame() { if (g.up) { gfx_frame_cb(); frame_submit(nullptr, nullptr); } }   // for tests
void gfx_headless_wait() { if (g.up) vkDeviceWaitIdle(g.dev); }

bool gfx_active() { return g.up; }
const char* gfx_device_name() { return g.name; }
void gfx_set_clear(float r, float gr, float b) { g.clear[0] = r; g.clear[1] = gr; g.clear[2] = b; }

bool gfx_init_headless() {
    g.windowed = false;
    if (!load_loader() || !create_device(false)) return false;
    g.up = true;
    host_log("vulkan: headless on %s", g.name);
    return true;
}

#ifdef _WIN32
bool gfx_init(void* hwnd) {
    g.hwnd = (HWND)hwnd; g.windowed = true;
    if (!load_loader() || !create_device(true)) return false;
    if (!create_swapchain()) return false;
    g.up = true;
    host_log("vulkan: ready on %s, swapchain %ux%u, present mode FIFO (waits for the screen refresh)", g.name, g.scExtent.width, g.scExtent.height);
    return true;
}

static void present_once(bool overlay) {
    if (!g.up || !g.windowed) return;
    if (!g.sc) {   // was minimised
        if (!create_swapchain() || !g.sc) { frame_submit(nullptr, nullptr); return; }
    }
    // follow the window size
    RECT cr; GetClientRect(g.hwnd, &cr);
    uint32_t cw = (uint32_t)(cr.right - cr.left), ch = (uint32_t)(cr.bottom - cr.top);
    if (cw == 0 || ch == 0) { frame_submit(nullptr, nullptr); return; }
    if (cw != g.scExtent.width || ch != g.scExtent.height) { destroy_swapchain(); if (!create_swapchain() || !g.sc) { frame_submit(nullptr, nullptr); return; } }

    uint32_t f = g.frame;
    VkCommandBuffer cb = gfx_frame_cb();   // also waits until the GPU is done with this slot
    uint32_t idx = 0;
    auto tAcq = std::chrono::steady_clock::now();
    VkResult r = vkAcquireNextImageKHR(g.dev, g.sc, UINT64_MAX, g.acquire[f], VK_NULL_HANDLE, &idx);
    g_prof_acquire_ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - tAcq).count();
    if (r == VK_ERROR_OUT_OF_DATE_KHR) { frame_submit(nullptr, nullptr); destroy_swapchain(); create_swapchain(); return; }
    if (r != VK_SUCCESS && r != VK_SUBOPTIMAL_KHR) { fail("acquire", r); frame_submit(nullptr, nullptr); return; }

    VkImage img = g.scImages[idx];
    barrier(cb, img, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, 0, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
    // the 16:9 picture area, centred, never stretched; everything outside stays black
    uint32_t w = g.scExtent.width, h = (uint32_t)((uint64_t)w * 9 / 16);
    if (h > g.scExtent.height) { h = g.scExtent.height; w = (uint32_t)((uint64_t)h * 16 / 9); }
    int32_t x0 = (int32_t)((g.scExtent.width - w) / 2), y0 = (int32_t)((g.scExtent.height - h) / 2);
    VkClearColorValue black = {{0, 0, 0, 1}};
    VkImageSubresourceRange rng = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    vkCmdClearColorImage(cb, img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &black, 1, &rng);
    if (!gpu_record_present(cb, (void*)img, g.scExtent.width, g.scExtent.height, x0, y0, w, h)) {
        // no picture from the game yet: show its latest clear colour
        VkClearColorValue col = {{g.clear[0], g.clear[1], g.clear[2], 1.0f}};
        VkImageMemoryBarrier2 mb = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
        mb.srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT; mb.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
        mb.dstStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT; mb.dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
        mb.oldLayout = mb.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL; mb.srcQueueFamilyIndex = mb.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        mb.image = img; mb.subresourceRange = rng;
        VkDependencyInfo di = {VK_STRUCTURE_TYPE_DEPENDENCY_INFO}; di.imageMemoryBarrierCount = 1; di.pImageMemoryBarriers = &mb;
        vkCmdPipelineBarrier2(cb, &di);
        vkCmdClearColorImage(cb, img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &col, 1, &rng);   // (the whole window until there is a picture)
    }
    if (overlay) draw_menu(cb, img, f);   // patch 279: the pause menu goes over the picture
    barrier(cb, img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
            VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT, 0);
    VkSemaphore done = g.renderDone[idx];
    if (!frame_submit(g.acquire[f], done)) return;
    VkPresentInfoKHR pi = {VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
    pi.waitSemaphoreCount = 1; pi.pWaitSemaphores = &done;
    pi.swapchainCount = 1; pi.pSwapchains = &g.sc; pi.pImageIndices = &idx;
    auto tPre = std::chrono::steady_clock::now();
    r = vkQueuePresentKHR(g.queue, &pi);
    g_prof_present_ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - tPre).count();
    if (r == VK_ERROR_OUT_OF_DATE_KHR || r == VK_SUBOPTIMAL_KHR) { destroy_swapchain(); create_swapchain(); }
    else if (r != VK_SUCCESS) fail("present", r);
}
// patch 279: while the pause menu is open its picture is drawn over every frame.  The game is paused by its own + button (pause_menu.cpp sends it).
void gfx_present(uint64_t) {
    if (!g.up || !g.windowed) return;
    present_once(menu_is_open());
}
#else
bool gfx_init(void*) { return false; }
void gfx_present(uint64_t) {}
#endif
