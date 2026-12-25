// ---------- Frame generation (DM_FRAMEGEN=2): a frame made between each two of the game's, by Lossless Scaling's frame generation (LSFG) ----------
// Included by front_android.c before frame_draw. The passes are dm/third_party/lsfg (DS Forever's port of lsfg-vk, GPL-3.0-or-later), on the player's own Lossless.dll:
// <external files>/Lossless.dll, beside env.txt. Its shaders are read out of it once into <external files>/lossless_fp16.lsfgcache (or _fp32), made again when the DLL
// changes. No DLL, a DLL without the shaders, or anything the passes cannot make: one [framegen] line, and the frames are shown as before.
//   The settings (env.txt): DM_FRAMEGEN=2 turns it on (the multiplier: only 2, one frame made between two of the game's). DM_FRAMEGEN_FLOW=<0.25..1>: the scale of the
//   optical flow (default 0.5; lower is cheaper). DM_FRAMEGEN_TARGET=<Hz>: the rate the shown frames may reach (default the display's refresh; 0: a frame made after every
//   one of the game's, even past the display's rate). DM_FRAMEGEN_FP16=0: the fp32 shaders, where the fp16 ones would run (gfx_vk.c asks for shaderFloat16).
//   The port has the performance mode's passes only (lsfg_dll.h LSFG_SHADER_PERF_*): DM_FRAMEGEN_PERF has nothing to choose.
// Each new frame of the game: copied, cropped and upright, at its own size into g_fg_src (the frame is let go once that copy is done, as the blit of frame_draw lets it
// go today); LSFG's passes on it; the frame between it and the one before into g_fg_out; that one presented, then the game's frame. Both are blitted letterboxed into
// the swapchain as frame_draw does. With the display's timing (VK_GOOGLE_display_timing) the game's frame is shown half its interval after the time it was given, and
// the made one half-way between the game's last frame and this one: the latency of half a frame of the game, for the frame between them
#include "../third_party/lsfg/vkr_lsfg.h"
#include "../third_party/lsfg/lsfg_dll.h"

static int g_fg = -1;   // -1 not looked at yet, 0 off, 1 on
static VkrLsfg *g_fg_ctx;
static VkImage g_fg_src, g_fg_out; static VkDeviceMemory g_fg_srcm, g_fg_outm; static VkImageView g_fg_view;   // g_fg_view: g_fg_out as R8G8B8A8_UNORM, LSFG's storage target
// DM_FRAMEGEN=3 or 4 (12-14, City Trial on the Thor at 30-40 fps of the game, its screen 120 Hz): up to 2 or 3 frames made between two of the game's, the 2nd and 3rd into these
static VkImage g_fg_outx[2]; static VkDeviceMemory g_fg_outmx[2]; static VkImageView g_fg_viewx[2]; static int g_fg_mult = 2;
static uint32_t g_fg_w, g_fg_h; static int g_fg_srgb = -1;
enum { FG_COPY, FG_PASSES, FG_GEN, FG_GEN1, FG_GEN2, FG_REAL, FG_CBS };   // FG_GEN..FG_GEN2: the made frames' presents
static VkCommandBuffer g_fg_cb[FG_CBS]; static VkFence g_fg_fence[FG_CBS]; static VkSemaphore g_fg_acq[4], g_fg_done[4];   // the semaphores: FG_GEN..FG_GEN2's, FG_REAL's
static VkQueryPool g_fg_qp; static double g_fg_tick; static uint64_t g_fg_tsmask; static int g_fg_qpend;   // the passes' GPU time: two timestamps around them
static float g_fg_flow = 0.5f, g_fg_hz = -1; static int g_fg_target = -1;
static uint64_t g_fg_vlast;   // the vsync the game's last frame was given (fg_slots; 0 = none)
static uint64_t g_fg_ahead;   // made frames left out as the queue was already 2 vsyncs ahead (fg_log)
static uint64_t g_fg_prev_n, g_fg_prev_show, g_fg_prev_mono, g_fg_prev_at, g_fg_d;   // the game's last frame: its number, the time it was given, when it came, when it was shown
static uint64_t g_fg_gd, g_fg_fast;   // the game's own frame interval (smoothed, from its frame numbers); frames left unmade as the game ran faster than 2/3 of the refresh
static uint64_t g_fg_log_t, g_fg_real, g_fg_gen, g_fg_skip, g_fg_gpu_ns, g_fg_gpu_n, g_fg_late;   // since the last [framegen] line

static void fg_free(void) {   // everything fg_init and fg_res made (the device idle for them: their fences waited)
    if (g_fg_cb[0]) vkWaitForFences(g_dev, FG_CBS, g_fg_fence, 1, UINT64_MAX);
    if (g_fg_ctx) { vkr_lsfg_destroy(g_fg_ctx); g_fg_ctx = NULL; }
    if (g_fg_view) vkDestroyImageView(g_dev, g_fg_view, NULL);
    if (g_fg_src) vkDestroyImage(g_dev, g_fg_src, NULL);
    if (g_fg_out) vkDestroyImage(g_dev, g_fg_out, NULL);
    if (g_fg_srcm) vkFreeMemory(g_dev, g_fg_srcm, NULL);
    if (g_fg_outm) vkFreeMemory(g_dev, g_fg_outm, NULL);
    g_fg_view = VK_NULL_HANDLE; g_fg_src = g_fg_out = VK_NULL_HANDLE; g_fg_srcm = g_fg_outm = VK_NULL_HANDLE; g_fg_w = g_fg_h = 0; g_fg_srgb = -1;
    for (int i = 0; i < 2; i++) { if (g_fg_viewx[i]) vkDestroyImageView(g_dev, g_fg_viewx[i], NULL); if (g_fg_outx[i]) vkDestroyImage(g_dev, g_fg_outx[i], NULL); if (g_fg_outmx[i]) vkFreeMemory(g_dev, g_fg_outmx[i], NULL);
        g_fg_viewx[i] = VK_NULL_HANDLE; g_fg_outx[i] = VK_NULL_HANDLE; g_fg_outmx[i] = VK_NULL_HANDLE; }
    for (int i = 0; i < FG_CBS; i++) { if (g_fg_fence[i]) vkDestroyFence(g_dev, g_fg_fence[i], NULL); g_fg_fence[i] = VK_NULL_HANDLE; }
    for (int i = 0; i < 4; i++) { if (g_fg_acq[i]) vkDestroySemaphore(g_dev, g_fg_acq[i], NULL); if (g_fg_done[i]) vkDestroySemaphore(g_dev, g_fg_done[i], NULL); g_fg_acq[i] = g_fg_done[i] = VK_NULL_HANDLE; }
    if (g_fg_qp) { PFN_vkDestroyQueryPool d = (PFN_vkDestroyQueryPool)vkGetDeviceProcAddr(g_dev, "vkDestroyQueryPool"); if (d) d(g_dev, g_fg_qp, NULL); g_fg_qp = VK_NULL_HANDLE; }
}
static void fg_off(const char *why) { LOG("[framegen] off: %s; the game's frames are shown as they come", why); fg_free(); g_fg = 0; }

// The port's Vulkan table (vk_dispatch.h) from the host's: instance functions from the pointers vk_driver.c loaded, device functions from the device
static int fg_dispatch(void) {
    memset(&vkd, 0, sizeof vkd);
    vkd.GetDeviceProcAddr = vkGetDeviceProcAddr; vkd.CreateInstance = vkCreateInstance; vkd.DestroyInstance = vkDestroyInstance;
    vkd.EnumeratePhysicalDevices = vkEnumeratePhysicalDevices; vkd.GetPhysicalDeviceProperties = vkGetPhysicalDeviceProperties;
    vkd.GetPhysicalDeviceMemoryProperties = vkGetPhysicalDeviceMemoryProperties; vkd.GetPhysicalDeviceFeatures2 = vkGetPhysicalDeviceFeatures2;
    vkd.GetPhysicalDeviceQueueFamilyProperties = vkGetPhysicalDeviceQueueFamilyProperties; vkd.GetPhysicalDeviceFormatProperties = vkGetPhysicalDeviceFormatProperties;
    vkd.GetPhysicalDeviceImageFormatProperties = vkGetPhysicalDeviceImageFormatProperties; vkd.CreateDevice = vkCreateDevice;
#define FG_D(fn) vkd.fn = (PFN_vk##fn)vkGetDeviceProcAddr(g_dev, "vk" #fn);
    FG_D(DestroyDevice) FG_D(GetDeviceQueue) FG_D(DeviceWaitIdle) FG_D(CreateBuffer) FG_D(DestroyBuffer) FG_D(GetBufferMemoryRequirements) FG_D(AllocateMemory)
    FG_D(FreeMemory) FG_D(BindBufferMemory) FG_D(MapMemory) FG_D(UnmapMemory) FG_D(CreateImage) FG_D(DestroyImage) FG_D(GetImageMemoryRequirements)
    FG_D(BindImageMemory) FG_D(CreateImageView) FG_D(DestroyImageView) FG_D(CreateSampler) FG_D(DestroySampler) FG_D(CreateDescriptorSetLayout)
    FG_D(DestroyDescriptorSetLayout) FG_D(CreateDescriptorPool) FG_D(DestroyDescriptorPool) FG_D(AllocateDescriptorSets) FG_D(UpdateDescriptorSets)
    FG_D(CreatePipelineLayout) FG_D(DestroyPipelineLayout) FG_D(CreateGraphicsPipelines) FG_D(CreateComputePipelines) FG_D(DestroyPipeline)
    FG_D(CreateShaderModule) FG_D(DestroyShaderModule) FG_D(CmdBindPipeline) FG_D(CmdBindDescriptorSets) FG_D(CmdPipelineBarrier) FG_D(CmdCopyBufferToImage)
    FG_D(CmdBlitImage) FG_D(CmdCopyImage) FG_D(CmdDispatch) FG_D(QueueSubmit) FG_D(QueueWaitIdle)
#undef FG_D
    return vkd.CreateImage && vkd.CreateComputePipelines && vkd.CreateSampler && vkd.DestroySampler && vkd.CmdDispatch && vkd.CmdCopyImage && vkd.UpdateDescriptorSets;
}

// Once, at the game's first frame, before the frame is held: the setting, the DLL, its shaders' cache, the passes' shader modules, the command buffers
static void fg_init(void) {
    const char *e = getenv("DM_FRAMEGEN"); int mult = e ? atoi(e) : 0;
    if (mult < 2) { g_fg = 0; return; }
    g_fg_mult = mult > 4 ? 4 : mult;
    if (mult > 4) LOG("[framegen] DM_FRAMEGEN=%d: at most 4 (3 frames made between two of the game's)", mult);
    if ((e = getenv("DM_FRAMEGEN_FLOW")) && *e) { float f = (float)atof(e); g_fg_flow = !(f >= 0.25f) ? 0.25f : f > 1.f ? 1.f : f; }   // !(>=): NaN too (it would rebuild the chain every frame)
    if ((e = getenv("DM_FRAMEGEN_TARGET")) && *e) g_fg_target = atoi(e) < 0 ? 0 : atoi(e);
    if (getenv("DM_FRAMEGEN_PERF")) LOG("[framegen] DM_FRAMEGEN_PERF: the passes are always the performance mode's (the port has no others)");
    vkb_ctx *c = vkb();
    char dll[700], cache[700]; snprintf(dll, sizeof dll, "%s/Lossless.dll", g_ext);
    if (!exists(dll)) { g_fg = 0; LOG("[framegen] off: DM_FRAMEGEN=%d but no Lossless.dll at %s (Lossless Scaling's, from its Steam folder)", mult, dll); return; }
    int fp16 = c && c->fg_fp16;
    snprintf(cache, sizeof cache, "%s/lossless_%s.lsfgcache", g_ext, fp16 ? "fp16" : "fp32");
    bool same = false;
    if (!exists(cache) || lsfg_cache_matches_source(cache, dll, &same) != LSFG_OK || !same) {
        uint64_t t0 = mono_ns(); LsfgStatus st = lsfg_build_cache(dll, cache, fp16 != 0);
        static const char *const why[] = {"ok", "not readable", "unreadable file", "not a Windows DLL", "its shaders are missing (an older or newer Lossless Scaling?)",
                                          "it has no SPIR-V shaders (the DXBC ones are not translated here)", "the cache could not be written"};
        if (st != LSFG_OK) { g_fg = 0; LOG("[framegen] off: Lossless.dll's shaders could not be read out (%d: %s)", (int)st, (unsigned)st < 7 ? why[st] : "?"); return; }
        LOG("[framegen] the shaders of %s read into %s in %.0f ms", dll, cache, (mono_ns() - t0) / 1e6);
    }
    LsfgVariant var = lsfg_cache_variant(cache);
    if (var == LSFG_VARIANT_FP16 && !fp16) { g_fg = 0; LOG("[framegen] off: Lossless.dll has only fp16 shaders and the device has no shaderFloat16"); unlink(cache); return; }
    if (!fg_dispatch()) { g_fg = 0; LOG("[framegen] off: the device lacks a Vulkan function the passes call"); return; }
    uint64_t t0 = mono_ns();
    if (!(g_fg_ctx = vkr_lsfg_create(g_dev, g_pd, cache))) { g_fg = 0; LOG("[framegen] off: the shader modules from %s could not be made", cache); return; }
    VkCommandBufferAllocateInfo ca = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = g_cpool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = FG_CBS};
    VkFenceCreateInfo fc = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO, .flags = VK_FENCE_CREATE_SIGNALED_BIT};
    VkSemaphoreCreateInfo sc = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    int ok = vkAllocateCommandBuffers(g_dev, &ca, g_fg_cb) == VK_SUCCESS;
    for (int i = 0; ok && i < FG_CBS; i++) ok = vkCreateFence(g_dev, &fc, NULL, &g_fg_fence[i]) == VK_SUCCESS;
    for (int i = 0; ok && i < 4; i++) ok = vkCreateSemaphore(g_dev, &sc, NULL, &g_fg_acq[i]) == VK_SUCCESS && vkCreateSemaphore(g_dev, &sc, NULL, &g_fg_done[i]) == VK_SUCCESS;
    if (!ok) { memset(g_fg_cb, 0, sizeof g_fg_cb); fg_off("no command buffers, fences or semaphores"); return; }
    // the passes' GPU time, where the queue writes timestamps
    VkQueueFamilyProperties qf[16]; uint32_t nq = 16; vkGetPhysicalDeviceQueueFamilyProperties(g_pd, &nq, qf);
    uint32_t bits = g_qf < nq ? qf[g_qf].timestampValidBits : 0;
    VkQueryPoolCreateInfo qc = {.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO, .queryType = VK_QUERY_TYPE_TIMESTAMP, .queryCount = 2};
    if (bits && c && vkCreateQueryPool(g_dev, &qc, NULL, &g_fg_qp) == VK_SUCCESS) { g_fg_tick = c->props.limits.timestampPeriod; g_fg_tsmask = bits >= 64 ? ~0ull : (1ull << bits) - 1; }
    else g_fg_qp = VK_NULL_HANDLE;
    g_fg = 1;
    LOG("[framegen] on: up to %d frame(s) made between two of the game's (Lossless.dll, %s shaders, flow scale %.2f, %s), shader modules in %.0f ms; GPU time %s",
        g_fg_mult - 1, var == LSFG_VARIANT_FP16 ? "fp16" : "fp32", g_fg_flow, g_fg_target == 0 ? "a frame after every one of the game's" : g_fg_target > 0 ? "up to DM_FRAMEGEN_TARGET Hz" : "up to the display's refresh",
        (mono_ns() - t0) / 1e6, g_fg_qp ? "measured" : "not measured (no timestamps on the queue)");
}

static int fg_image(VkImage *img, VkDeviceMemory *mem, VkFormat f, VkImageCreateFlags fl, VkImageUsageFlags use, uint32_t w, uint32_t h) {
    VkImageCreateInfo ic = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .flags = fl, .imageType = VK_IMAGE_TYPE_2D, .format = f, .extent = {w, h, 1}, .mipLevels = 1, .arrayLayers = 1,
                            .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL, .usage = use, .sharingMode = VK_SHARING_MODE_EXCLUSIVE, .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED};
    if (vkCreateImage(g_dev, &ic, NULL, img) != VK_SUCCESS) { *img = VK_NULL_HANDLE; return 0; }
    VkMemoryRequirements mr; vkGetImageMemoryRequirements(g_dev, *img, &mr);
    VkPhysicalDeviceMemoryProperties mp; vkGetPhysicalDeviceMemoryProperties(g_pd, &mp);
    uint32_t mt = 0; for (; mt < mp.memoryTypeCount; mt++) if ((mr.memoryTypeBits >> mt & 1) && (mp.memoryTypes[mt].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)) break;
    VkMemoryAllocateInfo ma = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = mr.size, .memoryTypeIndex = mt};
    if (mt == mp.memoryTypeCount || vkAllocateMemory(g_dev, &ma, NULL, mem) != VK_SUCCESS) { *mem = VK_NULL_HANDLE; return 0; }
    return vkBindImageMemory(g_dev, *img, *mem, 0) == VK_SUCCESS;
}
// The images at the frame's size and encoding, and LSFG's passes for that size (made again when either changes). g_fg_src and g_fg_out keep the frame's bytes:
// R8G8B8A8_SRGB for an sRGB frame (a blit from one sRGB image into another carries them), else UNORM. LSFG reads and writes UNORM: its inputs are raw copies of
// g_fg_src, and it writes g_fg_out through a UNORM view (MUTABLE_FORMAT, and EXTENDED_USAGE for the storage use an sRGB format lacks)
static int fg_res(uint32_t w, uint32_t h, int srgb) {
    vkWaitForFences(g_dev, FG_CBS, g_fg_fence, 1, UINT64_MAX);
    if (g_fg_view) vkDestroyImageView(g_dev, g_fg_view, NULL);
    if (g_fg_src) vkDestroyImage(g_dev, g_fg_src, NULL);
    if (g_fg_out) vkDestroyImage(g_dev, g_fg_out, NULL);
    if (g_fg_srcm) vkFreeMemory(g_dev, g_fg_srcm, NULL);
    if (g_fg_outm) vkFreeMemory(g_dev, g_fg_outm, NULL);
    g_fg_view = VK_NULL_HANDLE; g_fg_src = g_fg_out = VK_NULL_HANDLE; g_fg_srcm = g_fg_outm = VK_NULL_HANDLE; g_fg_w = g_fg_h = 0;
    for (int i = 0; i < 2; i++) { if (g_fg_viewx[i]) vkDestroyImageView(g_dev, g_fg_viewx[i], NULL); if (g_fg_outx[i]) vkDestroyImage(g_dev, g_fg_outx[i], NULL); if (g_fg_outmx[i]) vkFreeMemory(g_dev, g_fg_outmx[i], NULL);
        g_fg_viewx[i] = VK_NULL_HANDLE; g_fg_outx[i] = VK_NULL_HANDLE; g_fg_outmx[i] = VK_NULL_HANDLE; }
    VkFormat f = srgb ? VK_FORMAT_R8G8B8A8_SRGB : VK_FORMAT_R8G8B8A8_UNORM;
    if (!fg_image(&g_fg_src, &g_fg_srcm, f, 0, VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, w, h)) return 0;
    if (!fg_image(&g_fg_out, &g_fg_outm, f, srgb ? VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT | VK_IMAGE_CREATE_EXTENDED_USAGE_BIT : 0,
                  VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, w, h)) return 0;
    VkImageViewUsageCreateInfo vu = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_USAGE_CREATE_INFO, .usage = VK_IMAGE_USAGE_STORAGE_BIT};
    VkImageViewCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .pNext = srgb ? &vu : NULL, .image = g_fg_out, .viewType = VK_IMAGE_VIEW_TYPE_2D,
                                .format = VK_FORMAT_R8G8B8A8_UNORM, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    if (vkCreateImageView(g_dev, &vi, NULL, &g_fg_view) != VK_SUCCESS) { g_fg_view = VK_NULL_HANDLE; return 0; }
    for (int i = 0; i < g_fg_mult - 2; i++) {   // DM_FRAMEGEN=3/4: the 2nd and 3rd made frames' images
        if (!fg_image(&g_fg_outx[i], &g_fg_outmx[i], f, srgb ? VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT | VK_IMAGE_CREATE_EXTENDED_USAGE_BIT : 0, VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, w, h)) return 0;
        vi.image = g_fg_outx[i]; if (vkCreateImageView(g_dev, &vi, NULL, &g_fg_viewx[i]) != VK_SUCCESS) { g_fg_viewx[i] = VK_NULL_HANDLE; return 0; } }
    vkr_lsfg_forget_targets(g_fg_ctx);
    uint64_t t0 = mono_ns();
    if (!vkr_lsfg_prepare(g_fg_ctx, w, h, VK_FORMAT_R8G8B8A8_UNORM)) return 0;
    g_fg_w = w; g_fg_h = h; g_fg_srgb = srgb; g_fg_prev_n = g_fg_prev_show = g_fg_prev_mono = g_fg_prev_at = g_fg_vlast = 0; g_fg_qpend = 0;
    float fs = vkr_lsfg_built_flow_scale(g_fg_ctx);   // what the chain was built with, not what was asked for (as lsfg_mipmaps.cpp sizes the flow: the frame's size times it)
    LOG("[framegen] passes made for %ux%u frames (%s), optical flow at %ux%u (scale %.2f, DM_FRAMEGEN_FLOW %.2f) in %.0f ms", w, h, srgb ? "sRGB" : "UNORM",
        (unsigned)((float)w * fs), (unsigned)((float)h * fs), (double)fs, (double)g_fg_flow, (mono_ns() - t0) / 1e6);
    return 1;
}

static void fg_submit(int k, VkSemaphore wait, VkSemaphore signal) {
    VkPipelineStageFlags ws = VK_PIPELINE_STAGE_TRANSFER_BIT;
    VkSubmitInfo si = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .waitSemaphoreCount = wait ? 1 : 0, .pWaitSemaphores = &wait, .pWaitDstStageMask = &ws, .commandBufferCount = 1,
                       .pCommandBuffers = &g_fg_cb[k], .signalSemaphoreCount = signal ? 1 : 0, .pSignalSemaphores = &signal};
    pthread_mutex_lock(&vkb()->qmu); vkQueueSubmit(g_q, 1, &si, g_fg_fence[k]); pthread_mutex_unlock(&vkb()->qmu);
}
static void fg_begin(int k) {
    vkResetFences(g_dev, 1, &g_fg_fence[k]); vkResetCommandBuffer(g_fg_cb[k], 0);
    VkCommandBufferBeginInfo cbi = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
    vkBeginCommandBuffer(g_fg_cb[k], &cbi);
}
// src (w x h, GENERAL, its writes done before this submit) letterboxed into a swapchain image and presented at `at` (0: as soon as it can). → 1 presented
static int fg_present(int k, VkImage src, uint32_t w, uint32_t h, uint64_t at) {
    int s = k - FG_GEN; uint32_t idx;
    VkResult r = vkAcquireNextImageKHR(g_dev, g_sc, 100000000ull, g_fg_acq[s], VK_NULL_HANDLE, &idx);
    if (r == VK_ERROR_OUT_OF_DATE_KHR) g_sc_stale = 1;
    if (r != VK_SUCCESS && r != VK_SUBOPTIMAL_KHR) return 0;
    fg_begin(k); VkCommandBuffer cb = g_fg_cb[k];
    VkMemoryBarrier mw = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT, .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT};
    VkImageMemoryBarrier b = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT, .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
        .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = g_img[idx], .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &mw, 0, NULL, 1, &b);
    double sx = (double)g_ext2.width / w, sy = (double)g_ext2.height / h, sc = sx < sy ? sx : sy;   // as frame_draw: scaled to fit, its aspect kept
    int dw = (int)(w * sc), dh = (int)(h * sc), dx = ((int)g_ext2.width - dw) / 2, dy = ((int)g_ext2.height - dh) / 2;
    if (sc_clear(dx, dy, dw, dh)) {   // the bars black (front_android.c sc_clear); not where the blit covers the whole image, as 1280x720 into 1920x1080 does
        VkClearColorValue black = {{0, 0, 0, 1}}; VkImageSubresourceRange all = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        vkCmdClearColorImage(cb, g_img[idx], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &black, 1, &all);
        VkMemoryBarrier mb = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT, .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT};
        vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &mb, 0, NULL, 0, NULL);
    }
    VkImageBlit bl = {.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .srcOffsets = {{0, 0, 0}, {(int)w, (int)h, 1}},
                      .dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .dstOffsets = {{dx, dy, 0}, {dx + dw, dy + dh, 1}}};
    vkCmdBlitImage(cb, src, VK_IMAGE_LAYOUT_GENERAL, g_img[idx], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &bl, VK_FILTER_LINEAR);
    b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; b.dstAccessMask = 0; b.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL; b.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, NULL, 0, NULL, 1, &b);
    vkEndCommandBuffer(cb);
    VkPipelineStageFlags ws = VK_PIPELINE_STAGE_TRANSFER_BIT;
    VkSubmitInfo si = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .waitSemaphoreCount = 1, .pWaitSemaphores = &g_fg_acq[s], .pWaitDstStageMask = &ws, .commandBufferCount = 1,
                       .pCommandBuffers = &cb, .signalSemaphoreCount = 1, .pSignalSemaphores = &g_fg_done[s]};
    int timed = vkb()->has_display_timing; if (timed && at && mono_ns() > at) g_fg_late++;
    VkPresentTimeGOOGLE pt = {g_vs_id++, timed ? at : 0};
    VkPresentTimesInfoGOOGLE pti = {.sType = VK_STRUCTURE_TYPE_PRESENT_TIMES_INFO_GOOGLE, .swapchainCount = 1, .pTimes = &pt};
    VkPresentInfoKHR pi = {.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR, .pNext = timed ? &pti : NULL, .waitSemaphoreCount = 1, .pWaitSemaphores = &g_fg_done[s], .swapchainCount = 1,
                           .pSwapchains = &g_sc, .pImageIndices = &idx};
    pthread_mutex_lock(&vkb()->qmu); vkQueueSubmit(g_q, 1, &si, g_fg_fence[k]); r = vkQueuePresentKHR(g_q, &pi); pthread_mutex_unlock(&vkb()->qmu);
    if (r == VK_ERROR_OUT_OF_DATE_KHR) g_sc_stale = 1;
    return 1;
}

static void fg_log(uint64_t now) {
    if (!g_fg_log_t) { g_fg_log_t = now; return; }
    double s = (now - g_fg_log_t) / 1e9; if (s < 1.0) return;
    LOG("[framegen] %.1f s: %llu game frames + %llu made presented (%.1f + %.1f fps), %llu of the game's not shown, %llu not made (the game at %.1f fps, over 2/3 of the refresh), %llu presents past their time, %llu made frames left out 2 vsyncs ahead; LSFG GPU %s%.2f ms a game frame; display %.2f Hz",
        s, (unsigned long long)g_fg_real, (unsigned long long)g_fg_gen, g_fg_real / s, g_fg_gen / s, (unsigned long long)g_fg_skip, (unsigned long long)g_fg_fast, g_fg_gd ? 1e9 / g_fg_gd : 0.0, (unsigned long long)g_fg_late, (unsigned long long)g_fg_ahead,
        g_fg_gpu_n ? "" : "(not measured) ", g_fg_gpu_n ? g_fg_gpu_ns / 1e6 / g_fg_gpu_n : 0.0, g_fg_hz > 0 ? g_fg_hz : 0.0);
    g_fg_log_t = now; g_fg_real = g_fg_gen = g_fg_skip = g_fg_gpu_ns = g_fg_gpu_n = g_fg_late = g_fg_fast = g_fg_ahead = 0;
}

// frame_draw's frame with frame generation, the frame held (vkb_frame_lock). → 1: drawn or put off, and the frame let go; 0: frame generation is off, the frame still held
static int fg_draw(const vkb_frame *fr) {
    if (g_fg != 1) return 0;
    uint32_t cw = fr->crop[2] > 0 ? (uint32_t)fr->crop[2] : fr->w, ch = fr->crop[3] > 0 ? (uint32_t)fr->crop[3] : fr->h;
    int srgb = fr->fmt == VK_FORMAT_R8G8B8A8_SRGB || fr->fmt == VK_FORMAT_B8G8R8A8_SRGB || fr->fmt == VK_FORMAT_A8B8G8R8_SRGB_PACK32;
    vkWaitForFences(g_dev, FG_CBS, g_fg_fence, 1, UINT64_MAX);   // the last frame's copy, passes and presents
    // The display's refresh, and with it the settings, BEFORE the passes are made for this frame's size. vkr_lsfg_configure is what stores DM_FRAMEGEN_FLOW in
    // the context, and vkr_lsfg_prepare sizes the optical flow from what is stored: made first, at the game's first frame, the passes took the context's 1.0
    // default and nothing made them again, so the flow ran at the frame's full 1280x720 instead of 640x360 (fg2.log, 11-22: "flow scale 0.50" on, then 
    //; LSFG 1.87-1.98 ms of GPU a game frame). The pacer keeps its settings through the Reset prepare does
    uint64_t rr = atomic_load(&g_vs_r); float hz = rr ? (float)(1e9 / rr) : 0.f;   // the display's refresh (vs_read)
    if (hz != g_fg_hz) {
        g_fg_hz = hz;
        uint32_t target = g_fg_target >= 0 ? (uint32_t)g_fg_target : hz > 0 ? (uint32_t)(hz + 0.5f) : 60u;
        vkr_lsfg_configure(g_fg_ctx, (uint32_t)g_fg_mult, target, g_fg_flow, hz);
        LOG("[framegen] display %.2f Hz: frames made up to %u shown a second%s", hz, target, target ? "" : " (none: one after each of the game's)");
    }
    // The images and passes for this size, without the frame held (pipelines take a while): it is shown next time. Made again as well where the passes are not
    // the ones the settings ask for (vkr_lsfg_needs_rebuild: their flow scale is not the stored one), so a refresh change that configures again cannot leave
    // the flow at a scale other than DM_FRAMEGEN_FLOW's
    if (cw != g_fg_w || ch != g_fg_h || srgb != g_fg_srgb || vkr_lsfg_needs_rebuild(g_fg_ctx, cw, ch, VK_FORMAT_R8G8B8A8_UNORM)) {
        vkb_frame_unlock();
        if (!fg_res(cw, ch, srgb)) fg_off("the images or LSFG's passes for this frame size could not be made");
        return 1;
    }
    if (g_fg_qpend) {   // the passes' time, last frame
        uint64_t ts[2]; PFN_vkGetQueryPoolResults gr = vkGetQueryPoolResults;
        if (gr(g_dev, g_fg_qp, 0, 2, sizeof ts, ts, sizeof ts[0], VK_QUERY_RESULT_64_BIT) == VK_SUCCESS) {
            uint64_t d = (ts[1] - ts[0]) & g_fg_tsmask; g_fg_gpu_ns += (uint64_t)(d * g_fg_tick); g_fg_gpu_n++; }
        g_fg_qpend = 0;
    }
    uint32_t gens = vkr_lsfg_plan(g_fg_ctx, (uint32_t)(g_fg_mult - 1), fr->n);   // 0 until the passes have 3 frames, after a gap, or where the display has no room for one
    // No made frame while the game itself runs faster than two thirds of the refresh (40 fps at 60 Hz): a made frame then only takes a vsync from one of the game's.
    // The game's rate is read from its frame numbers (g_fg_gd), not from the frames taken here: with a frame made after each, two presents a frame held this loop
    // to 30 of the game's frames a second at 60 Hz, the rest went unshown (City Trial, 11-22: 30 + 30 shown, 15-23 of the game's not shown), and the plan, timed by
    // the frames taken, saw a 30 fps game and kept making them
    if (gens && g_fg_gd && hz > 0 && (double)g_fg_gd < 1.5e9 / hz) { gens = 0; g_fg_fast++; }
    if (gens > 1 && g_fg_gd && hz > 0) {   // more than one: only as many as the refresh has vsyncs for in one of the game's frames (4 at 30 fps and 120 Hz: 3 made)
        int fit = (int)((double)g_fg_gd * hz / 1e9 + 0.2) - 1; if (fit < 1) fit = 1; if ((uint32_t)fit < gens) gens = (uint32_t)fit; }
    uint64_t show = fr->show_at, n = fr->n, now = mono_ns();
    // 1. the frame, cropped and upright, into g_fg_src; the frame is let go once that is done
    fg_begin(FG_COPY); VkCommandBuffer cb = g_fg_cb[FG_COPY];
    VkImageMemoryBarrier b = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT, .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
        .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = g_fg_src, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    VkMemoryBarrier mw = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT, .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT};   // the game's frame, as frame_draw's barrier
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &mw, 0, NULL, 1, &b);
    VkImageBlit bl = {.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .srcOffsets = {{fr->crop[0], fr->crop[1], 0}, {fr->crop[0] + (int)cw, fr->crop[1] + (int)ch, 1}},
                      .dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .dstOffsets = {{0, 0, 0}, {(int)cw, (int)ch, 1}}};
    if (fr->flip) { bl.srcOffsets[0].y = fr->crop[1] + (int)ch; bl.srcOffsets[1].y = fr->crop[1]; }   // stored bottom-up (frame_draw)
    vkCmdBlitImage(cb, fr->img, VK_IMAGE_LAYOUT_GENERAL, g_fg_src, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &bl, VK_FILTER_NEAREST);
    b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; b.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_SHADER_READ_BIT;
    b.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL; b.newLayout = VK_IMAGE_LAYOUT_GENERAL;
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, NULL, 0, NULL, 1, &b);
    vkEndCommandBuffer(cb);
    fg_submit(FG_COPY, VK_NULL_HANDLE, VK_NULL_HANDLE);
    vkWaitForFences(g_dev, 1, &g_fg_fence[FG_COPY], 1, UINT64_MAX);
    g_shown = n; vkb_frame_unlock();
    // 2. LSFG: the frame into its history and its shared passes; the frame between the last one and this into g_fg_out
    fg_begin(FG_PASSES); cb = g_fg_cb[FG_PASSES];
    if (g_fg_qp) { vkCmdResetQueryPool(cb, g_fg_qp, 0, 2); vkCmdWriteTimestamp(cb, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, g_fg_qp, 0); }
    vkr_lsfg_process(g_fg_ctx, cb, g_fg_src, cw, ch, gens);
    for (uint32_t g = 0; g < gens; g++) vkr_lsfg_generate_into(g_fg_ctx, cb, g, g, g ? g_fg_outx[g - 1] : g_fg_out, g ? g_fg_viewx[g - 1] : g_fg_view, cw, ch);
    if (g_fg_qp) { vkCmdWriteTimestamp(cb, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, g_fg_qp, 1); g_fg_qpend = 1; }
    vkEndCommandBuffer(cb);
    fg_submit(FG_PASSES, VK_NULL_HANDLE, VK_NULL_HANDLE);
    // 3. the times: the game's frame half its interval after the time it was given, the made one half-way between the last shown and this
    uint64_t d = show && g_fg_prev_show && show > g_fg_prev_show ? show - g_fg_prev_show : g_fg_prev_mono ? now - g_fg_prev_mono : 0;
    if (d > 100000000ull) d = 0;   // a gap (loading, the pause menu): nothing to go by
    if (d) g_fg_d = g_fg_d ? (3 * g_fg_d + d) / 4 : d;
    if (d && g_fg_prev_n && n > g_fg_prev_n) { uint64_t gd = d / (n - g_fg_prev_n); g_fg_gd = g_fg_gd ? (3 * g_fg_gd + gd) / 4 : gd; }   // the game's own frame interval
    uint64_t at = show ? show + g_fg_d / 2 : 0, gat = at && g_fg_prev_at && at > g_fg_prev_at && d ? (g_fg_prev_at + at) / 2 : 0;
    if (g_fg_prev_n && n > g_fg_prev_n + 1) g_fg_skip += n - g_fg_prev_n - 1;
    vs_read();
    // 4. each present its own vsync (fg_slots, 12-19). The times above were the game's pacing grid's: its frame half its interval after the time it was given, the
    // made one half-way back. The game mostly runs late of that grid (City Trial 35-45 fps on a 60 fps grid: 63-68 of ~68 presents a second past their time), so
    // both went in at once with times already past, and the compositor, finding two frames due at the same vsync, showed only the newer: SurfaceFlinger's own
    // count (dumpsys SurfaceFlinger --latency) was 54 frames a second on screen with frame generation, 58 without, while this loop logged 34 + 34 to 60 + 60
    // presented. Now the made frames take the first vsync a present queued now can still make (and after the game's last frame's), one each, and the game's frame
    // the next: the game's frame one refresh later than it could have been (8.3 ms at 120 Hz), the made one where it belongs, before it. Where the queue is already
    // 2 vsyncs past the earliest (the game coming faster than the slots go), no frame is made this time, so the delay cannot grow. DM_FRAMEGEN_SLOTS=0: the old
    // times. DM_FRAMEGEN_LEAD_US: how long before a vsync a present must be queued to make it (default 1.25 refreshes: 10.4 ms at 120 Hz)
    uint64_t R = atomic_load(&g_vs_r), V = atomic_load(&g_vs_at);
    static int slots = -1; static uint64_t lead_us;
    if (slots < 0) { const char *e = getenv("DM_FRAMEGEN_SLOTS"); slots = !(e && *e == '0');
        e = getenv("DM_FRAMEGEN_LEAD_US"); lead_us = e && atoi(e) > 0 ? (uint64_t)atoi(e) : 0;
        LOG("[framegen] each present its own vsync: %s (DM_FRAMEGEN_SLOTS), queued %s before it (DM_FRAMEGEN_LEAD_US)", slots ? "on" : "off", lead_us ? "as set" : "1.25 refreshes"); }
    if (slots && vkb()->has_display_timing && R >= 4000000ull && V && d) {
        uint64_t lead = lead_us ? lead_us * 1000ull : R + R / 4, e = now + lead;
        uint64_t s0 = e > V ? V + (e - V + R - 1) / R * R : V;   // the first vsync a present queued now can still make
        if (g_fg_vlast && g_fg_vlast + R > s0) {
            if (gens && g_fg_vlast + R > s0 + 2 * R) { gens = 0; g_fg_ahead++; }   // already 2 vsyncs ahead: no made frame now
            s0 = g_fg_vlast + R; }
        for (uint32_t g = 0; g < gens; g++)
            if (fg_present(FG_GEN + (int)g, g ? g_fg_outx[g - 1] : g_fg_out, cw, ch, s0 + g * R - R / 2)) g_fg_gen++;
        uint64_t sr = s0 + gens * R;
        if (fg_present(FG_REAL, g_fg_src, cw, ch, sr - R / 2)) g_fg_real++;
        g_fg_vlast = sr; at = sr - R / 2;
    } else {
    g_fg_vlast = 0;
    for (uint32_t g = 0; g < gens; g++) {   // evenly between the last shown and this one (gat: the half-way time of one made frame)
        uint64_t ga = gens == 1 ? gat : gat ? g_fg_prev_at + (at - g_fg_prev_at) * (g + 1) / (gens + 1) : 0;
        if (fg_present(FG_GEN + (int)g, g ? g_fg_outx[g - 1] : g_fg_out, cw, ch, ga)) g_fg_gen++; }
    if (fg_present(FG_REAL, g_fg_src, cw, ch, at)) g_fg_real++;
    }
    g_fg_prev_n = n; g_fg_prev_show = show; g_fg_prev_mono = now; g_fg_prev_at = at;
    fg_log(now);
    return 1;
}
