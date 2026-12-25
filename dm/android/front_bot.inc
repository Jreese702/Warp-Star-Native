// ---------- The lower screen (Warp Star Native, 12-12): its own surface and swapchain, showing the HUD image the replay drew with each frame ----------
// The Java side (BottomScreen.java) puts a SurfaceView on the device's other display and hands its Surface here (nativeBottomSurface; null when it goes). Once per
// game frame (frame_draw, before frame generation, which presents the upper screen its own way) the frame's lower screen image (vkb_frame.bot, gfx_vk_bottom.inc) is
// blitted into the lower swapchain and presented there, in a submit of its own; a frame without one shows the background colour. The image is held by the frame's
// lock until its blit has completed.
#include <android/native_window_jni.h>
__attribute__((weak)) int vkb_bot_live, vkb_bot_w = 1240, vkb_bot_h = 1080;   // gfx_vk_bottom.inc's (weak here: a build without Vulkan, gfx_null.c, has none)
// The scene gate (DM_BOT_SCENE=<hex offsets from main, comma separated>:<scene name>): the rules apply only while the game's scene name, read by that path from its
// main module (process_vm_readv on this process: an address freed meanwhile fails instead of faulting), is that one. Kirby Air Riders 1.3.3: 91c0640,20,40:InGameScene
// (a ride: the menus' art shares shaders with the HUD). Unreadable: nothing moves (the HUD stays above)
#include <sys/uio.h>
__attribute__((weak)) _Atomic int vkb_bot_gate = 1;   // gfx_vk_bottom.inc's
__attribute__((weak)) _Atomic int vkb_bot_swap;       // gfx_vk_bottom.inc's: which of a swapping pair (the map, the speedometer) is below
const char *vkb_game_dir(void) { return g_game; }
__attribute__((weak)) int vkb_map_touch(int act, float fx, float fy);   // gfx_vk_items.inc: the lower map's own controls
static jboolean JNICALL n_bottom_touch(JNIEnv *e, jclass c, jint act, jfloat fx, jfloat fy) { (void)e; (void)c; return vkb_map_touch && vkb_map_touch(act, fx, fy) ? JNI_TRUE : JNI_FALSE; }
uint64_t vkb_main_base(void) { for (int i = 0; i < g_nmod; i++) if (!strcmp(g_mod[i].name, "main") && !g_mod[i].nro) return (uint64_t)(uintptr_t)g_mod[i].base; return 0; }   // the game's main module (gfx_vk_items.inc)
static int bot_rd(uint64_t a, void *out, size_t n) { struct iovec l = { out, n }, r = { (void *)(uintptr_t)a, n }; return process_vm_readv(getpid(), &l, 1, &r, 1, 0) == (ssize_t)n; }
#include "front_memfind.inc"   // memfind.txt: where the game keeps a value it shows (mf_poll, from bot_gate)
static void bot_gate(void) {
    static int init, on, no, last = -1; static uint64_t off[8]; static char want[48]; static unsigned tick;
    if (!init) { init = 1; const char *s = getenv("DM_BOT_SCENE"); const char *c = s ? strchr(s, ':') : NULL;
        if (c && c[1]) { const char *q = s; while (q < c && no < 8) { char *e; off[no++] = strtoull(q, &e, 16); q = *e == ',' ? e + 1 : c; } snprintf(want, sizeof want, "%s", c + 1); on = no > 0; }
        if (on) LOG("[bot] the HUD rules apply in scene %s only", want); }
    mf_poll();
    if (!on || tick++ % 6) return;
    uint64_t a = 0; for (int i = 0; i < g_nmod; i++) if (!strcmp(g_mod[i].name, "main") && !g_mod[i].nro) { a = (uint64_t)(uintptr_t)g_mod[i].base; break; }
    int ok = a != 0; char nm[48] = "";
    for (int i = 0; ok && i < no - 1; i++) { uint64_t q = 0; ok = bot_rd(a + off[i], &q, 8) && q; a = q; }
    if (ok) { ok = bot_rd(a + off[no - 1], nm, sizeof nm - 1); nm[sizeof nm - 1] = 0; }
    int g = ok && !strcmp(nm, want);
    atomic_store(&vkb_bot_gate, g);
    if (g != last) { last = g; LOG("[bot] scene %s: the HUD rules %s", ok && nm[0] > ' ' && nm[0] < 127 ? nm : "(not readable)", g ? "on" : "off"); }
}
static pthread_mutex_t g_bmu = PTHREAD_MUTEX_INITIALIZER;   // the lower screen's window and swapchain: Java's thread and frame_draw's
static ANativeWindow *g_bwin_new; static int g_bwin_set;
static ANativeWindow *g_bwin; static VkSurfaceKHR g_bsurf; static VkSwapchainKHR g_bsc; static VkImage g_bimg[8]; static uint32_t g_bn; static VkExtent2D g_bext; static VkFormat g_bfmt;
static VkCommandBuffer g_bcb; static VkFence g_bfence; static VkSemaphore g_bacq, g_bdone; static uint64_t g_bshown, g_bframes;
static void bc_down(void);
static int bc_up(VkFormat fmt);
static void bot_down(void) {   // g_bmu held
    vkb_bot_live = 0;
    if (g_dev && (g_bsc || g_bsurf)) { pthread_mutex_lock(&vkb()->qmu); vkDeviceWaitIdle(g_dev); pthread_mutex_unlock(&vkb()->qmu); }
    if (g_dev) bc_down();
    if (g_bsc) { vkDestroySwapchainKHR(g_dev, g_bsc, NULL); g_bsc = VK_NULL_HANDLE; }
    if (g_bsurf) { vkDestroySurfaceKHR(g_inst, g_bsurf, NULL); g_bsurf = VK_NULL_HANDLE; }
    if (g_bwin) { ANativeWindow_release(g_bwin); g_bwin = NULL; }
    g_bn = 0;
}
static int bot_up(void) {   // g_bmu held, g_bwin set
    if (!g_bcb) {
        VkCommandBufferAllocateInfo ca = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = g_cpool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1};
        VkFenceCreateInfo fc = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO, .flags = VK_FENCE_CREATE_SIGNALED_BIT}; VkSemaphoreCreateInfo sc = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        if (vkAllocateCommandBuffers(g_dev, &ca, &g_bcb) || vkCreateFence(g_dev, &fc, NULL, &g_bfence) || vkCreateSemaphore(g_dev, &sc, NULL, &g_bacq) || vkCreateSemaphore(g_dev, &sc, NULL, &g_bdone)) {
            LOG("[RED] [bot] lower screen: no command buffer or sync objects"); return 0; }
    }
    VkAndroidSurfaceCreateInfoKHR si = {.sType = VK_STRUCTURE_TYPE_ANDROID_SURFACE_CREATE_INFO_KHR, .window = g_bwin};
    if (vkCreateAndroidSurfaceKHR(g_inst, &si, NULL, &g_bsurf)) { LOG("[RED] [bot] lower screen: no Vulkan surface"); return 0; }
    VkBool32 ok = 0; vkGetPhysicalDeviceSurfaceSupportKHR(g_pd, g_qf, g_bsurf, &ok); if (!ok) { LOG("[RED] [bot] lower screen: the queue cannot present to it"); return 0; }
    VkSurfaceCapabilitiesKHR cap; if (vkGetPhysicalDeviceSurfaceCapabilitiesKHR(g_pd, g_bsurf, &cap)) return 0;
    uint32_t nf = 0; vkGetPhysicalDeviceSurfaceFormatsKHR(g_pd, g_bsurf, &nf, NULL); VkSurfaceFormatKHR fm[32]; if (nf > 32) nf = 32; vkGetPhysicalDeviceSurfaceFormatsKHR(g_pd, g_bsurf, &nf, fm);
    if (!nf) return 0;
    VkSurfaceFormatKHR f = fm[0]; for (uint32_t i = 0; i < nf; i++) if (fm[i].format == g_fmt) f = fm[i];   // as the upper screen's, so the same image shows the same
    g_bext = cap.currentExtent.width != 0xFFFFFFFFu ? cap.currentExtent : (VkExtent2D){(uint32_t)ANativeWindow_getWidth(g_bwin), (uint32_t)ANativeWindow_getHeight(g_bwin)};
    VkSwapchainCreateInfoKHR sc = {.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR, .surface = g_bsurf, .minImageCount = cap.minImageCount < 3 && cap.maxImageCount >= 3 ? 3 : cap.minImageCount,
        .imageFormat = f.format, .imageColorSpace = f.colorSpace, .imageExtent = g_bext, .imageArrayLayers = 1, .imageUsage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | (getenv("DM_BOT_SHOT") && (cap.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) ? VK_IMAGE_USAGE_TRANSFER_SRC_BIT : 0),
        .imageSharingMode = VK_SHARING_MODE_EXCLUSIVE, .preTransform = cap.supportedTransforms & VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR ? VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR : cap.currentTransform,
        .compositeAlpha = cap.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR ? VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR : VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR, .presentMode = VK_PRESENT_MODE_FIFO_KHR, .clipped = 1};
    if (vkCreateSwapchainKHR(g_dev, &sc, NULL, &g_bsc)) { LOG("[RED] [bot] lower screen: no swapchain %ux%u", g_bext.width, g_bext.height); g_bsc = VK_NULL_HANDLE; return 0; }
    g_bn = 8; vkGetSwapchainImagesKHR(g_dev, g_bsc, &g_bn, g_bimg);
    vkb_bot_w = (int)g_bext.width; vkb_bot_h = (int)g_bext.height; vkb_bot_live = 1; g_bshown = 0; g_bfmt = f.format;
    if (!bc_up(f.format)) { bc_down(); LOG("[RED] [bot] lower screen: no composite pass (the HUD image blitted, no art)"); }
    LOG("[bot] lower screen: swapchain %ux%u, %u images, format %d", g_bext.width, g_bext.height, g_bn, f.format);
    return 1;
}
static void JNICALL n_bottom_surface(JNIEnv *e, jclass c, jobject s) {
    (void)c; ANativeWindow *w = s ? ANativeWindow_fromSurface(e, s) : NULL;
    pthread_mutex_lock(&g_bmu);
    if (g_bwin_new) ANativeWindow_release(g_bwin_new);
    if (w) { g_bwin_new = w; g_bwin_set = 1; }
    else { g_bwin_new = NULL; g_bwin_set = 0; bot_down(); }   // gone now: Android takes the surface away once this returns
    pthread_mutex_unlock(&g_bmu);
    LOG("[bot] lower screen surface %s", w ? "given" : "gone");
}
// ---- The composite (12-12): the lower screen is drawn, not blitted. Behind the HUD pieces, the background, the first of:
//   the game's own art for the screen (gfx_vk_bottom.inc DM_BOT_ART: a game image copied into BC.art when it changes, or every frame for a render target, covering the
//   screen at its light; after its draw stops kept DM_BOT_ART_HOLD frames, default 0, then faded out over DM_BOT_ART_FADE, default 10: no hard cut),
//   the upper picture blurred and dimmed (DM_BOT_BLUR=<percent of its light>, default 0: off; halved five times to 60x34, stretched back up with a cubic B-spline),
//   a plain colour (an art entry's #rrggbb, else DM_BOT_BG).
// The HUD image over it with ONE, SRC_ALPHA: its colour is premultiplied and its alpha the transmittance, as the game keeps its own HUD (gfx_vk_bottom.inc bot_prepare).
// A fitted art's bands (gfx_vk_bottom.inc DM_BOT_BANDS, 12-13): instead of its blur, the held card's corner colour over the whole screen, the card in the top band and
// the game's caption, white by its coverage, in the bottom one (both copied into images of their own here: BCB), then the art.
// Shaders: shaders/bot_quad.vert, .frag (glslc --target-env=vulkan1.1 -mfmt=num into shaders/bot_quad_*.inc)
static const uint32_t g_bq_vs[] = {
#include "shaders/bot_quad_vert.inc"
};
static const uint32_t g_bq_fs[] = {
#include "shaders/bot_quad_frag.inc"
};
enum { BC_NLV = 9, BC_SHW = 1920, BC_SHH = 1080 };   // the blur's levels (960x540 .. 15x9, then 8x5 and 4x3: art levels 8 and 9, level 7 being "sharp")
static struct { int ok, tried; VkRenderPass rp; VkFramebuffer fb[8]; VkImageView sv[8]; VkPipeline bg, hud, cap; VkPipelineLayout pl; VkDescriptorSetLayout dl; VkDescriptorPool dp;
    VkDescriptorSet ds_blur, ds_art, ds_pic, ds_bot[4]; VkImageView blvl[BC_NLV]; int pic_lv, road_on, pic_enc; float road_w0[4], road_w1[4], road_w2[4]; VkImage bot_for[4]; VkImageView bot_view[4]; VkSampler smp; VkImage bl[BC_NLV]; VkDeviceMemory blm[BC_NLV]; VkImageView blv; uint32_t blw[BC_NLV], blh[BC_NLV]; VkImage sh; VkDeviceMemory shm; VkImageView shv; VkDescriptorSet ds_sh;
    VkShaderModule vs, fs; float dim;
    VkImage art; VkDeviceMemory artm; VkImageView artv; uint32_t aw, ah; uint64_t art_gen, art_n, rgb_n; int art_have, art_init, art_hold, art_fade; float art_light, art_k, art_gain; uint32_t rgb; } BC;
// DM_BOT_BANDS' copies: 0 the held card (halved: drawn about a quarter of its size), 1 the caption's rectangle, 2 the cards' slices (DM_BOT_BANDCARD, the replay's
// snapshot as it is) and one more row, its first texel the held card's fill (raw bytes, as the slices'); RGBA8 viewed as the swapchain's encoding (as BC.art)
typedef struct { VkImage im; VkDeviceMemory m; VkImageView v; VkDescriptorSet ds; uint32_t w, h; uint64_t gen; int have; } bc_bimg;
static bc_bimg BCB[9]; static float bc_qstill;   // BCB[7], BCB[8]: DM_BOT_STILL's
 static int bc_bands_was = -1, bc_card_was = -1; static void bck_free(void);   // BCB[3]: DM_BOT_HUDFADE's held picture; BCB[4], BCB[5]: DM_BOT_HUDKEEP's, taken in turn; BCB[6]: DM_BOT_TRACK's
static void bc_bimg_free(bc_bimg *b) {   // the last submit completed (bot_show's fence) or the device idle
    if (b->v) vkDestroyImageView(g_dev, b->v, NULL); if (b->im) vkDestroyImage(g_dev, b->im, NULL); if (b->m) vkFreeMemory(g_dev, b->m, NULL);
    b->v = VK_NULL_HANDLE; b->im = VK_NULL_HANDLE; b->m = VK_NULL_HANDLE; b->w = b->h = 0; b->gen = 0; b->have = 0;
}
static void bc_down(void) {   // g_bmu held, the device idle (bot_down)
    bc_bimg_free(&BCB[0]); bc_bimg_free(&BCB[1]); bc_bimg_free(&BCB[2]); bc_bimg_free(&BCB[3]); bc_bimg_free(&BCB[4]); bc_bimg_free(&BCB[5]); bc_bimg_free(&BCB[6]); bc_bimg_free(&BCB[7]); bc_bimg_free(&BCB[8]); bck_free();   // (their views take the swapchain's encoding)
    if (BC.cap) vkDestroyPipeline(g_dev, BC.cap, NULL); BC.cap = VK_NULL_HANDLE;
    for (int i = 0; i < 8; i++) { if (BC.fb[i]) vkDestroyFramebuffer(g_dev, BC.fb[i], NULL); if (BC.sv[i]) vkDestroyImageView(g_dev, BC.sv[i], NULL); BC.fb[i] = VK_NULL_HANDLE; BC.sv[i] = VK_NULL_HANDLE; }
    if (BC.bg) vkDestroyPipeline(g_dev, BC.bg, NULL); if (BC.hud) vkDestroyPipeline(g_dev, BC.hud, NULL); if (BC.rp) vkDestroyRenderPass(g_dev, BC.rp, NULL);
    BC.bg = BC.hud = VK_NULL_HANDLE; BC.rp = VK_NULL_HANDLE; BC.ok = 0;   // the layouts, sampler, blur images and sets stay (not tied to the swapchain)
    if (BC.artv) vkDestroyImageView(g_dev, BC.artv, NULL); if (BC.art) vkDestroyImage(g_dev, BC.art, NULL); if (BC.artm) vkFreeMemory(g_dev, BC.artm, NULL);   // the art: the screen's size
    BC.artv = VK_NULL_HANDLE; BC.art = VK_NULL_HANDLE; BC.artm = VK_NULL_HANDLE; BC.art_init = 0; BC.art_have = 0; BC.art_gen = 0;
}
static int bc_once(void) {   // what does not depend on the swapchain: made once
    if (BC.tried) return BC.dl != VK_NULL_HANDLE; BC.tried = 1;
    const char *e = getenv("DM_BOT_BLUR"); BC.dim = (e ? (float)atof(e) : 0.f) / 100.f;
    e = getenv("DM_BOT_ART_HOLD"); BC.art_hold = e ? atoi(e) : 0;
    e = getenv("DM_BOT_ART_FADE"); BC.art_fade = e ? atoi(e) : 10;
    // DM_BOT_ART_GAIN=<percent> (12-13): a fitted art (a menu's preview video) brightened by this much (on its encoded bytes), default 100. The upper screen shows the
    // video on the desk's box, lit and glazed (its highlights ~1.15x the video's own: 183 -> 213, 196 -> 235); the lower screen showed the video's bytes as they are,
    // and the user found it 
    e = getenv("DM_BOT_ART_GAIN"); BC.art_gain = e && atof(e) > 0 ? (float)atof(e) / 100.f : 1.f;
    VkShaderModuleCreateInfo m = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = sizeof g_bq_vs, .pCode = g_bq_vs};
    if (vkCreateShaderModule(g_dev, &m, NULL, &BC.vs)) return 0;
    m.codeSize = sizeof g_bq_fs; m.pCode = g_bq_fs; if (vkCreateShaderModule(g_dev, &m, NULL, &BC.fs)) return 0;
    VkSamplerCreateInfo s = {.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO, .magFilter = VK_FILTER_LINEAR, .minFilter = VK_FILTER_LINEAR, .mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST,
        .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, .maxLod = 0};
    if (vkCreateSampler(g_dev, &s, NULL, &BC.smp)) return 0;
    VkDescriptorSetLayoutBinding b = {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, NULL};
    VkDescriptorSetLayoutCreateInfo dl = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 1, .pBindings = &b};
    if (vkCreateDescriptorSetLayout(g_dev, &dl, NULL, &BC.dl)) return 0;
    VkPushConstantRange pr = {VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, 128};   // (128: the least any device allows)
    VkPipelineLayoutCreateInfo pl = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = &BC.dl, .pushConstantRangeCount = 1, .pPushConstantRanges = &pr};
    if (vkCreatePipelineLayout(g_dev, &pl, NULL, &BC.pl)) { BC.dl = VK_NULL_HANDLE; return 0; }
    VkDescriptorPoolSize ps = {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 17};
    VkDescriptorPoolCreateInfo dp = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 17, .poolSizeCount = 1, .pPoolSizes = &ps};
    if (vkCreateDescriptorPool(g_dev, &dp, NULL, &BC.dp)) { BC.dl = VK_NULL_HANDLE; return 0; }
    VkDescriptorSetLayout ls[17] = {BC.dl, BC.dl, BC.dl, BC.dl, BC.dl, BC.dl, BC.dl, BC.dl, BC.dl, BC.dl, BC.dl, BC.dl, BC.dl, BC.dl, BC.dl, BC.dl, BC.dl}; VkDescriptorSet sets[17];
    VkDescriptorSetAllocateInfo da = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = BC.dp, .descriptorSetCount = 17, .pSetLayouts = ls};
    if (vkAllocateDescriptorSets(g_dev, &da, sets)) { BC.dl = VK_NULL_HANDLE; return 0; }
    BC.ds_blur = sets[0]; BC.ds_art = sets[5]; BC.ds_pic = sets[6]; BCB[0].ds = sets[7]; BCB[1].ds = sets[8]; BCB[2].ds = sets[9]; BCB[3].ds = sets[10]; BC.ds_sh = sets[11]; BCB[4].ds = sets[12]; BCB[5].ds = sets[13]; BCB[6].ds = sets[14]; BCB[7].ds = sets[15]; BCB[8].ds = sets[16]; BC.pic_lv = -1; for (int i = 0; i < 4; i++) BC.ds_bot[i] = sets[1 + i];
    {   // the blur's images (the blur behind everything, DM_BOT_BLUR, and a screen's picture strip, DM_BOT_ART picture)
    // (12-13) two more halvings, 30x17 and 15x8: a picture art at level 6 keeps only the colours (a race's , the user's pick)
    const uint32_t W[BC_NLV] = {960, 480, 240, 120, 60, 30, 15, 8, 4}, H[BC_NLV] = {540, 270, 135, 68, 34, 17, 9, 5, 3};   // halves: a linear blit's 2x2 taps then average every pixel (bigger steps skip them: blocks)
    VkPhysicalDeviceMemoryProperties mp; vkGetPhysicalDeviceMemoryProperties(g_pd, &mp);
    for (int i = 0; i < BC_NLV; i++) {
        BC.blw[i] = W[i]; BC.blh[i] = H[i];
        VkImageCreateInfo ic = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = VK_FORMAT_R8G8B8A8_UNORM, .extent = {W[i], H[i], 1}, .mipLevels = 1,
            .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
            .usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED};
        if (vkCreateImage(g_dev, &ic, NULL, &BC.bl[i])) { BC.dl = VK_NULL_HANDLE; return 0; }
        VkMemoryRequirements mr; vkGetImageMemoryRequirements(g_dev, BC.bl[i], &mr);
        uint32_t t = mem_type(mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0); if (t == ~0u) { BC.dl = VK_NULL_HANDLE; return 0; }
        VkMemoryAllocateInfo ma = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = mr.size, .memoryTypeIndex = t};
        if (vkAllocateMemory(g_dev, &ma, NULL, &BC.blm[i]) || vkBindImageMemory(g_dev, BC.bl[i], BC.blm[i], 0)) { BC.dl = VK_NULL_HANDLE; return 0; }
    }
    VkImageViewCreateInfo vc = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = BC.bl[4], .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = VK_FORMAT_R8G8B8A8_UNORM,
        .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    if (vkCreateImageView(g_dev, &vc, NULL, &BC.blv)) { BC.dl = VK_NULL_HANDLE; return 0; }
    VkDescriptorImageInfo ii = {BC.smp, BC.blv, VK_IMAGE_LAYOUT_GENERAL};
    VkWriteDescriptorSet w = {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = BC.ds_blur, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &ii};
    vkUpdateDescriptorSets(g_dev, 1, &w, 0, NULL);
    for (int i = 0; i < BC_NLV; i++) { vc.image = BC.bl[i]; if (vkCreateImageView(g_dev, &vc, NULL, &BC.blvl[i])) BC.blvl[i] = VK_NULL_HANDLE; }
    {   // (12-14) a picture art at level 7: its rectangle sharp, at the upper picture's own pixels (the user's pick for the main menu's ZL board: a copy below, with touch)
        VkImageCreateInfo ic = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = VK_FORMAT_R8G8B8A8_UNORM, .extent = {BC_SHW, BC_SHH, 1}, .mipLevels = 1,
            .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL, .usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED};
        VkMemoryRequirements mr; uint32_t t; BC.shv = VK_NULL_HANDLE;
        if (!vkCreateImage(g_dev, &ic, NULL, &BC.sh)) { vkGetImageMemoryRequirements(g_dev, BC.sh, &mr); t = mem_type(mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0);
            VkMemoryAllocateInfo ma = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = mr.size, .memoryTypeIndex = t};
            if (t != ~0u && !vkAllocateMemory(g_dev, &ma, NULL, &BC.shm) && !vkBindImageMemory(g_dev, BC.sh, BC.shm, 0)) { vc.image = BC.sh; if (vkCreateImageView(g_dev, &vc, NULL, &BC.shv)) BC.shv = VK_NULL_HANDLE; } }
        if (BC.shv) { VkDescriptorImageInfo si = {BC.smp, BC.shv, VK_IMAGE_LAYOUT_GENERAL}; w.dstSet = BC.ds_sh; w.pImageInfo = &si; vkUpdateDescriptorSets(g_dev, 1, &w, 0, NULL); }
    }
    }
    if (BC.dim > 0) LOG("[bot] lower screen composite: the game's art behind the HUD where given, else the upper picture blurred at %d%% light", (int)(BC.dim * 100.f + .5f));
    else LOG("[bot] lower screen composite: the game's art behind the HUD where given (held %d frames), else a plain colour", BC.art_hold);
    return 1;
}
static int bc_up(VkFormat fmt) {   // g_bmu held, after the swapchain: its pass, framebuffers and the two pipelines; 0: the old blit is used
    if (!bc_once()) return 0;
    VkAttachmentDescription a = {.format = fmt, .samples = VK_SAMPLE_COUNT_1_BIT, .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
        .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE, .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE, .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED, .finalLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR};
    VkAttachmentReference ar = {0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkSubpassDescription sp = {.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS, .colorAttachmentCount = 1, .pColorAttachments = &ar};
    VkSubpassDependency dep = {VK_SUBPASS_EXTERNAL, 0, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, 0};
    VkRenderPassCreateInfo rc = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, .attachmentCount = 1, .pAttachments = &a, .subpassCount = 1, .pSubpasses = &sp, .dependencyCount = 1, .pDependencies = &dep};
    if (vkCreateRenderPass(g_dev, &rc, NULL, &BC.rp)) return 0;
    for (uint32_t i = 0; i < g_bn && i < 8; i++) {
        VkImageViewCreateInfo vc = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = g_bimg[i], .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = fmt, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
        if (vkCreateImageView(g_dev, &vc, NULL, &BC.sv[i])) return 0;
        VkFramebufferCreateInfo fc = {.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, .renderPass = BC.rp, .attachmentCount = 1, .pAttachments = &BC.sv[i], .width = g_bext.width, .height = g_bext.height, .layers = 1};
        if (vkCreateFramebuffer(g_dev, &fc, NULL, &BC.fb[i])) return 0;
    }
    VkPipelineShaderStageCreateInfo st[2] = {{.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = BC.vs, .pName = "main"},
                                             {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = BC.fs, .pName = "main"}};
    VkPipelineVertexInputStateCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    VkPipelineInputAssemblyStateCreateInfo ia = {.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP};
    VkPipelineViewportStateCreateInfo vp = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, .viewportCount = 1, .scissorCount = 1};
    VkPipelineRasterizationStateCreateInfo rs = {.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO, .polygonMode = VK_POLYGON_MODE_FILL, .cullMode = VK_CULL_MODE_NONE, .lineWidth = 1};
    VkPipelineMultisampleStateCreateInfo ms = {.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT};
    VkPipelineColorBlendAttachmentState bo = {.colorWriteMask = 0xf}, bb = {.blendEnable = 1, .srcColorBlendFactor = VK_BLEND_FACTOR_ONE, .dstColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA,
        .colorBlendOp = VK_BLEND_OP_ADD, .srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO, .dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE, .alphaBlendOp = VK_BLEND_OP_ADD, .colorWriteMask = 0xf};   // HUD + background * transmittance
    VkPipelineColorBlendStateCreateInfo cb = {.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, .attachmentCount = 1, .pAttachments = &bo};
    VkDynamicState dy[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo ds = {.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, .dynamicStateCount = 2, .pDynamicStates = dy};
    VkGraphicsPipelineCreateInfo pc = {.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .stageCount = 2, .pStages = st, .pVertexInputState = &vi, .pInputAssemblyState = &ia,
        .pViewportState = &vp, .pRasterizationState = &rs, .pMultisampleState = &ms, .pColorBlendState = &cb, .pDynamicState = &ds, .layout = BC.pl, .renderPass = BC.rp};
    if (vkCreateGraphicsPipelines(g_dev, VK_NULL_HANDLE, 1, &pc, NULL, &BC.bg)) return 0;
    cb.pAttachments = &bb; if (vkCreateGraphicsPipelines(g_dev, VK_NULL_HANDLE, 1, &pc, NULL, &BC.hud)) return 0;
    VkPipelineColorBlendAttachmentState bc = {.blendEnable = 1, .srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA, .dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
        .colorBlendOp = VK_BLEND_OP_ADD, .srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO, .dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE, .alphaBlendOp = VK_BLEND_OP_ADD, .colorWriteMask = 0xf};   // a coverage over the band (DM_BOT_BANDS' caption)
    cb.pAttachments = &bc; if (vkCreateGraphicsPipelines(g_dev, VK_NULL_HANDLE, 1, &pc, NULL, &BC.cap)) BC.cap = VK_NULL_HANDLE;   // none: no bands (the blur)
    BC.ok = 1; return 1;
}
static VkDescriptorSet bc_bot_set(VkImage im) {   // the HUD image's set (one of three images, in turn; a view each, made once). The last frame's submit has completed (bot_show's fence)
    for (int i = 0; i < 4; i++) if (BC.bot_for[i] == im) return BC.ds_bot[i];
    int i = 0; while (i < 4 && BC.bot_for[i]) i++; if (i == 4) { i = 0; }   // a fourth image (the lower screen resized): the first slot reused
    if (BC.bot_view[i]) vkDestroyImageView(g_dev, BC.bot_view[i], NULL);
    VkImageViewCreateInfo vc = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = im, .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = VK_FORMAT_R8G8B8A8_UNORM, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    if (vkCreateImageView(g_dev, &vc, NULL, &BC.bot_view[i])) { BC.bot_view[i] = VK_NULL_HANDLE; BC.bot_for[i] = VK_NULL_HANDLE; return VK_NULL_HANDLE; }
    BC.bot_for[i] = im;
    VkDescriptorImageInfo ii = {BC.smp, BC.bot_view[i], VK_IMAGE_LAYOUT_GENERAL};
    VkWriteDescriptorSet w = {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = BC.ds_bot[i], .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &ii};
    vkUpdateDescriptorSets(g_dev, 1, &w, 0, NULL);
    return BC.ds_bot[i];
}
static float bc_quv[4]; static int bc_quv_on;   // the next quad's texture rectangle (u0, v0, u1, v1), else the whole texture
static float bc_qk0[4], bc_qk1[4], bc_qk2[4]; static int bc_qk_on;
// DM_BOT_BANDCARD_LOOK=RRGGBB,RRGGBB,RRGGBB,RRGGBB (12-13): each card's frame colour as the lit desk shows it, in the cards' order (the user: the colours 
//; one shared lift then left Top Ride off and Road Trip ): the side bars that colour exactly, the
// slices through it per channel (white and black kept; bot_quad.frag). 0 or unset: the card as stored. DM_BOT_BANDCARD_STRETCH=1: the slices full width
// DM_BOT_BANDCARD_GRADE=ar,ag,ab,br,bg,bb: the slices lit as the desk lights the cards, per channel enc(a * byte + b) (the sheet's bytes are linear: the desk samples
// them as sRGB); the Thor's desk, 12-13: 1.643,1.182,1.134,0.051,0.057,0.050 (black text 78,86,93 sRGB, white white, Top Ride's star yellow as on the desk). Unset: as stored
// DM_BOT_BANDNAME_AT=t|b x 4 (12-13, the user: Top Ride's name ): each card's name over the top or the bottom band (the look's sign carries it).
// DM_BOT_BANDCARD_CROP=<px> (12-13, ): that many of each slice's columns left out on both sides (the card's frame)
// DM_BOT_BANDCARD_NONE=RRGGBB,RRGGBB,ms (12-13, the user: Lessons ; its tile swings orange 255,90,68 to pink 255,10,205 and
// back in about 4.2 s on the Thor): the bands of a held card that is no mode's, swinging between the two (unset: the held card's own colour, lit)
static int bc_hv_ok, bc_hv_srgb, bc_qhv_on; static float bc_hv_uv[4], bc_qhv_tint[4], bc_qhv_blur[4];   // DM_BOT_HOVER: the hovered option's name strip (bc_bands) and its quad's tint / blur
static float bc_card_look[4], bc_card_ga[3], bc_card_gb[3], bc_card_crop, bc_qk_ta = -1; static unsigned bc_none[2], bc_none_ms; static int bc_card_stretch, bc_card_env;
static float bc_none_now(void) {   // the colour of the moment, RRGGBB + 1 (0: none)
    if (!bc_none_ms) return 0; struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
    double ph = fmod(((double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1e6) / (double)bc_none_ms, 1.0), k = .5 - .5 * cos(6.283185307 * ph); unsigned c = 0;
    for (int i = 0; i < 3; i++) { int sh = 16 - 8 * i; double a = (double)((bc_none[0] >> sh) & 255), b = (double)((bc_none[1] >> sh) & 255); c |= (unsigned)(a + (b - a) * k + .5) << sh; }
    return (float)c + 1.f; }
static void bc_card_env_read(void) { if (bc_card_env) return; bc_card_env = 1; const char *e = getenv("DM_BOT_BANDCARD_GRADE"); float g[6];
    if (e && sscanf(e, "%f,%f,%f,%f,%f,%f", &g[0], &g[1], &g[2], &g[3], &g[4], &g[5]) == 6 && g[0] > 0 && g[1] > 0 && g[2] > 0 && g[0] <= 4 && g[1] <= 4 && g[2] <= 4)
        for (int i = 0; i < 3; i++) { bc_card_ga[i] = g[i]; bc_card_gb[i] = g[3 + i] < -1 ? -1 : g[3 + i] > 1 ? 1 : g[3 + i]; }
    else if (e && *e) LOG("[RED] [bot] DM_BOT_BANDCARD_GRADE=\"%s\" not understood (6 numbers: a r,g,b then b r,g,b; each a above 0, up to 4)", e);
    LOG("[bot] bands: card slices lit x%.3f,%.3f,%.3f + %.3f,%.3f,%.3f", (double)bc_card_ga[0], (double)bc_card_ga[1], (double)bc_card_ga[2], (double)bc_card_gb[0], (double)bc_card_gb[1], (double)bc_card_gb[2]);
    e = getenv("DM_BOT_BANDCARD_LOOK"); unsigned c[4] = {0};
    if (e && sscanf(e, "%x,%x,%x,%x", &c[0], &c[1], &c[2], &c[3]) == 4) for (int q = 0; q < 4; q++) bc_card_look[q] = c[q] && c[q] <= 0xFFFFFF ? (float)c[q] + 1.f : 0.f;
    else if (e && *e) LOG("[RED] [bot] DM_BOT_BANDCARD_LOOK=\"%s\" not understood (4 colours RRGGBB, comma separated)", e);
    e = getenv("DM_BOT_BANDNAME_AT"); for (int q = 0; e && *e && q < 4; q++) { while (*e == ' ' || *e == ',') e++; if (*e == 'b' || *e == 'B') bc_card_look[q] = bc_card_look[q] > .5f ? -bc_card_look[q] : -.25f; while (*e && *e != ',') e++; }
    e = getenv("DM_BOT_BANDCARD_NONE"); unsigned n0, n1, nms; if (e && sscanf(e, "%x,%x,%u", &n0, &n1, &nms) == 3 && n0 <= 0xFFFFFF && n1 <= 0xFFFFFF && nms >= 100) { bc_none[0] = n0; bc_none[1] = n1; bc_none_ms = nms; }
    else if (e && *e) LOG("[RED] [bot] DM_BOT_BANDCARD_NONE=\"%s\" not understood (RRGGBB,RRGGBB,ms)", e);
    e = getenv("DM_BOT_BANDCARD_CROP"); bc_card_crop = e ? (float)atof(e) : 0.f; if (bc_card_crop < 0 || bc_card_crop > 300) bc_card_crop = 0;
    e = getenv("DM_BOT_BANDCARD_STRETCH"); bc_card_stretch = e && atoi(e) > 0;
    LOG("[bot] bands: card looks %06X %06X %06X %06X, names %c%c%c%c, %s, %.0f columns cropped each side", c[0] & 0xFFFFFF, c[1] & 0xFFFFFF, c[2] & 0xFFFFFF, c[3] & 0xFFFFFF,
        bc_card_look[0] < 0 ? 'b' : 't', bc_card_look[1] < 0 ? 'b' : 't', bc_card_look[2] < 0 ? 'b' : 't', bc_card_look[3] < 0 ? 'b' : 't', bc_card_stretch ? "stretched to the full width" : "their own shape", (double)bc_card_crop); }   // the next quad from the cards' slices (DM_BOT_BANDCARD): the shader's w0 (the fills), w1, w2 (bot_quad.frag)
static float bc_qdst[4], bc_art_aspect = 1; static int bc_qdst_on, bc_fit, bc_art_fit;   // bc_art_fit: BC.art holds a fitted art stretched to the screen (only drawable fitted); bc_art_aspect: its rect's shape as copied   // the next quad's place (clip space), else the whole screen; bc_fit: the art fitted at full light (DM_BOT_ART mirror 2)
// DM_BOT_HUDBLUR=screen:radius,light[|screen:radius,light...]   (12-13, the user: 
//) while that screen is current the lower screen's HUD image is drawn blurred (radius in its pixels) at light percent
const char *vkb_bot_screen(void);   // gfx_vk_bottom.inc
static float bc_hblur, bc_hlight, bc_qol, bc_qolr[4];   // (bc_qol: DM_BOT_OUTLINE's width for the next HUD quad, its rectangle)
// DM_BOT_HUD_IN=screen:hold:fade[|...] (12-14, rider select's first frames: the game's fade-in showed below only inside the moved pieces, as dark
// rectangles, and its backdrop dipped dark then up): when the screen comes after none (5+ frames of it: not a one-frame gap), the whole lower screen stays
// black hold frames, then comes up from black over fade frames, backdrop and pieces together. Returns this frame's weight (1: as it is, 0: black)
static int bot_name_in(const char *l, const char *n) { size_t k = strlen(n); if (!k) return 0;   // n is one of l's names (a|b|c)
    for (const char *q = l; (q = strstr(q, n)); q += k) if ((q == l || q[-1] == '|') && (q[k] == '|' || !q[k])) return 1; return 0; }
static float bc_hud_in(const char *scr) {
    static char nm[4][24]; static int hold[4], fade[4], n = -1; static char last[24]; static int since, none, fromnone;
    if (n < 0) { n = 0; const char *e = getenv("DM_BOT_HUD_IN");
        while (e && *e && n < 4) { char b[24]; int h = 0, fd = 0, k = 0; if (sscanf(e, " %23[^:]:%d:%d%n", b, &h, &fd, &k) == 3 && h >= 0 && fd >= 0) { snprintf(nm[n], 24, "%s", b); hold[n] = h; fade[n] = fd; n++; }
            else { LOG("[RED] [bot] DM_BOT_HUD_IN=\"%s\" not understood (screen:hold:fade|...)", e); break; }
            e = strchr(e, '|'); if (e) e++; }
        if (n) LOG("[bot] HUD fade-in: %d screen(s)", n); }
    if (!scr) scr = "";
    if (strcmp(scr, last)) { fromnone = !*scr ? 0 : !last[0] && none >= 5; if (!*scr) none = 0; snprintf(last, sizeof last, "%s", scr); since = 0; }
    else since++;
    if (!*scr) { none++; return 1.f; }
    if (!fromnone) return 1.f;
    for (int i = 0; i < n; i++) if (!strcmp(nm[i], scr)) {
        if (since < hold[i]) return 0.f;
        if (since < hold[i] + fade[i]) return (float)(since - hold[i] + 1) / (float)(fade[i] + 1);
        return 1.f; }
    return 1.f;
}
static float bc_hin = 1.f;
// DM_BOT_PIECES_IN=screen:hold:fade[|...] (12-14, Road Trip's victory: its pieces were moved below while still flying in, half drawn): when that screen comes (from
// any other), only the moved pieces wait hold lower frames, then come at once (fade: kept for the format, unused); the background (the colour wash) stays as it is, never black
static float bc_pieces_in(const char *scr) {
    static char nm[6][24]; static int hold[6], fade[6], n = -1; static char last[24]; static int since;
    if (n < 0) { n = 0; const char *e = getenv("DM_BOT_PIECES_IN");
        while (e && *e && n < 6) { char b[24]; int h = 0, fd = 0; if (sscanf(e, " %23[^:]:%d:%d", b, &h, &fd) == 3 && h >= 0 && fd >= 0) { snprintf(nm[n], 24, "%s", b); hold[n] = h; fade[n] = fd; n++; }
            else { LOG("[RED] [bot] DM_BOT_PIECES_IN=\"%s\" not understood (screen:hold:fade|...)", e); break; }
            e = strchr(e, '|'); if (e) e++; }
        if (n) LOG("[bot] pieces fade-in: %d screen(s)", n); }
    if (!scr) scr = "";
    if (strcmp(scr, last)) { snprintf(last, sizeof last, "%s", scr); since = 0; } else since++;
    for (int i = 0; i < n; i++) if (!strcmp(nm[i], scr)) {
        if (since < hold[i]) return 0.f;
        if (since < hold[i] + fade[i]) return (float)(since - hold[i] + 1) / (float)(fade[i] + 1);
        return 1.f; }
    return 1.f;
}
// DM_BOT_HUDKEEP_GAP=a|b|...:x|y|... (12-14, the user on TIME UP: the stats panel flashed below as the race ended, the game looking like the road a moment): after any
// of a|b (the challenges) the held picture is not drawn until one of x|y (the loading, a failure) comes
static int pk_gap(const char *scr) {
    static char from[160], to[160]; static int init, gap;
    if (!init) { init = 1; const char *e = getenv("DM_BOT_HUDKEEP_GAP"); if (e && sscanf(e, " %159[^:]:%159s", from, to) == 2) LOG("[bot] HUD keep gap: after %s until %s", from, to); else from[0] = 0; }
    if (!from[0] || !scr || !*scr) return gap;
    size_t n = strlen(scr); const char *q;
    for (q = from; (q = strstr(q, scr)); q += n) if ((q == from || q[-1] == '|') && (q[n] == '|' || !q[n])) { gap = 1; break; }
    for (q = to; (q = strstr(q, scr)); q += n) if ((q == to || q[-1] == '|') && (q[n] == '|' || !q[n])) { gap = 0; break; }
    return gap;
}
static void bc_hudblur_for(const char *scr) {
    static char nm[4][24]; static float rad[4], li[4]; static int n = -1;
    if (n < 0) { n = 0; const char *e = getenv("DM_BOT_HUDBLUR");
        while (e && *e && n < 4) { char b[24]; float r, l = 100; int k = 0; if (sscanf(e, " %23[^:]:%f,%f%n", b, &r, &l, &k) >= 2 && r > 0) { snprintf(nm[n], 24, "%s", b); rad[n] = r; li[n] = l / 100.f; n++; }
            else { LOG("[RED] [bot] DM_BOT_HUDBLUR=\"%s\" not understood (screen:radius,light|...)", e); break; }
            e = strchr(e, '|'); if (e) e++; }
        if (n) LOG("[bot] HUD blur: %d screen(s)", n); }
    bc_hblur = 0; for (int i = 0; i < n; i++) if (!strcmp(nm[i], scr)) { bc_hblur = rad[i]; bc_hlight = li[i]; break; }
}
static void bc_quad(VkPipeline p, VkDescriptorSet s, int flip) {
    struct { float dst[4], uv[4], tint[4], blur[4], w0[4], w1[4], w2[4], w3[4]; } pc = {{-1, -1, 1, 1}, {0, (float)flip, 1, (float)!flip}, {1, 1, 1, 1}, {0, 0, 0, 0}};
    if (bc_qdst_on) { memcpy(pc.dst, bc_qdst, sizeof pc.dst); bc_qdst_on = 0; }
    if (bc_quv_on) { memcpy(pc.uv, bc_quv, sizeof pc.uv); bc_quv_on = 0; }
    if (p == BC.cap) { if (bc_qstill > 0) { pc.w0[1] = bc_qstill; bc_qstill = 0; } else pc.w0[3] = 1; }   // the caption: white by its coverage (1 - its alpha)
    if (bc_qk_on) { memcpy(pc.w0, bc_qk0, sizeof pc.w0); memcpy(pc.w1, bc_qk1, sizeof pc.w1); memcpy(pc.w2, bc_qk2, sizeof pc.w2); bc_qk_on = 0;
        memcpy(pc.w3, bc_card_look, sizeof pc.w3); memcpy(pc.tint, bc_card_ga, sizeof bc_card_ga); memcpy(pc.blur, bc_card_gb, sizeof bc_card_gb); pc.blur[3] = 0;
        pc.tint[3] = bc_qk_ta >= 0 ? bc_qk_ta : bc_none_now(); bc_qk_ta = -1; }
    if (bc_qhv_on) { memcpy(pc.tint, bc_qhv_tint, sizeof pc.tint); memcpy(pc.blur, bc_qhv_blur, sizeof pc.blur); bc_qhv_on = 0; }   // DM_BOT_HOVER (modes 6..9)   // (tint.a: a name quad's dots strip; else DM_BOT_BANDCARD_NONE's colour)   // DM_BOT_BANDCARD_LOOK, _GRADE (bot_quad.frag's card branch)
    if (p == BC.bg && s == BC.ds_pic && BC.road_on) { pc.blur[3] = 1; memcpy(pc.w0, BC.road_w0, sizeof pc.w0); memcpy(pc.w1, BC.road_w1, sizeof pc.w1); memcpy(pc.w2, BC.road_w2, sizeof pc.w2); }
    if (p == BC.bg && s == BC.ds_blur) { pc.tint[0] = pc.tint[1] = pc.tint[2] = BC.dim; pc.blur[0] = (float)BC.blw[4]; pc.blur[1] = (float)BC.blh[4]; pc.blur[2] = 1; }
    if (p == BC.bg && s == BC.ds_pic && BC.pic_enc) pc.w0[2] = 1;
    if (p == BC.bg && s == BC.ds_pic) { pc.tint[0] = pc.tint[1] = pc.tint[2] = BC.art_light; pc.blur[0] = (float)BC.blw[BC.pic_lv]; pc.blur[1] = (float)BC.blh[BC.pic_lv]; pc.blur[2] = 1; }
    if (p == BC.hud && bc_qol > 0 && bc_hblur <= 0) { pc.w0[0] = bc_qol; memcpy(pc.w3, bc_qolr, sizeof pc.w3); } if (p == BC.hud) bc_qol = 0;   // DM_BOT_OUTLINE
    if (p == BC.hud && bc_hblur > 0) { pc.blur[2] = -bc_hblur; pc.tint[0] = pc.tint[1] = pc.tint[2] = bc_hlight; bc_hblur = 0; }   // DM_BOT_HUDBLUR
    if (p == BC.bg && s == BC.ds_art) { pc.tint[0] = pc.tint[1] = pc.tint[2] = (bc_fit ? BC.art_gain : BC.art_light) * BC.art_k;
        static float sat = -1; if (sat < 0) { const char *e = getenv("DM_BOT_ART_SAT"); sat = e ? (float)atof(e) / 100.f : 0.f; } if (!bc_fit) pc.w1[3] = sat; }   // DM_BOT_ART_SAT=percent: the copied backdrop's saturation (100 as it is; 0/unset: off)   // a plain sample (blur.z 0)
    if (bc_hin < 1.f) { for (int q = 0; q < (p == BC.hud ? 4 : 3); q++) pc.tint[q] *= bc_hin; }   // DM_BOT_HUD_IN: the whole lower screen up from black (the HUD premultiplied: all four)
    vkCmdBindPipeline(g_bcb, VK_PIPELINE_BIND_POINT_GRAPHICS, p);
    vkCmdBindDescriptorSets(g_bcb, VK_PIPELINE_BIND_POINT_GRAPHICS, BC.pl, 0, 1, &s, 0, NULL);
    vkCmdPushConstants(g_bcb, BC.pl, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof pc, &pc);
    vkCmdDraw(g_bcb, 4, 1, 0, 0);
}
static int bc_is_srgb(VkFormat f) {   // an sRGB format (its texels stored encoded)
    if (f == VK_FORMAT_R8G8B8A8_SRGB || f == VK_FORMAT_B8G8R8A8_SRGB || f == VK_FORMAT_A8B8G8R8_SRGB_PACK32) return 1;
    if (f >= VK_FORMAT_BC1_RGB_UNORM_BLOCK && f <= VK_FORMAT_BC7_SRGB_BLOCK) return f == VK_FORMAT_BC1_RGB_SRGB_BLOCK || f == VK_FORMAT_BC1_RGBA_SRGB_BLOCK || f == VK_FORMAT_BC2_SRGB_BLOCK || f == VK_FORMAT_BC3_SRGB_BLOCK || f == VK_FORMAT_BC7_SRGB_BLOCK;
    if (f >= VK_FORMAT_ETC2_R8G8B8_UNORM_BLOCK && f <= VK_FORMAT_ETC2_R8G8B8A8_SRGB_BLOCK) return (f - VK_FORMAT_ETC2_R8G8B8_UNORM_BLOCK) & 1;
    if (f >= VK_FORMAT_ASTC_4x4_UNORM_BLOCK && f <= VK_FORMAT_ASTC_12x12_SRGB_BLOCK) return (f - VK_FORMAT_ASTC_4x4_UNORM_BLOCK) & 1;
    return 0;
}
// the art image (the lower screen's size; sRGB when the game's image is: its bytes kept as they are), viewed as the swapchain's encoding, so the screen shows the
// game image's bytes as the upper screen shows the game's. g_bmu held; the last submit completed (bot_show's fence)
static int bc_art_image(int srgb) {
    VkFormat f = srgb ? VK_FORMAT_R8G8B8A8_SRGB : VK_FORMAT_R8G8B8A8_UNORM;
    if (BC.art && BC.aw == g_bext.width && BC.ah == g_bext.height && BC.art_init == 1 + srgb) return 1;
    if (BC.artv) vkDestroyImageView(g_dev, BC.artv, NULL); if (BC.art) vkDestroyImage(g_dev, BC.art, NULL); if (BC.artm) vkFreeMemory(g_dev, BC.artm, NULL);
    BC.artv = VK_NULL_HANDLE; BC.art = VK_NULL_HANDLE; BC.artm = VK_NULL_HANDLE; BC.art_init = 0; BC.art_gen = 0; BC.art_have = 0;   // nothing shown from the old one
    VkImageCreateInfo ic = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .flags = VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT, .imageType = VK_IMAGE_TYPE_2D, .format = f, .extent = {g_bext.width, g_bext.height, 1},
        .mipLevels = 1, .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL, .usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED};
    if (vkCreateImage(g_dev, &ic, NULL, &BC.art)) { BC.art = VK_NULL_HANDLE; return 0; }
    VkMemoryRequirements mr; vkGetImageMemoryRequirements(g_dev, BC.art, &mr);
    uint32_t t = mem_type(mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0);
    VkMemoryAllocateInfo ma = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = mr.size, .memoryTypeIndex = t};
    if (t == ~0u || vkAllocateMemory(g_dev, &ma, NULL, &BC.artm) || vkBindImageMemory(g_dev, BC.art, BC.artm, 0)) { vkDestroyImage(g_dev, BC.art, NULL); BC.art = VK_NULL_HANDLE; BC.artm = VK_NULL_HANDLE; return 0; }
    VkImageViewCreateInfo vc = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = BC.art, .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = bc_is_srgb(g_bfmt) ? VK_FORMAT_R8G8B8A8_SRGB : VK_FORMAT_R8G8B8A8_UNORM,
        .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    if (vkCreateImageView(g_dev, &vc, NULL, &BC.artv)) { BC.artv = VK_NULL_HANDLE; vkDestroyImage(g_dev, BC.art, NULL); vkFreeMemory(g_dev, BC.artm, NULL); BC.art = VK_NULL_HANDLE; BC.artm = VK_NULL_HANDLE; return 0; }
    VkDescriptorImageInfo ii = {BC.smp, BC.artv, VK_IMAGE_LAYOUT_GENERAL};
    VkWriteDescriptorSet w = {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = BC.ds_art, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &ii};
    vkUpdateDescriptorSets(g_dev, 1, &w, 0, NULL);
    VkImageMemoryBarrier ib = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT, .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_GENERAL,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = BC.art, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    vkCmdPipelineBarrier(g_bcb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1, &ib);
    BC.aw = g_bext.width; BC.ah = g_bext.height; BC.art_init = 1 + srgb;
    LOG("[bot] art image %ux%u %s", BC.aw, BC.ah, srgb ? "sRGB" : "UNORM");
    return 1;
}
// the frame's art (gfx_vk_bottom.inc DM_BOT_ART) into BC.art, covering it (the middle of the game's image kept), when it changed or is a target drawn every frame.
// 1: copied in this command buffer, 0: the same as shown, -1: it can't be shown (its last art is let go). The game's texture is destroyed only after the GPU is
// past this submit (the replay's dead list waits for the queue's later work), so nothing waits here
static int bc_art_copy(const vkb_frame *fr) {
    if (!fr->art || !fr->aw || !fr->ah) return -1;
    int rx = fr->arect[0] < 0 ? 0 : fr->arect[0], ry = fr->arect[1] < 0 ? 0 : fr->arect[1];   // the rect inside the image
    int rw0 = fr->arect[0] + fr->arect[2] > (int)fr->aw ? (int)fr->aw - rx : fr->arect[0] + fr->arect[2] - rx, rh0 = fr->arect[1] + fr->arect[3] > (int)fr->ah ? (int)fr->ah - ry : fr->arect[1] + fr->arect[3] - ry;
    if (rw0 <= 0 || rh0 <= 0) return -1;
    if ((fr->afmt >= VK_FORMAT_D16_UNORM && fr->afmt <= VK_FORMAT_D32_SFLOAT_S8_UINT) || fr->afmt == VK_FORMAT_UNDEFINED) return -1;   // depth / stencil: not a colour blit
    int srgb = bc_is_srgb(fr->afmt) || fr->afmt == VK_FORMAT_B10G11R11_UFLOAT_PACK32;   // (a linear float target, DM_BOT_SNAP: the blit into the sRGB image encodes it)
    if (BC.art_have && BC.art_gen == fr->agen && !fr->alive && BC.art_init == 1 + srgb) return 0;   // the same image as shown
    VkFormatProperties fp; vkGetPhysicalDeviceFormatProperties(g_pd, fr->afmt, &fp);
    if (!(fp.optimalTilingFeatures & VK_FORMAT_FEATURE_BLIT_SRC_BIT) || !(fp.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT)) {   // (integer formats filter nothing)
        static VkFormat said; if (said != fr->afmt) { said = fr->afmt; LOG("[RED] [bot] art: format %d can't be a filtered blit source here: not shown", fr->afmt); } return -1; }
    if (!bc_art_image(srgb)) return -1;
    float rw = (float)rw0, rh = (float)rh0, dw = (float)BC.aw, dh = (float)BC.ah;
    float k = dw / rw > dh / rh ? dw / rw : dh / rh, cw = dw / k, ch = dh / k;   // cover: the part of the rect with the screen's shape
    if (fr->apic == 4) { cw = rw; ch = rh; }   // fitted (mirror 2): the whole rect, stretched into the art image; bc_draw puts it back in its own shape
    float x0 = (float)rx + (rw - cw) / 2, y0 = (float)ry + (rh - ch) / 2;   // rows from the top as shown
    int sx0 = (int)(x0 + .5f), sx1 = (int)(x0 + cw + .5f), sy0 = (int)(y0 + .5f), sy1 = (int)(y0 + ch + .5f);
    if (fr->aflip) { sy0 = (int)fr->ah - sy0; sy1 = (int)fr->ah - sy1; }   // stored bottom up: the rows counted from the end (the blit flips it)
    VkMemoryBarrier mb = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT, .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT};
    vkCmdPipelineBarrier(g_bcb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &mb, 0, NULL, 0, NULL);   // the replay's writes (a target), the last composite's reads of BC.art
    VkImageBlit bl = {.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .srcOffsets = {{sx0, sy0, 0}, {sx1, sy1, 1}},
                      .dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .dstOffsets = {{0, 0, 0}, {(int32_t)BC.aw, (int32_t)BC.ah, 1}}};
    vkCmdBlitImage(g_bcb, fr->art, VK_IMAGE_LAYOUT_GENERAL, BC.art, VK_IMAGE_LAYOUT_GENERAL, 1, &bl, VK_FILTER_LINEAR);
    mb.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; mb.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    vkCmdPipelineBarrier(g_bcb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 1, &mb, 0, NULL, 0, NULL);
    if (BC.art_gen != fr->agen) LOG("[bot] art: %ux%u vk%d (%d,%d %dx%d) at %d%% light%s", fr->aw, fr->ah, fr->afmt, fr->arect[0], fr->arect[1], fr->arect[2], fr->arect[3], (int)(fr->alight + .5f), fr->alive ? ", copied every frame" : "");
    BC.art_gen = fr->agen; BC.art_have = 1; BC.art_light = fr->alight / 100.f;
    bc_art_fit = fr->apic == 4; bc_art_aspect = rw / rh;   // (the rect as clamped to the image)
    return 1;
}
// DM_BOT_BANDS: b's image w x h (made again when the size changes). g_bmu held; the last submit completed (bot_show's fence)
static int bc_bimg_get(bc_bimg *b, uint32_t w, uint32_t h) {
    if (b->im && b->w == w && b->h == h) return 1;
    bc_bimg_free(b); if (!b->ds || !w || !h) return 0;
    VkImageCreateInfo ic = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .flags = VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT, .imageType = VK_IMAGE_TYPE_2D, .format = VK_FORMAT_R8G8B8A8_UNORM, .extent = {w, h, 1},
        .mipLevels = 1, .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL, .usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED};
    if (vkCreateImage(g_dev, &ic, NULL, &b->im)) { b->im = VK_NULL_HANDLE; return 0; }
    VkMemoryRequirements mr; vkGetImageMemoryRequirements(g_dev, b->im, &mr);
    uint32_t t = mem_type(mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0);
    VkMemoryAllocateInfo ma = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = mr.size, .memoryTypeIndex = t};
    if (t == ~0u || vkAllocateMemory(g_dev, &ma, NULL, &b->m)) { b->m = VK_NULL_HANDLE; bc_bimg_free(b); return 0; }
    if (vkBindImageMemory(g_dev, b->im, b->m, 0)) { bc_bimg_free(b); return 0; }
    VkImageViewCreateInfo vc = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = b->im, .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = bc_is_srgb(g_bfmt) ? VK_FORMAT_R8G8B8A8_SRGB : VK_FORMAT_R8G8B8A8_UNORM,
        .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    if (vkCreateImageView(g_dev, &vc, NULL, &b->v)) { b->v = VK_NULL_HANDLE; bc_bimg_free(b); return 0; }
    VkDescriptorImageInfo ii = {BC.smp, b->v, VK_IMAGE_LAYOUT_GENERAL};
    VkWriteDescriptorSet wr = {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = b->ds, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &ii};
    vkUpdateDescriptorSets(g_dev, 1, &wr, 0, NULL);
    VkImageMemoryBarrier ib = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT, .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_GENERAL,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = b->im, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    vkCmdPipelineBarrier(g_bcb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1, &ib);
    b->w = w; b->h = h;
    LOG("[bot] bands: image %d %ux%u", (int)(b - BCB), w, h);
    return 1;
}
// DM_BOT_BANDS: the rectangle r (x,y,w,h, stored rows) of the game's image src (w x h) into b, sized dw x dh (smaller: a linear blit, else nearest), turned upright when
// stored bottom up. 1: copied (in g_bcb, before the pass), 0: not
static int bc_band_copy(bc_bimg *b, VkImage src, VkFormat f, uint32_t sw, uint32_t sh, const int r[4], int flip, int half) {
    int rx = r[0] < 0 ? 0 : r[0], ry = r[1] < 0 ? 0 : r[1], rw = r[0] + r[2] > (int)sw ? (int)sw - rx : r[0] + r[2] - rx, rh = r[1] + r[3] > (int)sh ? (int)sh - ry : r[1] + r[3] - ry;
    if (!src || rw <= 0 || rh <= 0 || f == VK_FORMAT_UNDEFINED || (f >= VK_FORMAT_D16_UNORM && f <= VK_FORMAT_D32_SFLOAT_S8_UINT)) return 0;
    VkFormatProperties fp; vkGetPhysicalDeviceFormatProperties(g_pd, f, &fp);
    if (!(fp.optimalTilingFeatures & VK_FORMAT_FEATURE_BLIT_SRC_BIT)) return 0;
    int lin = half && (fp.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT); uint32_t dw = lin ? (uint32_t)(rw + 1) / 2 : (uint32_t)rw, dh = lin ? (uint32_t)(rh + 1) / 2 : (uint32_t)rh;
    if (!bc_bimg_get(b, dw, dh)) return 0;
    int sy0 = flip ? ry + rh : ry, sy1 = flip ? ry : ry + rh;   // stored bottom up: its last row first (the blit turns it over)
    VkImageBlit bl = {.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .srcOffsets = {{rx, sy0, 0}, {rx + rw, sy1, 1}},
                      .dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .dstOffsets = {{0, 0, 0}, {(int32_t)dw, (int32_t)dh, 1}}};
    vkCmdBlitImage(g_bcb, src, VK_IMAGE_LAYOUT_GENERAL, b->im, VK_IMAGE_LAYOUT_GENERAL, 1, &bl, lin ? VK_FILTER_LINEAR : VK_FILTER_NEAREST);
    return 1;
}
static int bc_rgba8(VkFormat f) { return f == VK_FORMAT_R8G8B8A8_UNORM || f == VK_FORMAT_R8G8B8A8_SRGB || f == VK_FORMAT_A8B8G8R8_UNORM_PACK32 || f == VK_FORMAT_A8B8G8R8_SRGB_PACK32; }
// DM_BOT_BANDCARD: the cards' slices copied as they are into BCB[2], and the held card's fill (its texel at 0.02,0.02 as shown) into the extra row's first texel,
// both raw (8 bits RGBA, so the shader compares like with like), when either changed. In g_bcb between bc_bands' barriers; 1: BCB[2] holds them
static int bc_card_ok;
// the held fill and the 4 frames as bytes, read back for the log only (the pick stays on the GPU): copied when the held card changed, read after the next fence,
// logged when the fill differs from the last logged (the first 16 times)
static struct { VkBuffer b; VkDeviceMemory m; uint8_t *p; int pend, n; uint32_t last, fill[4]; uint64_t cgen; } BCK;
static void bck_free(void) { if (BCK.m) { if (BCK.p) vkUnmapMemory(g_dev, BCK.m); vkFreeMemory(g_dev, BCK.m, NULL); } if (BCK.b) vkDestroyBuffer(g_dev, BCK.b, NULL);
    BCK.b = VK_NULL_HANDLE; BCK.m = VK_NULL_HANDLE; BCK.p = NULL; BCK.pend = 0; }
static float bck_lin(int c) { float x = (float)c / 255.f; return x <= .04045f ? x / 12.92f : powf((x + .055f) / 1.055f, 2.4f); }
static void bck_read(void) {   // g_bmu held, the last submit completed (bot_show's fence)
    if (!BCK.pend || !BCK.p) return; BCK.pend = 0;
    const uint8_t *t = BCK.p; uint32_t key = (uint32_t)t[0] << 16 | (uint32_t)t[1] << 8 | t[2]; if (BCK.n && key == BCK.last) return;
    float h[5][3]; for (int i = 0; i < 5; i++) { const uint8_t *c = t + 4 * i; int r = c[0], g = c[1], b = c[2];
        if (i && BCK.fill[i - 1]) { r = BCK.fill[i - 1] >> 16 & 255; g = BCK.fill[i - 1] >> 8 & 255; b = BCK.fill[i - 1] & 255; }
        float v[3] = {bck_lin(r), bck_lin(g), bck_lin(b)}, m = fmaxf(fmaxf(fmaxf(v[0], v[1]), v[2]), 1e-4f); for (int k = 0; k < 3; k++) h[i][k] = v[k] / m; }
    int best = 0; float e[4]; for (int q = 0; q < 4; q++) { e[q] = 0; for (int k = 0; k < 3; k++) e[q] += (h[q + 1][k] - h[0][k]) * (h[q + 1][k] - h[0][k]); if (e[q] < e[best]) best = q; }
    LOG("[bot] bands: held fill %d,%d,%d; frames %d,%d,%d / %d,%d,%d / %d,%d,%d / %d,%d,%d%s; hue distances %.3f %.3f %.3f %.3f: card %d", t[0], t[1], t[2], t[4], t[5], t[6], t[8], t[9], t[10],
        t[12], t[13], t[14], t[16], t[17], t[18], BCK.fill[0] | BCK.fill[1] | BCK.fill[2] | BCK.fill[3] ? " (fills given override)" : "", (double)e[0], (double)e[1], (double)e[2], (double)e[3], best);
    BCK.last = key; BCK.n++;
}
static void bck_copy(const vkb_bands *d) {   // in g_bcb after BCB[2]'s copies
    if (BCK.n >= 16 || BCK.cgen == d->cgen) return;
    if (!BCK.b) { VkBufferCreateInfo bi = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = 64, .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT, .sharingMode = VK_SHARING_MODE_EXCLUSIVE};
        if (vkCreateBuffer(g_dev, &bi, NULL, &BCK.b)) { BCK.b = VK_NULL_HANDLE; BCK.n = 16; return; }
        VkMemoryRequirements mr; vkGetBufferMemoryRequirements(g_dev, BCK.b, &mr);
        uint32_t t = mem_type(mr.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, 0);
        VkMemoryAllocateInfo ma = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = mr.size, .memoryTypeIndex = t}; void *p = NULL;
        if (t == ~0u || vkAllocateMemory(g_dev, &ma, NULL, &BCK.m)) BCK.m = VK_NULL_HANDLE;
        if (!BCK.m || vkBindBufferMemory(g_dev, BCK.b, BCK.m, 0) || vkMapMemory(g_dev, BCK.m, 0, VK_WHOLE_SIZE, 0, &p)) { bck_free(); BCK.n = 16; return; }
        BCK.p = (uint8_t *)p; }
    VkMemoryBarrier mb = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT, .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT};
    vkCmdPipelineBarrier(g_bcb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &mb, 0, NULL, 0, NULL);
    VkBufferImageCopy r[5]; memset(r, 0, sizeof r);
    for (int i = 0; i < 5; i++) { r[i].bufferOffset = 4u * (uint32_t)i; r[i].imageSubresource = (VkImageSubresourceLayers){VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}; r[i].imageExtent = (VkExtent3D){1, 1, 1};
        r[i].imageOffset = i ? (VkOffset3D){(int32_t)d->fx, (int32_t)((uint32_t)(i - 1) * (d->kt + d->kb) + d->kt / 2), 0} : (VkOffset3D){0, (int32_t)d->ah, 0}; }
    vkCmdCopyImageToBuffer(g_bcb, BCB[2].im, VK_IMAGE_LAYOUT_GENERAL, BCK.b, 5, r);
    mb.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; mb.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
    vkCmdPipelineBarrier(g_bcb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &mb, 0, NULL, 0, NULL);
    memcpy(BCK.fill, d->kfill, sizeof BCK.fill); BCK.cgen = d->cgen; BCK.pend = 1;
}
static int bc_card_copy(const vkb_bands *d) {
    bck_read();
    if (!d->atl || !BCB[2].ds || !bc_rgba8(d->afmt) || !bc_rgba8(d->cfmt) || !d->aw || !d->ah || !d->cw || !d->ch || !d->kt || !d->kb || d->ah != 4 * (d->kt + d->kb) || d->atlh < d->ah + 4 * d->nh) return 0;   // (atlh: the snapshot's own rows)
    uint64_t g = d->agen * 0x9E3779B97F4A7C15ull ^ d->cgen;
    uint32_t lhh = d->lth ? d->lth + d->lih : 0, hh = d->ah + 1 + 4 * d->nh + lhh + d->hvh;   // (DM_BOT_HOVER: its strip last)   // (DM_BOT_BANDNAME: the 4 name cells under the fill's row; DM_BOT_BANDLESSON: Lessons' lettering and icon)
    if (lhh && d->atlh < d->lrow + lhh) return 0;
    if (BCB[2].have && BCB[2].gen == g && BCB[2].w == d->aw && BCB[2].h == hh) return 1;
    BCB[2].have = 0; if (!bc_bimg_get(&BCB[2], d->aw, hh)) return 0;
    uint32_t kx = (uint32_t)(.02f * (float)d->cw), ky = (uint32_t)(.02f * (float)d->ch); if (d->flip) ky = d->ch - 1 - ky;   // (stored bottom up: counted from its last row)
    VkImageCopy r[2]; memset(r, 0, sizeof r);
    r[0].srcSubresource = r[0].dstSubresource = (VkImageSubresourceLayers){VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}; r[1] = r[0];
    r[0].extent = (VkExtent3D){d->aw, d->ah, 1};
    r[1].srcOffset = (VkOffset3D){(int32_t)kx, (int32_t)ky, 0}; r[1].dstOffset = (VkOffset3D){0, (int32_t)d->ah, 0}; r[1].extent = (VkExtent3D){1, 1, 1};
    vkCmdCopyImage(g_bcb, d->atl, VK_IMAGE_LAYOUT_GENERAL, BCB[2].im, VK_IMAGE_LAYOUT_GENERAL, 1, &r[0]);
    vkCmdCopyImage(g_bcb, d->card, VK_IMAGE_LAYOUT_GENERAL, BCB[2].im, VK_IMAGE_LAYOUT_GENERAL, 1, &r[1]);
    if (d->nh) { r[0].srcOffset = (VkOffset3D){0, (int32_t)d->ah, 0}; r[0].dstOffset = (VkOffset3D){0, (int32_t)d->ah + 1, 0}; r[0].extent = (VkExtent3D){d->aw, 4 * d->nh, 1};
        vkCmdCopyImage(g_bcb, d->atl, VK_IMAGE_LAYOUT_GENERAL, BCB[2].im, VK_IMAGE_LAYOUT_GENERAL, 1, &r[0]); }   // DM_BOT_BANDNAME: the names' cells
    if (lhh) { r[0].srcOffset = (VkOffset3D){0, (int32_t)d->lrow, 0}; r[0].dstOffset = (VkOffset3D){0, (int32_t)(d->ah + 1 + 4 * d->nh), 0}; r[0].extent = (VkExtent3D){d->aw, lhh, 1};
        vkCmdCopyImage(g_bcb, d->atl, VK_IMAGE_LAYOUT_GENERAL, BCB[2].im, VK_IMAGE_LAYOUT_GENERAL, 1, &r[0]); }   // DM_BOT_BANDLESSON
    bck_copy(d);   // (the log's read back of the fill and the frames)
    BCB[2].have = 1; BCB[2].gen = g; return 1;
}
// DM_BOT_BANDS: this frame's card and caption copied when either changed (both the replay's own snapshots: the caption's taken at the present, gfx_vk_bottom.inc
// bot_band_snap, never the game's live overlay, which the next frame's chunks may already be redrawing); 1: the bands can be drawn
static int bc_bands(const vkb_frame *fr) {
    const vkb_bands *d = &fr->bands; if (!d->card || !d->cap || !BC.cap || !BCB[0].ds || !BCB[1].ds) return 0;
    VkMemoryBarrier mb = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT, .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT};
    vkCmdPipelineBarrier(g_bcb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &mb, 0, NULL, 0, NULL);   // the replay's writes; the last composite's reads of BCB
    int ok = 1;
    if (!BCB[0].have || BCB[0].gen != d->cgen) { int all[4] = {0, 0, (int)d->cw, (int)d->ch};
        BCB[0].have = bc_band_copy(&BCB[0], d->card, d->cfmt, d->cw, d->ch, all, d->flip, 1); BCB[0].gen = BCB[0].have ? d->cgen : 0; ok = BCB[0].have; }
    if (ok && (!BCB[1].have || BCB[1].gen != d->pgen)) { BCB[1].have = bc_band_copy(&BCB[1], d->cap, d->pfmt, d->pw, d->ph, d->prect, d->flip, 0); BCB[1].gen = BCB[1].have ? d->pgen : 0; ok = BCB[1].have; }
    bc_card_ok = ok && bc_card_copy(d);   // DM_BOT_BANDCARD (none: the bands as above)
    bc_hv_ok = 0;
    { static int hvw; if (d->hv && hvw < 6) { hvw++; LOG("[bot] hover: option %d, card %d, sub %u, strip rows %u, picture %p %ux%u crop %d,%d %dx%d", d->hv - 1, bc_card_ok, d->sub, d->hvh,
        (void *)fr->img, fr->w, fr->h, fr->crop[0], fr->crop[1], fr->crop[2], fr->crop[3]); } }
    if (bc_card_ok && d->sub && d->hv && d->hvh && fr->img && fr->w && fr->h) {   // DM_BOT_HOVER: the hovered option's name from the upper picture into the strip under the cells
        int cw = fr->crop[2] > 0 ? fr->crop[2] : (int)fr->w, ch = fr->crop[3] > 0 ? fr->crop[3] : (int)fr->h;
        float kx = (float)cw / 1920.f, ky = (float)ch / 1080.f;   // (the rectangles are given as the upper screen shows them, 1920x1080: the game draws 1280x720)
        int x = (int)((float)d->hrect[0] * kx + .5f), y = (int)((float)d->hrect[1] * ky + .5f), w = (int)((float)d->hrect[2] * kx + .5f), h = (int)((float)d->hrect[3] * ky + .5f);
        if (x >= 0 && y >= 0 && w > 1 && h > 1 && x + w <= cw && y + h <= ch) {
            // one scale for every name (160 rows for 110 of a 1920x1080 screen's: Race's 58 rows 84), so they keep the sizes the upper screen gives them (bot_quad.frag
            // draws the strip's rows at that scale); the strip's rows the limit
            uint32_t y0 = d->ah + 1 + 4 * d->nh + (d->lth ? d->lth + d->lih : 0), dh = (uint32_t)((float)d->hrect[3] * (float)d->hvh / 110.f + .5f);
            if (dh > d->hvh) dh = d->hvh; uint32_t dw = (uint32_t)((float)dh * (float)w / (float)h + .5f);
            if (dw > d->aw) { dw = d->aw; dh = (uint32_t)((float)dw * (float)h / (float)w + .5f); } if (dh < 2) dh = 2;
            VkImageBlit bl = {.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}};
            int sy0 = fr->flip ? fr->crop[1] + ch - y : fr->crop[1] + y, sy1 = fr->flip ? fr->crop[1] + ch - y - h : fr->crop[1] + y + h;   // (stored bottom up: flipped, the strip top down)
            bl.srcOffsets[0] = (VkOffset3D){fr->crop[0] + x, sy0, 0}; bl.srcOffsets[1] = (VkOffset3D){fr->crop[0] + x + w, sy1, 1};
            bl.dstOffsets[0] = (VkOffset3D){0, (int32_t)y0, 0}; bl.dstOffsets[1] = (VkOffset3D){(int32_t)dw, (int32_t)(y0 + dh), 1};
            vkCmdBlitImage(g_bcb, fr->img, VK_IMAGE_LAYOUT_GENERAL, BCB[2].im, VK_IMAGE_LAYOUT_GENERAL, 1, &bl, VK_FILTER_LINEAR);
            float Ws = (float)BCB[2].w, Hs = (float)BCB[2].h;
            bc_hv_uv[0] = .5f / Ws; bc_hv_uv[1] = ((float)y0 + .5f) / Hs; bc_hv_uv[2] = ((float)dw - .5f) / Ws; bc_hv_uv[3] = ((float)(y0 + dh) - .5f) / Hs;
            bc_hv_srgb = bc_is_srgb(fr->fmt); bc_hv_ok = 1;
            static int hvl; if (hvl < 8) { hvl++; LOG("[bot] hover strip: option %d, picture %ux%u vk%d crop %d,%d %dx%d flip %d, rect %d,%d %dx%d, into rows %u.. (%ux%u) of %ux%u", d->hv - 1, fr->w, fr->h, (int)fr->fmt,
                fr->crop[0], fr->crop[1], fr->crop[2], fr->crop[3], fr->flip, x, y, w, h, y0, dw, dh, BCB[2].w, BCB[2].h); } } }
    mb.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; mb.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    vkCmdPipelineBarrier(g_bcb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 1, &mb, 0, NULL, 0, NULL);
    return ok;
}
// the frame's picture into the swapchain image idx: the background (the game's art, else the blur, else a colour), then the HUD image; 0: not done (the blit path instead)
// (12-24, the user: : DM_BOT_PEEK, which pressed + on every
// new road to read the pause's stats, is gone; the stats held are a victory's, DM_BOT_HUDKEEP, and nothing is ever pressed for the player)
extern _Atomic int vkb_bot_regen;   // gfx_vk_bottom.inc DM_BOT_LIVE: the settings read again
_Atomic int g_bot_held;   // DM_BOT_HUDKEEP: a picture is held (gfx_vk_bottom.inc DM_BOT_ALONE)
// DM_BOT_OUTLINE=screen:x,y,w,h:r[;...] (12-24, the user: ): on that screen the lower pieces inside
// the rectangle (lower pixels) get a black edge r pixels wide (bot_quad.frag w0.x; the picture held from that screen too)
static struct { char nm[24]; float r[4], w; } g_ol[12]; static int g_nol;
static void bc_outline_for(const char *scr, int flip) {
    static int gen = -1; int now = atomic_load(&vkb_bot_regen); bc_qol = 0;
    if (gen != now) { gen = now; g_nol = 0; const char *e = getenv("DM_BOT_OUTLINE"); while (e && *e && g_nol < 12) { float *r = g_ol[g_nol].r; if (sscanf(e, " %23[^:]:%f,%f,%f,%f:%f", g_ol[g_nol].nm, r, r + 1, r + 2, r + 3, &g_ol[g_nol].w) == 6 && g_ol[g_nol].w > 0) g_nol++; else LOG("[RED] [bot] DM_BOT_OUTLINE \"%.40s\" not understood (screen:x,y,w,h:r)", e); e = strchr(e, ';'); if (e) e++; } if (g_nol) LOG("[bot] outline: %d place(s)", g_nol); }
    for (int i = 0; i < g_nol; i++) if (!strcmp(g_ol[i].nm, scr)) { const float *r = g_ol[i].r; float W = (float)g_bext.width, H = (float)g_bext.height; bc_qolr[0] = r[0] / W; bc_qolr[2] = (r[0] + r[2]) / W; bc_qolr[1] = flip ? 1 - (r[1] + r[3]) / H : r[1] / H; bc_qolr[3] = flip ? 1 - r[1] / H : (r[1] + r[3]) / H; bc_qol = g_ol[i].w; return; } }
static int bc_draw(const vkb_frame *fr, uint32_t idx) {
    if (!BC.ok || idx >= 8 || !BC.fb[idx]) return 0;
    BC.art_k = 1; bc_hin = bc_hud_in(vkb_bot_screen());   // DM_BOT_HUD_IN: this frame's weight, for every quad below
    bc_fit = fr->art && fr->apic == 4;
    if (fr->art && fr->apic == 3) BC.art_have = 0;   // the art mirrored and blurred: the picture path below, from the art
    else if (fr->art) { int c = bc_art_copy(fr); if (c < 0) BC.art_have = 0; else if (BC.art_have) BC.art_n = fr->n; }
    else if (fr->has_argb) BC.art_have = 0;   // the screen's own colour: at once
    else if (BC.art_have && bc_art_fit) BC.art_have = 0;   // a fitted art's draw stopped: let go at once (its copy is stretched to the screen's shape: not shown alone)
    else if (BC.art_have) {   // its draw stopped: held DM_BOT_ART_HOLD frames, then faded out over DM_BOT_ART_FADE (to the background colour)
        uint64_t gone = fr->n > BC.art_n ? fr->n - BC.art_n : 0;
        if (gone > (uint64_t)(BC.art_hold + BC.art_fade)) { BC.art_have = 0; LOG("[bot] art: gone (held %d frames, faded over %d)", BC.art_hold, BC.art_fade); }
        else if (gone > (uint64_t)BC.art_hold) BC.art_k = 1.f - (float)(gone - (uint64_t)BC.art_hold) / (float)(BC.art_fade + 1);
    }
    bc_card_ok = 0;
    int bands = bc_fit && BC.art_have && BC.art && BC.artv && fr->bands.card && bc_bands(fr);   // DM_BOT_BANDS: the card's colour, the card and the caption around the fitted art, no blur
    if (bands != bc_bands_was && (bands || bc_bands_was > 0)) LOG("[bot] bands: %s", bands ? "the held card's colour and icon above, the game's caption below" : "off (the fitted art's blur)");
    bc_bands_was = bands;
    int card = bands && bc_card_ok;   // DM_BOT_BANDCARD: the mode's own card cut open around the art
    if (bands && card != bc_card_was) LOG("[bot] bands: %s", card ? "the mode's card cut open around the video (its name above, its lower edge and the caption below)" : "the held card's colour and icon (no card sheet yet)");
    if (bands) bc_card_was = card;
    // (12-14, the user: the wash , only the colour of the top) art levels 8 and 9: the 8x5 and 4x3 halvings (images 7 and 8; level 7 stays "sharp")
    int plv = fr->alv == 7 ? 4 : fr->alv >= 8 ? (fr->alv - 1 < BC_NLV ? fr->alv - 1 : BC_NLV - 1) : fr->alv;   // level 7: sharp (its rectangle whole, fitted against the screen's bottom left), over its own blur at level 4
    int pic = !bands && fr->apic && (fr->apic >= 3 ? fr->art && fr->aw && fr->ah : fr->img && fr->w && fr->h) && BC.bl[0] && BC.blvl[plv];
    int sharp = pic && fr->alv == 7 && fr->apic == 1 && BC.shv; int srw = 0, srh = 0;   // a strip of the upper picture, blurred: before any art
    if (pic) { if (!bc_fit) BC.art_have = 0; BC.art_light = fr->alight / 100.f;
        if (BC.pic_lv != plv) { VkDescriptorImageInfo ii = {BC.smp, BC.blvl[plv], VK_IMAGE_LAYOUT_GENERAL};   // the last submit completed (bot_show's fence)
            VkWriteDescriptorSet w = {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = BC.ds_pic, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &ii};
            vkUpdateDescriptorSets(g_dev, 1, &w, 0, NULL); BC.pic_lv = plv; LOG("[bot] picture strip: %d,%d %dx%d blurred at level %d, %d%% light", fr->arect[0], fr->arect[1], fr->arect[2], fr->arect[3], fr->alv, (int)(fr->alight + .5f)); } }
    int art = (!pic || bc_fit) && BC.art_have && BC.art && BC.artv, blur = pic || (!art && BC.dim > 0 && fr->img && fr->w && fr->h && BC.bl[0]);
    int nlv = pic ? plv + 1 : 5;
    VkDescriptorSet hs = fr->bot && fr->bw && fr->bh ? bc_bot_set(fr->bot) : VK_NULL_HANDLE;
    if (blur) {   // five blits down, each a barrier apart; the first from the game's picture inside the frame image (its crop), flipped as it is stored
        int mir = pic && fr->apic == 3, fa = pic && fr->apic >= 3;   // from the art (the game's backdrop image alone), mirrored (3) or not (4: fitted over its own blur)
        int cw = fa ? (int)fr->aw : fr->crop[2] > 0 ? fr->crop[2] : (int)fr->w, ch = fa ? (int)fr->ah : fr->crop[3] > 0 ? fr->crop[3] : (int)fr->h;
        BC.pic_enc = fa && bc_is_srgb(fr->afmt);   // an sRGB image blitted into the UNORM blur images arrives decoded: encoded again in the shader
        int rx = 0, ry = 0, rw = cw, rh = ch;   // the whole picture, or the strip (its pixels from the top left as shown), inside it
        if (pic) { rx = fr->arect[0] < 0 ? 0 : fr->arect[0] > cw - 1 ? cw - 1 : fr->arect[0]; ry = fr->arect[1] < 0 ? 0 : fr->arect[1] > ch - 1 ? ch - 1 : fr->arect[1];
            rw = rx + fr->arect[2] > cw ? cw - rx : fr->arect[2]; rh = ry + fr->arect[3] > ch ? ch - ry : fr->arect[3];
            if (sharp) {   // the rectangle whole, at its own pixels, into BC.sh's top left (flipped as stored, like the first blit below)
                srw = rw > BC_SHW ? BC_SHW : rw; srh = rh > BC_SHH ? BC_SHH : rh;
                int qx0 = fr->crop[0] + rx, qy0 = fr->flip ? fr->crop[1] + ch - ry : fr->crop[1] + ry, qy1 = fr->flip ? fr->crop[1] + ch - ry - rh : fr->crop[1] + ry + rh;
                VkImageMemoryBarrier sb = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_SHADER_READ_BIT, .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
                    .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_GENERAL, .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                    .image = BC.sh, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
                VkMemoryBarrier sm = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT, .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT};
                vkCmdPipelineBarrier(g_bcb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &sm, 0, NULL, 1, &sb);
                VkImageBlit sbl = {.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
                    .srcOffsets = {{qx0, qy0, 0}, {qx0 + rw, qy1, 1}}, .dstOffsets = {{0, 0, 0}, {srw, srh, 1}}};
                vkCmdBlitImage(g_bcb, fr->img, VK_IMAGE_LAYOUT_GENERAL, BC.sh, VK_IMAGE_LAYOUT_GENERAL, 1, &sbl, VK_FILTER_LINEAR);
                VkMemoryBarrier sd = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT, .dstAccessMask = VK_ACCESS_SHADER_READ_BIT};
                vkCmdPipelineBarrier(g_bcb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 1, &sd, 0, NULL, 0, NULL); }
            float A = (float)g_bext.width / (float)g_bext.height;   // the lower screen's shape: the strip scaled evenly, never stretched (cut to that shape, its bottom kept)
            BC.road_on = fr->apic == 2;
            if (BC.road_on) {   // the road: the band as given (the shader puts each lower pixel on the ground plane and reads the band there)
                const float *r = fr->aroad; float lh = r[3] * (float)g_bext.height / (float)g_bext.width;
                BC.road_w0[0] = r[0]; BC.road_w0[1] = r[1]; BC.road_w0[2] = 0; BC.road_w0[3] = r[4];
                BC.road_w1[0] = r[2]; BC.road_w1[1] = r[3]; BC.road_w1[2] = lh; BC.road_w1[3] = fr->aroad[5] > 0 ? fr->aroad[5] : 1.5f;
                BC.road_w2[0] = (float)rx; BC.road_w2[1] = (float)ry; BC.road_w2[2] = (float)rw; BC.road_w2[3] = (float)rh; }
            else if ((float)rw > (float)rh * A) { int nw = (int)((float)rh * A + .5f); rx += (rw - nw) / 2; rw = nw; } else { int nh = (int)((float)rw / A + .5f); ry += rh - nh; rh = nh; }
            if (rw < 1) rw = 1; if (rh < 1) rh = 1; }
        int sx0 = fr->crop[0] + rx, sx1 = fr->crop[0] + rx + rw, sy0 = fr->flip ? fr->crop[1] + ch - ry : fr->crop[1] + ry, sy1 = fr->flip ? fr->crop[1] + ch - ry - rh : fr->crop[1] + ry + rh;
        if (mir) { sx0 = rx; sx1 = rx + rw; sy0 = ry + rh; sy1 = ry;   // the rect's bottom row first: the lower screen's top meets the upper picture's bottom
            if (fr->aflip) { sy0 = ch - sy0; sy1 = ch - sy1; } }
        else if (fa) { sx0 = rx; sx1 = rx + rw; sy0 = ry; sy1 = ry + rh; if (fr->aflip) { sy0 = ch - sy0; sy1 = ch - sy1; } }   // the art as it is (the cut to the screen's shape above)
        VkMemoryBarrier m0 = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT, .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT};
        VkImageMemoryBarrier ib[BC_NLV]; for (int i = 0; i < BC_NLV; i++) ib[i] = (VkImageMemoryBarrier){.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_SHADER_READ_BIT,
            .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT, .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_GENERAL, .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = BC.bl[i], .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
        vkCmdPipelineBarrier(g_bcb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &m0, 0, NULL, BC_NLV, ib);   // the replay's writes into the game's picture
        for (int i = 0; i < nlv; i++) {
            VkImageBlit bl = {.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
                              .dstOffsets = {{0, 0, 0}, {(int32_t)BC.blw[i], (int32_t)BC.blh[i], 1}}};
            if (!i) { bl.srcOffsets[0] = (VkOffset3D){sx0, sy0, 0}; bl.srcOffsets[1] = (VkOffset3D){sx1, sy1, 1}; }
            else { bl.srcOffsets[0] = (VkOffset3D){0, 0, 0}; bl.srcOffsets[1] = (VkOffset3D){(int32_t)BC.blw[i - 1], (int32_t)BC.blh[i - 1], 1}; }
            vkCmdBlitImage(g_bcb, i ? BC.bl[i - 1] : fa ? fr->art : fr->img, VK_IMAGE_LAYOUT_GENERAL, BC.bl[i], VK_IMAGE_LAYOUT_GENERAL, 1, &bl, VK_FILTER_LINEAR);
            VkMemoryBarrier mb = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT, .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_SHADER_READ_BIT};
            vkCmdPipelineBarrier(g_bcb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 1, &mb, 0, NULL, 0, NULL);
        }
    }
    // DM_BOT_HUDFADE=from:to:radius,light (12-13, the user on the ZL board over rider select: 
    //): on screen "from" its HUD picture is kept every frame; on "to", reached from "from", that picture is drawn blurred and dimmed behind the HUD
    static int hf_init; static char hf_from[48], hf_to[48], *hf_from2 = "", *hf_to2 = ""; static float hf_rad = 10, hf_light = .5f; static int hf_ok;
    if (!hf_init) { hf_init = 1; const char *e = getenv("DM_BOT_HUDFADE"); int lt = 50; float rd = 10;
        if (e && sscanf(e, " %47[^:]:%47[^:]:%f,%d", hf_from, hf_to, &rd, &lt) == 4) { hf_ok = 1; hf_from2 = strchr(hf_from, '|'); if (hf_from2) *hf_from2++ = 0; else hf_from2 = ""; hf_to2 = strchr(hf_to, '|'); if (hf_to2) *hf_to2++ = 0; else hf_to2 = ""; hf_rad = rd; hf_light = (float)lt / 100.f; LOG("[bot] HUD fade: %s's picture behind %s, blurred %.0f px at %d%% light", hf_from, hf_to, rd, lt); } }
    const char *hsn = vkb_bot_screen(); int hfade = 0; (void)pk_gap(hsn);
    if (hf_ok) {
        if (!strcmp(hsn, hf_from) || (*hf_from2 && bot_name_in(hf_from2, hsn))) {   // (from|from2, 12-22: rider select without a machine panel)
            if (fr->bot && fr->bw && fr->bh && bc_bimg_get(&BCB[3], fr->bw, fr->bh)) {
                VkMemoryBarrier m1 = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT, .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT};
                vkCmdPipelineBarrier(g_bcb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &m1, 0, NULL, 0, NULL);
                VkImageCopy c = {.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .extent = {fr->bw, fr->bh, 1}};
                vkCmdCopyImage(g_bcb, fr->bot, VK_IMAGE_LAYOUT_GENERAL, BCB[3].im, VK_IMAGE_LAYOUT_GENERAL, 1, &c);
                if (!BCB[3].have) LOG("[bot] HUD fade: %s's picture kept", hsn); BCB[3].have = 1; } }
        else if (!strcmp(hsn, hf_to)) hfade = BCB[3].have;
        else if (*hf_to2 && !strcmp(hsn, hf_to2)) hfade = BCB[3].have ? 2 : 0;   // (to|to2, 12-22: on to2 the screen's own pieces are left out while the held picture shows: Rules over rider select drew scraps of it)
        else if (*hsn) BCB[3].have = 0; }   // another screen: the next "to" isn't reached from "from"
    // DM_BOT_HUDKEEP=from:to|to|... (12-14, the user on Road Trip: ): on "from" (the victory
    // screen, its stats panel moved below) its lower picture is kept every frame; on every "to" (the road, the challenge pick) it is drawn as it was, behind the HUD,
    // until "from" comes again (the stats as the last victory left them)
    // (12-24, no pause for the stats any more) :x,y,w,h: only that rectangle of it drawn (lower pixels: the stats without the level, Next and the HP gauge). The picture held is
    // half a second or so older than the last one: every 16 frames one of two is taken, and the older one shown (Next's press and the way out are in the newest)
    static int hk_init, hk_n, hk_w, hk_at[2], hk_r[4], hk_s = 4; static char hk_from[24], hk_to[160]; int hkeep = 0;
    if (!hk_init) { hk_init = 1; const char *e = getenv("DM_BOT_HUDKEEP"); int got = e ? sscanf(e, " %23[^:]:%159[^:]:%d,%d,%d,%d", hk_from, hk_to, &hk_r[0], &hk_r[1], &hk_r[2], &hk_r[3]) : 0;
        if (got < 6) hk_r[2] = 0; if (got >= 2) LOG("[bot] HUD keep: %s's picture on %s (%d,%d %dx%d of it)", hk_from, hk_to, hk_r[0], hk_r[1], hk_r[2], hk_r[3]); else hk_from[0] = 0; }
    // DM_BOT_HUDKEEP_CLEAR=screen|screen: on those (out of Road Trip: the title, the mode menu; a shop or a rest stop: they raise a stat) the held picture is let go
    static char hk_clr[200]; static int hk_cinit; if (!hk_cinit) { hk_cinit = 1; const char *e = getenv("DM_BOT_HUDKEEP_CLEAR"); snprintf(hk_clr, sizeof hk_clr, "%s", e ? e : ""); }
    if (hk_clr[0] && *hsn && (BCB[4].have || BCB[5].have) && bot_name_in(hk_clr, hsn)) { BCB[4].have = BCB[5].have = 0; LOG("[bot] HUD keep: let go on %s", hsn); }
    if (hk_from[0] && *hsn) {
        if (!strcmp(hsn, hk_from)) {
            // (12-24, the user: ):
            // taken only once the level-up sparkles have come and been gone for 10 frames; left before that: none is held, and the stage track has the screen (DM_BOT_ALONE)
            extern _Atomic unsigned g_bot_spark; static unsigned hk_sp; static int hk_seen, hk_last; unsigned sp = atomic_load(&g_bot_spark);
            if (!hk_n++) { BCB[4].have = BCB[5].have = 0; hk_w = 0; hk_sp = sp; hk_seen = 0; }
            if (sp != hk_sp) { hk_sp = sp; hk_seen = 1; hk_last = hk_n; BCB[4].have = BCB[5].have = 0; hk_w = 0; }
            if (hk_seen && hk_n - hk_last >= 10 && (hk_n - hk_last) % 16 == 10 && fr->bot && fr->bw && fr->bh && bc_bimg_get(&BCB[4 + hk_w], fr->bw, fr->bh)) {
                VkMemoryBarrier m1 = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT, .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT};
                vkCmdPipelineBarrier(g_bcb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &m1, 0, NULL, 0, NULL);
                VkImageCopy c = {.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .extent = {fr->bw, fr->bh, 1}};
                vkCmdCopyImage(g_bcb, fr->bot, VK_IMAGE_LAYOUT_GENERAL, BCB[4 + hk_w].im, VK_IMAGE_LAYOUT_GENERAL, 1, &c);
                BCB[4 + hk_w].have = 1; hk_at[hk_w] = hk_n; hk_w ^= 1; } }
        else { if (hk_n) { hk_s = 4 + (BCB[4].have && BCB[5].have ? hk_at[1] < hk_at[0] : !BCB[4].have); if (BCB[hk_s].have && hk_n - hk_at[hk_s - 4] < 6) BCB[4].have = BCB[5].have = 0;   /* the way out may be in it */ LOG("[bot] HUD keep: %s's picture %d of its %d frames held", hk_from, BCB[hk_s].have ? hk_at[hk_s - 4] : 0, hk_n); hk_n = 0; }
            if (bot_name_in(hk_to, hsn)) hkeep = BCB[hk_s].have; }
        if (strcmp(hsn, hk_from)) atomic_store(&g_bot_held, BCB[hk_s].have); }
    // DM_BOT_TRACK (gfx_vk_bottom.inc), 12-24, the user on Road Trip's stage track: :
    // its lower picture is taken now and then while it rests on those screens, and shown there while the game has slid it off its picture
    extern _Atomic int g_bot_trk, g_bot_trk_r[4]; static char tk_scr[80], tk_late[80]; static int tk_init, tk_was, tk_r[4], tk_off; int tk = atomic_load(&g_bot_trk), tkeep = 0;
    if (!tk_init) { tk_init = 1; const char *e = getenv("DM_BOT_TRACK"); if (!e || sscanf(e, " %79[^:]", tk_scr) != 1) tk_scr[0] = 0; e = getenv("DM_BOT_TRACK_LATER"); snprintf(tk_late, sizeof tk_late, "%s", e ? e : ""); }
    // DM_BOT_TRACK_LATER=screen|..: the last track seen on those too (a lost challenge: with no stats held its lower screen had two buttons and nothing else); a victory and
    // DM_BOT_HUDKEEP_CLEAR's screens let it go, and on the road itself only a new one is shown
    if (tk_scr[0] && *hsn) {
        if (!bot_name_in(tk_scr, hsn)) { tk_off = 1; if (!strcmp(hsn, hk_from) || (hk_clr[0] && bot_name_in(hk_clr, hsn))) BCB[6].have = 0; else if (tk_late[0] && bot_name_in(tk_late, hsn)) { tkeep = BCB[6].have; tk_off = 0; } }   /* and on through its Retry */
        else if (tk < 1) { tkeep = BCB[6].have && !tk_off; if (tkeep && tk_was > 0) LOG("[bot] track: its picture held on %s", hsn); }
        else if (tk % 16 == 12 && tk != tk_was && fr->bot && fr->bw && fr->bh && bc_bimg_get(&BCB[6], fr->bw, fr->bh)) {
            VkMemoryBarrier m1 = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT, .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT};
            vkCmdPipelineBarrier(g_bcb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &m1, 0, NULL, 0, NULL);
            VkImageCopy c = {.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .extent = {fr->bw, fr->bh, 1}};
            vkCmdCopyImage(g_bcb, fr->bot, VK_IMAGE_LAYOUT_GENERAL, BCB[6].im, VK_IMAGE_LAYOUT_GENERAL, 1, &c);
            BCB[6].have = 1; tk_off = 0; for (int i = 0; i < 4; i++) tk_r[i] = atomic_load(&g_bot_trk_r[i]); }
        tk_was = tk; }
    VkMemoryBarrier mr = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT, .dstAccessMask = VK_ACCESS_SHADER_READ_BIT};   // the replay's draws into the HUD image
    vkCmdPipelineBarrier(g_bcb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 1, &mr, 0, NULL, 0, NULL);
    static float bg[4] = {-1}; if (bg[0] < 0) { unsigned v = 0; const char *s = getenv("DM_BOT_BG"); if (s) v = (unsigned)strtoul(s, NULL, 16);
        bg[0] = (float)(v >> 16 & 255) / 255.f; bg[1] = (float)(v >> 8 & 255) / 255.f; bg[2] = (float)(v & 255) / 255.f; bg[3] = 1; }
    VkClearValue cv; memcpy(cv.color.float32, bg, sizeof bg);
    if (fr->has_argb && !art) { cv.color.float32[0] = (float)(fr->argb >> 16 & 255) / 255.f; cv.color.float32[1] = (float)(fr->argb >> 8 & 255) / 255.f; cv.color.float32[2] = (float)(fr->argb & 255) / 255.f; }
    VkRenderPassBeginInfo rb = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = BC.rp, .framebuffer = BC.fb[idx], .renderArea = {{0, 0}, g_bext}, .clearValueCount = 1, .pClearValues = &cv};
    vkCmdBeginRenderPass(g_bcb, &rb, VK_SUBPASS_CONTENTS_INLINE);
    VkViewport v = {0, 0, (float)g_bext.width, (float)g_bext.height, 0, 1}; VkRect2D sc = {{0, 0}, g_bext};
    vkCmdSetViewport(g_bcb, 0, 1, &v); vkCmdSetScissor(g_bcb, 0, 1, &sc);
    if (pic) bc_quad(BC.bg, BC.ds_pic, 0);   // the strip, stretched over the screen (stored top down: the first blit flipped it)
    else if (art && !bc_fit) bc_quad(BC.bg, BC.ds_art, 0);   // stored top down (bc_art_copy flipped it)
    else if (blur) bc_quad(BC.bg, BC.ds_blur, 0);   // the blur images are stored top down (the flip was taken in the first blit)
    if (sharp && srw > 0 && srh > 0) {   // level 7: the rectangle sharp over that blur, its shape kept, against the screen's bottom left
        float W = (float)g_bext.width, H = (float)g_bext.height, k = W / (float)srw < H / (float)srh ? W / (float)srw : H / (float)srh, fw = (float)srw * k, fh = (float)srh * k;
        bc_qdst[0] = -1.f; bc_qdst[1] = 1.f - 2.f * fh / H; bc_qdst[2] = -1.f + 2.f * fw / W; bc_qdst[3] = 1.f; bc_qdst_on = 1;
        bc_quv[0] = 0; bc_quv[1] = 0; bc_quv[2] = (float)srw / (float)BC_SHW; bc_quv[3] = (float)srh / (float)BC_SHH; bc_quv_on = 1;
        bc_quad(BC.bg, BC.ds_sh, 0);
        static int shl; if (shl < 3) { shl++; LOG("[bot] picture sharp: %d,%d %dx%d at %.0fx%.0f, the screen's bottom left", fr->arect[0], fr->arect[1], srw, srh, fw, fh); } }
    if (fr->bars[0] > 0 || fr->bars[1] > 0) {   // DM_BOT_ART_BARS: the screen's black bars, over its art
        VkClearAttachment ca = {VK_IMAGE_ASPECT_COLOR_BIT, 0, {.color = {.float32 = {(float)(fr->bars_rgb >> 16 & 255) / 255.f, (float)(fr->bars_rgb >> 8 & 255) / 255.f, (float)(fr->bars_rgb & 255) / 255.f, 1}}}};
        VkClearRect cr[2]; int nc = 0; uint32_t t = (uint32_t)(fr->bars[0] > 0 ? fr->bars[0] : 0), b = (uint32_t)(fr->bars[1] > 0 ? fr->bars[1] : 0);
        if (t) cr[nc++] = (VkClearRect){{{0, 0}, {g_bext.width, t < g_bext.height ? t : g_bext.height}}, 0, 1};
        if (b && b < g_bext.height) cr[nc++] = (VkClearRect){{{0, (int32_t)(g_bext.height - b)}, {g_bext.width, b}}, 0, 1};
        if (nc) vkCmdClearAttachments(g_bcb, 1, &ca, (uint32_t)nc, cr); }
    if (card) {   // DM_BOT_BANDCARD: the card picked on the GPU (bot_quad.frag): its frame colour over the whole screen, its top slice filling the top band (touching the
                  // art), its bottom slice at the same scale at the bottom band's top, the caption under that; the art over them below
        bc_card_env_read(); const vkb_bands *d = &fr->bands; float W = (float)g_bext.width, H = (float)g_bext.height, A = W / H, a = bc_art_aspect > 0 ? bc_art_aspect : 1.f, band = (1.f - (a > A ? A / a : 1.f)) * H / 2.f;
        float Hs = (float)BCB[2].h, Ws = (float)BCB[2].w, kt = (float)d->kt, kb = (float)d->kb;
        float k1[4] = {(kt + kb) / Hs, 0, .5f / Ws, ((float)d->ah + .5f) / Hs}, k2[4] = {((float)d->fx + .5f) / Ws, ((float)(d->kt / 2) + .5f) / Hs, 2, bc_is_srgb(g_bfmt) ? 1.f : 2.f};   // a card's step; the fill's texel; the frame's
        for (int q = 0; q < 4; q++) bc_qk0[q] = d->kfill[q] ? (float)(d->kfill[q] & 0xFFFFFF) + 1.f : 0.f;   // (w2.w 2: the reads are raw bytes; w0: the fills given)
        memcpy(bc_qk1, k1, sizeof k1); memcpy(bc_qk2, k2, sizeof k2); bc_qk_on = 1; bc_quad(BC.bg, BCB[2].ds, 0);   // mode 2: the card's frame colour, the whole screen
        if (band >= 4.f) {
            float cx = bc_card_crop < Ws / 4.f ? bc_card_crop : 0.f, Wc = Ws - 2.f * cx, u0 = cx / Ws, u1 = (Ws - cx) / Ws;   // DM_BOT_BANDCARD_CROP
            float s = band / kt, w = Wc * s; if (w > W) { s = W / Wc; w = W; }
            if (bc_card_stretch) w = W;   // DM_BOT_BANDCARD_STRETCH=1: each slice stretched across the whole width (its height still the band's)
            float h = kt * s, v0 = .5f / Hs, v1 = (kt - .5f) / Hs;   // (half a texel in: the linear reads stay inside the slice)
            k2[2] = 1; bc_quv[0] = u0; bc_quv[2] = u1; bc_quv[1] = d->flip ? v1 : v0; bc_quv[3] = d->flip ? v0 : v1; bc_quv_on = 1;
            bc_qdst[0] = -w / W; bc_qdst[2] = w / W; bc_qdst[1] = (band - h) * 2.f / H - 1.f; bc_qdst[3] = band * 2.f / H - 1.f; bc_qdst_on = 1;
            memcpy(bc_qk1, k1, sizeof k1); memcpy(bc_qk2, k2, sizeof k2); bc_qk_on = 1; bc_quad(BC.bg, BCB[2].ds, 0);
            float hb = kb * s; if (hb > band) hb = band;
            v0 = (kt + .5f) / Hs; v1 = (kt + kb - .5f) / Hs; bc_quv[0] = u0; bc_quv[2] = u1; bc_quv[1] = d->flip ? v1 : v0; bc_quv[3] = d->flip ? v0 : v1; bc_quv_on = 1;
            bc_qdst[0] = -w / W; bc_qdst[2] = w / W; bc_qdst[1] = (H - band) * 2.f / H - 1.f; bc_qdst[3] = (H - band + hb) * 2.f / H - 1.f; bc_qdst_on = 1;
            memcpy(bc_qk1, k1, sizeof k1); memcpy(bc_qk2, k2, sizeof k2); bc_qk_on = 1; bc_quad(BC.bg, BCB[2].ds, 0);
            if (d->nh && !d->sub) {   // DM_BOT_BANDNAME (not in a mode's own menu, d->sub): the picked card's name over the top band, at its place across the card, as large as the slices draw the card (the band's
                           // height at most), centred in the band; mode 3 (bot_quad.frag): the name's ink, blended
                float nh = (float)d->nh, sc = w / Wc; if (nh * sc > band) sc = band / nh;   // (the slices' scale across: the names at their places on the card)
                float wn = Ws * sc, hn = nh * sc, c0 = (float)d->ah + 1.f;
                for (int bt = 0; bt < 2; bt++) {   // mode 3 the top band, 4 the bottom one: each card's name in its own (DM_BOT_BANDNAME_AT), the shader leaves the other out
                    float yc = bt ? H - band / 2.f : band / 2.f;
                    v0 = (c0 + .5f) / Hs; v1 = (c0 + nh - .5f) / Hs; bc_quv[0] = 0; bc_quv[2] = 1; bc_quv[1] = d->flip ? v1 : v0; bc_quv[3] = d->flip ? v0 : v1; bc_quv_on = 1;
                    bc_qdst[0] = -wn / W; bc_qdst[2] = wn / W; bc_qdst[1] = (yc - hn / 2.f) * 2.f / H - 1.f; bc_qdst[3] = (yc + hn / 2.f) * 2.f / H - 1.f; bc_qdst_on = 1;
                    k1[1] = nh / Hs; k2[2] = bt ? 4.f : 3.f; memcpy(bc_qk1, k1, sizeof k1); memcpy(bc_qk2, k2, sizeof k2); bc_qk_on = 1;
                    bc_qk_ta = (c0 + nh - 23.f) / Hs; bc_quad(BC.cap, BCB[2].ds, 0); } }   // (the dots' strip: the cell's last 24 rows, from the 2nd)
            if (d->nh && d->sub && d->hv && bc_hv_ok) {   // DM_BOT_HOVER (12-13, the user: the gap the mode's name leaves ): the
                           // hovered option's name there, in the held card's name band (modes 6 top, 7 bottom; 8, 9 the same from an sRGB picture), placed by bot_quad.frag
                float nh = (float)d->nh, sc = w / Wc; if (nh * sc > band) sc = band / nh;
                float wn = Ws * sc, hn = nh * sc;
                for (int bt = 0; bt < 2; bt++) { float yc = bt ? H - band / 2.f : band / 2.f;
                    bc_quv[0] = 0; bc_quv[1] = 0; bc_quv[2] = 1; bc_quv[3] = 1; bc_quv_on = 1;
                    bc_qdst[0] = -wn / W; bc_qdst[2] = wn / W; bc_qdst[1] = (yc - hn / 2.f) * 2.f / H - 1.f; bc_qdst[3] = (yc + hn / 2.f) * 2.f / H - 1.f; bc_qdst_on = 1;
                    static int show = -1; if (show < 0) { const char *e = getenv("DM_BOT_HOVER_SHOW"); show = e && *e == '1'; }
                    k1[1] = nh; k2[2] = (bt ? 7.f : 6.f) + (bc_hv_srgb ? 2.f : 0.f); if (show) k1[0] = -k1[0]; memcpy(bc_qk1, k1, sizeof k1); memcpy(bc_qk2, k2, sizeof k2); bc_qk_on = 1; bc_qk_ta = 0;
                    memcpy(bc_qhv_tint, d->hcx, sizeof bc_qhv_tint); memcpy(bc_qhv_blur, bc_hv_uv, sizeof bc_qhv_blur); bc_qhv_blur[3] = -bc_hv_uv[3]; bc_qhv_on = 1;
                    bc_quad(BC.cap, BCB[2].ds, 0); } }
            if (d->lth && d->nh && !d->sub) {   // DM_BOT_BANDLESSON: Lessons' lettering over the top band, its icon over the bottom one (mode 5: drawn only when no mode's card is held)
                float ly = (float)(d->ah + 1 + 4 * d->nh);
                for (int j = 0; j < 2; j++) { float bw = (float)(j ? d->liw : d->ltw), bh = (float)(j ? d->lih : d->lth), r0 = ly + (j ? (float)d->lth : 0.f), hq = band * (j ? .7f : .5f), wq = bw * hq / bh, yc = j ? H - band * .58f : band / 2.f;   // (the icon above the system's gesture bar)
                    v0 = (r0 + .5f) / Hs; v1 = (r0 + bh - .5f) / Hs; bc_quv[0] = .5f / Ws; bc_quv[2] = (bw - .5f) / Ws; bc_quv[1] = d->flip ? v1 : v0; bc_quv[3] = d->flip ? v0 : v1; bc_quv_on = 1;
                    bc_qdst[0] = -wq / W; bc_qdst[2] = wq / W; bc_qdst[1] = (yc - hq / 2.f) * 2.f / H - 1.f; bc_qdst[3] = (yc + hq / 2.f) * 2.f / H - 1.f; bc_qdst_on = 1;
                    k2[2] = 5; memcpy(bc_qk1, k1, sizeof k1); memcpy(bc_qk2, k2, sizeof k2); bc_qk_on = 1; bc_qk_ta = 0; bc_quad(BC.cap, BCB[2].ds, 0); } }
            float rem = band - hb, ch = d->kp * band; if (ch > .8f * rem) ch = .8f * rem;
            float cw = ch * (float)BCB[1].w / (float)BCB[1].h; if (cw > W) { ch *= W / cw; cw = W; }
            if (ch >= 4.f) { float y = H - rem / 2.f; bc_qdst[0] = -cw / W; bc_qdst[2] = cw / W; bc_qdst[1] = (y - ch / 2.f) * 2.f / H - 1.f; bc_qdst[3] = (y + ch / 2.f) * 2.f / H - 1.f; bc_qdst_on = 1;
                bc_quad(BC.cap, BCB[1].ds, 0); } }
    }
    else if (bands) {   // the whole screen the card's corner colour (its fill), the card centred in the top band, the caption in the bottom one; the art over them below
        float W = (float)g_bext.width, H = (float)g_bext.height, A = W / H, a = bc_art_aspect > 0 ? bc_art_aspect : 1.f, band = (1.f - (a > A ? A / a : 1.f)) * H / 2.f;
        bc_quv[0] = bc_quv[2] = .02f; bc_quv[1] = bc_quv[3] = .02f; bc_quv_on = 1; bc_quad(BC.bg, BCB[0].ds, 0);
        if (band >= 4.f) {
            float h = fr->bands.kc * band, w = h * (float)BCB[0].w / (float)BCB[0].h; if (w > W) { h *= W / w; w = W; }
            float y = band / 2.f; bc_qdst[0] = -w / W; bc_qdst[2] = w / W; bc_qdst[1] = (y - h / 2.f) * 2.f / H - 1.f; bc_qdst[3] = (y + h / 2.f) * 2.f / H - 1.f; bc_qdst_on = 1;
            bc_quad(BC.bg, BCB[0].ds, 0);
            h = fr->bands.kp * band; w = h * (float)BCB[1].w / (float)BCB[1].h; if (w > W) { h *= W / w; w = W; }   // (the rectangle's sides are empty: the screen's width is its limit)
            y = H - band / 2.f; bc_qdst[0] = -w / W; bc_qdst[2] = w / W; bc_qdst[1] = (y - h / 2.f) * 2.f / H - 1.f; bc_qdst[3] = (y + h / 2.f) * 2.f / H - 1.f; bc_qdst_on = 1;
            bc_quad(BC.cap, BCB[1].ds, 0); }
    }
    if (art && bc_fit) {   // the art whole over its blur (or over the background colour if the blur images are missing): as wide as the screen (or as tall), centred
        float A = (float)g_bext.width / (float)g_bext.height, a = bc_art_aspect > 0 ? bc_art_aspect : 1.f;
        float hx = a > A ? 1.f : a / A, hy = a > A ? A / a : 1.f;
        bc_qdst[0] = -hx; bc_qdst[1] = -hy; bc_qdst[2] = hx; bc_qdst[3] = hy; bc_qdst_on = 1; bc_quad(BC.bg, BC.ds_art, 0); }
    if (hfade) { bc_hblur = hf_rad; bc_hlight = hf_light; bc_quad(BC.hud, BCB[3].ds, fr->flip); }
    if (hkeep && !pk_gap(hsn)) {
        if (hk_r[2] > 0) { int x0 = hk_r[0] < 0 ? 0 : hk_r[0], y0 = hk_r[1] < 0 ? 0 : hk_r[1], x1 = hk_r[0] + hk_r[2], y1 = hk_r[1] + hk_r[3];
            if (x1 > (int)g_bext.width) x1 = (int)g_bext.width; if (y1 > (int)g_bext.height) y1 = (int)g_bext.height;
            VkRect2D sc2 = {{x0, y0}, {(uint32_t)(x1 > x0 ? x1 - x0 : 0), (uint32_t)(y1 > y0 ? y1 - y0 : 0)}}; vkCmdSetScissor(g_bcb, 0, 1, &sc2); }
        bc_outline_for(hk_from, fr->flip); bc_quad(BC.hud, BCB[hk_s].ds, fr->flip);
        if (hk_r[2] > 0) { VkRect2D sc2 = {{0, 0}, g_bext}; vkCmdSetScissor(g_bcb, 0, 1, &sc2); } }
    if (tkeep) { int x0 = tk_r[0] < 0 ? 0 : tk_r[0], y0 = tk_r[1] < 0 ? 0 : tk_r[1], x1 = tk_r[0] + tk_r[2], y1 = tk_r[1] + tk_r[3];
        if (x1 > (int)g_bext.width) x1 = (int)g_bext.width; if (y1 > (int)g_bext.height) y1 = (int)g_bext.height;
        VkRect2D sc2 = {{x0, y0}, {(uint32_t)(x1 > x0 ? x1 - x0 : 0), (uint32_t)(y1 > y0 ? y1 - y0 : 0)}}, all2 = {{0, 0}, g_bext};
        vkCmdSetScissor(g_bcb, 0, 1, &sc2); bc_quad(BC.hud, BCB[6].ds, fr->flip); vkCmdSetScissor(g_bcb, 0, 1, &all2); }
    // DM_BOT_PIECES_IN: the moved pieces alone wait (not dimmed: the HUD image keeps transmittance in alpha, a dimmed one would darken the background under it)
    if (hs && hfade != 2 && bc_hin > 0.f && bc_pieces_in(vkb_bot_screen()) >= 1.f) { bc_hudblur_for(vkb_bot_screen()); bc_outline_for(vkb_bot_screen(), fr->flip); bc_quad(BC.hud, hs, fr->flip); }
    // DM_BOT_STILL (gfx_vk_bottom.inc): while the game slides its pages the last whole lower picture stays, then goes over into the new one
    if (fr->still > 0) { int u = 7 + (fr->still >= 2.f); if (BCB[u].have && BCB[u].w == g_bext.width && BCB[u].h == g_bext.height) { bc_qstill = fr->still - (u == 8 ? 2.f : 0.f); if (bc_qstill > 0) bc_quad(BC.cap, BCB[u].ds, 0); } }
    vkCmdEndRenderPass(g_bcb);
    return 1;
}
static void bstill_copy(const vkb_frame *fr, uint32_t idx) {   // in g_bcb after the composite (the image in PRESENT_SRC): a whole picture, kept
    if (!fr || fr->still >= 0) return; int u = 7 + (fr->still < -1.5f); if (!bc_bimg_get(&BCB[u], g_bext.width, g_bext.height)) return;
    VkImageMemoryBarrier b = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT, .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT, .oldLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
        .newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = g_bimg[idx], .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    VkMemoryBarrier m = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT, .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT};
    vkCmdPipelineBarrier(g_bcb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &m, 0, NULL, 1, &b);
    VkImageCopy c = {.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .extent = {g_bext.width, g_bext.height, 1}};
    vkCmdCopyImage(g_bcb, g_bimg[idx], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, BCB[u].im, VK_IMAGE_LAYOUT_GENERAL, 1, &c);
    b.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT; b.dstAccessMask = 0; b.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL; b.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    m.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; m.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
    vkCmdPipelineBarrier(g_bcb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1, &m, 0, NULL, 1, &b);
    BCB[u].have = 1;
}
// DM_BOT_SHOT=<path> (a test's, 12-23: the system's own panel lay over the lower screen): while <path>.now exists, the next finished lower picture is written to <path>
// (its rows of 4 bytes a pixel, no header; written beside it and renamed)
static struct { VkBuffer b; VkDeviceMemory m; void *p; int st; uint32_t w, h, tick; } BSH;
static void bshot_copy(uint32_t idx) {   // in g_bcb after the composite (the image in PRESENT_SRC)
    static const char *pt; static int in; if (!in) { in = 1; pt = getenv("DM_BOT_SHOT"); if (pt && !*pt) pt = NULL; }
    if (!pt) return; char q[600];
    if (BSH.st == 1) { BSH.st = 0; snprintf(q, sizeof q, "%s.part", pt); FILE *f = fopen(q, "wb"); if (f) { fwrite(BSH.p, 4, (size_t)BSH.w * BSH.h, f); fclose(f); rename(q, pt); LOG("[bot] shot: %ux%u format %d", BSH.w, BSH.h, (int)g_fmt); } return; }   // (the fence passed: the copy is done)
    if (BSH.tick++ % 8) return; snprintf(q, sizeof q, "%s.now", pt); if (access(q, F_OK)) return; unlink(q);
    if (!BSH.b) { VkBufferCreateInfo bi = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = (VkDeviceSize)g_bext.width * g_bext.height * 4, .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT};
        if (vkCreateBuffer(g_dev, &bi, NULL, &BSH.b)) { BSH.b = VK_NULL_HANDLE; return; }
        VkMemoryRequirements mr; vkGetBufferMemoryRequirements(g_dev, BSH.b, &mr);
        VkMemoryAllocateInfo ai = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = mr.size, .memoryTypeIndex = mem_type(mr.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, 0)};
        if (vkAllocateMemory(g_dev, &ai, NULL, &BSH.m) || vkBindBufferMemory(g_dev, BSH.b, BSH.m, 0) || vkMapMemory(g_dev, BSH.m, 0, VK_WHOLE_SIZE, 0, &BSH.p)) { pt = NULL; return; }
        BSH.w = g_bext.width; BSH.h = g_bext.height; }
    if (BSH.w != g_bext.width || BSH.h != g_bext.height) return;
    VkImageMemoryBarrier b = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT, .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT, .oldLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
        .newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = g_bimg[idx], .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    vkCmdPipelineBarrier(g_bcb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1, &b);
    VkBufferImageCopy c = {.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .imageExtent = {BSH.w, BSH.h, 1}};
    vkCmdCopyImageToBuffer(g_bcb, g_bimg[idx], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, BSH.b, 1, &c);
    b.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT; b.dstAccessMask = 0; b.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL; b.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    vkCmdPipelineBarrier(g_bcb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, NULL, 0, NULL, 1, &b);
    BSH.st = 1;
}
// ---------- Tap to select (12-13, the user: "Yes" to taps on the lower screen's grids, made as the pad's presses since the game's menus read no touch) ----------
// DM_BOT_TAP<n>=screen:colour,run   (n 0..15) on that screen (DM_BOT_SCREEN name) a tap on the lower screen moves the game's cursor to the place tapped with the D-pad, and a
//                                    tap on the place the cursor already is presses A. The cursor is found in the lower screen's own HUD image (read back once a step):
//                                    the box of its rows that hold a straight run of at least run pixels of its colour (r: the course grid's red frame, R>200 G<60 B<70;
//                                    w: the rider and machine grids' white frame, all >225; y: a menu's yellow highlight, R>215 G 150..225 B<110; the red: B<100 for the Rules button's),
//                                    DM_BOT_TAP<n>=screen:colour,run,v: a menu of rows (up / down only); a tap on the cursor's row right of 55% of it steps its value (left of 78%: left, else right; run,v,a,b: those two percents, 12-22: CPU settings, whose values start a third in) the runs taken together where they are within 1.5 runs of each other and
//                                    overlap (the frame's top and bottom edges). A step: up / down while the tap is more than half the cursor's height away, then left /
//                                    right by its width: 12-13 the user, : the whole way planned from one read
//                                    (one press a tile, rows first) and pressed in a burst, DM_BOT_TAP_PACE=hold,gap,settle game frames (1,1,6), then read again to
//                                    correct (at most 4 bursts)
//                                    k,run,k,max,pitch (12-22): the Checklist's frame, a colour a tab (red, gold, green, blue: tap_ck), runs of run..max pixels only (its
//                                    pictures and the sheet's own border are longer), its box taken as pitch wide and high (the frame is wider than a square)
//                                    b,run,b,height,max (12-23): Road Trip's shop: the black price bar along the picked tile's bottom, the tile height px up from the bar's end; no bar: the cursor is on the button under the tiles, up once
//                                    Logged: "[bot] tap: ..."
typedef struct { char scr[24]; int col, run, rows, top, two, last, v0, v1; } bot_tapc;
static bot_tapc g_tapc[16]; static int g_ntapc = -1;
static struct { int dbg[3], top, bgr, zone; char zscr[24]; int on, want, copied, steps, first, miss, hold, wait, cfg, rev, nq, qi; uint64_t last, q[32]; float fx, fy; uint64_t btn; VkBuffer buf; VkDeviceMemory mem; uint8_t *map; uint32_t bw, bh; VkDeviceSize sz; int flip; } g_tap;
static void tap_cfg(void) {
    if (g_ntapc >= 0) return; g_ntapc = 0;
    for (int n = 0; n < 16; n++) { char k[16]; snprintf(k, sizeof k, "DM_BOT_TAP%d", n); const char *v = getenv(k); if (!v || !*v) continue;
        bot_tapc c = {0}; char col = 0, md[8] = ""; const char *e = strchr(v, ':');
        if (!e || e == v || e - v >= (long)sizeof c.scr || sscanf(e + 1, " %c,%d,%7[a-z],%d,%d", &col, &c.run, md, &c.v0, &c.v1) < 2 || (col != 'r' && col != 'w' && col != 'y' && col != 'k' && col != 'b') || c.run < 8) { LOG("[RED] [bot] %s=\"%s\" not understood (screen:r|w|y,run[,v])", k, v); continue; }
        if (c.v0 <= 0) c.v0 = 55; if (c.v1 <= c.v0) c.v1 = 78; c.rows = strchr(md, 'v') != NULL; c.top = strchr(md, 't') != NULL; c.two = strchr(md, 's') != NULL; c.last = strchr(md, 'l') != NULL;
        memcpy(c.scr, v, (size_t)(e - v)); c.col = col; g_tapc[g_ntapc++] = c; }
    if (g_ntapc) LOG("[bot] tap to select: %d screen(s)", g_ntapc);
}
// DM_BOT_TAPZ<n>=screen:x,y,w,h:keys   (n 0..31; 12-13, the user on rider select: ) a tap inside that rectangle of
//                                    the lower screen (its pixels, top left) on that screen presses keys in turn (a.b.x.y.l.r.zl.zr.plus.minus.up.down.left.right, joined
//                                    by '.', up to 8), at the tap's pace (DM_BOT_TAP_PACE); before the screen's cursor tap (DM_BOT_TAP). The first zone that holds the tap wins
typedef struct { char scr[24]; float r[4]; int nk; uint64_t k[8]; } bot_tapz;
static bot_tapz g_tapz[64]; static int g_ntapz = -1;
extern __attribute__((weak)) _Atomic int vkb_bot_regen;   // gfx_vk_bottom.inc DM_BOT_LIVE
static void tapz_cfg(void) {
    if (g_ntapz >= 0) return; g_ntapz = 0;
    static const struct { const char *n; uint64_t b; } kn[] = {{"a", DM_BTN_A}, {"b", DM_BTN_B}, {"x", DM_BTN_X}, {"y", DM_BTN_Y}, {"l", DM_BTN_L}, {"r", DM_BTN_R}, {"zl", DM_BTN_ZL}, {"zr", DM_BTN_ZR},
        {"plus", DM_BTN_PLUS}, {"minus", DM_BTN_MINUS}, {"up", DM_BTN_UP}, {"down", DM_BTN_DOWN}, {"left", DM_BTN_LEFT}, {"right", DM_BTN_RIGHT}};
    for (int n = 0; n < 64; n++) { char k[16]; snprintf(k, sizeof k, "DM_BOT_TAPZ%d", n); const char *v = getenv(k); if (!v || !*v) continue;
        bot_tapz z; memset(&z, 0, sizeof z); const char *e = strchr(v, ':'); char ks[64] = ""; int ok = e && e != v && e - v < (long)sizeof z.scr
            && sscanf(e + 1, "%f,%f,%f,%f:%63s", &z.r[0], &z.r[1], &z.r[2], &z.r[3], ks) == 5 && z.r[2] > 0 && z.r[3] > 0;
        for (char *sv = NULL, *t = ok ? strtok_r(ks, ".", &sv) : NULL; t && ok; t = strtok_r(NULL, ".", &sv)) { int f = 0;
            for (size_t i = 0; i < sizeof kn / sizeof kn[0]; i++) if (!strcmp(t, kn[i].n)) { if (z.nk < 8) z.k[z.nk++] = kn[i].b; f = 1; break; }
            if (!f) ok = 0; }
        if (!ok || !z.nk) { LOG("[RED] [bot] %s=\"%s\" not understood (screen:x,y,w,h:key.key...)", k, v); continue; }
        memcpy(z.scr, v, (size_t)(e - v)); g_tapz[g_ntapz++] = z; }
    if (g_ntapz) LOG("[bot] tap zones: %d", g_ntapz);
}
static int tap_cfg_for(const char *scr) { static int gen; if (&vkb_bot_regen && gen != atomic_load(&vkb_bot_regen)) { gen = atomic_load(&vkb_bot_regen); g_ntapc = g_ntapz = -1; } tap_cfg(); for (int i = 0; i < g_ntapc; i++) if (!strcmp(g_tapc[i].scr, scr)) return i; return -1; }
static void tap_stop(const char *why) {
    if (g_tap.btn) tap_btn_set(0);
    if (g_tap.on) LOG("[bot] tap: %s (%d step%s)", why, g_tap.steps, g_tap.steps == 1 ? "" : "s");
    g_tap.on = g_tap.want = g_tap.copied = 0; g_tap.btn = 0; g_tap.nq = g_tap.qi = 0; g_tap.zone = 0;
}
// the read back buffer for a bw x bh RGBA8 image, host visible (g_bmu held)
static int tap_buf(uint32_t w, uint32_t h) {
    VkDeviceSize sz = (VkDeviceSize)w * h * 4;
    if (g_tap.buf && g_tap.sz == sz) return 1;
    if (g_tap.buf) { vkDestroyBuffer(g_dev, g_tap.buf, NULL); vkFreeMemory(g_dev, g_tap.mem, NULL); g_tap.buf = VK_NULL_HANDLE; g_tap.map = NULL; }
    VkBufferCreateInfo bi = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = sz, .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT, .sharingMode = VK_SHARING_MODE_EXCLUSIVE};
    if (vkCreateBuffer(g_dev, &bi, NULL, &g_tap.buf)) { g_tap.buf = VK_NULL_HANDLE; return 0; }
    VkMemoryRequirements mr; vkGetBufferMemoryRequirements(g_dev, g_tap.buf, &mr);
    VkPhysicalDeviceMemoryProperties mp; vkGetPhysicalDeviceMemoryProperties(g_pd, &mp); uint32_t t = UINT32_MAX;
    for (int pass = 0; pass < 2 && t == UINT32_MAX; pass++) for (uint32_t i = 0; i < mp.memoryTypeCount; i++) {
        VkMemoryPropertyFlags want = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT | (pass ? 0 : VK_MEMORY_PROPERTY_HOST_CACHED_BIT);
        if ((mr.memoryTypeBits >> i & 1) && (mp.memoryTypes[i].propertyFlags & want) == want) { t = i; break; } }
    VkMemoryAllocateInfo ai = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = mr.size, .memoryTypeIndex = t};
    if (t == UINT32_MAX || vkAllocateMemory(g_dev, &ai, NULL, &g_tap.mem)) { vkDestroyBuffer(g_dev, g_tap.buf, NULL); g_tap.buf = VK_NULL_HANDLE; return 0; }
    vkBindBufferMemory(g_dev, g_tap.buf, g_tap.mem, 0);
    void *m = NULL; if (vkMapMemory(g_dev, g_tap.mem, 0, sz, 0, &m)) { vkFreeMemory(g_dev, g_tap.mem, NULL); vkDestroyBuffer(g_dev, g_tap.buf, NULL); g_tap.buf = VK_NULL_HANDLE; return 0; }
    g_tap.map = m; g_tap.sz = sz; return 1;
}
// the cursor's box in the read back image (pixels from the top left as shown); 0: not found
static int tap_ck(const uint8_t *q) {   // the Checklist's cursor: one of its tabs' four colours
    static const uint8_t k[4][3] = {{255, 0, 0}, {229, 153, 0}, {0, 184, 82}, {0, 156, 215}};
    for (int i = 0; i < 4; i++) if (abs(q[0] - k[i][0]) < (i ? 12 : 45) && abs(q[1] - k[i][1]) < (i ? 12 : 45) && abs(q[2] - k[i][2]) < (i ? 12 : 45)) return 1;
    return 0; }
static int tap_find(const bot_tapc *c, float *bx) {
    uint32_t W = g_tap.bw, H = g_tap.bh; const uint8_t *p = g_tap.map; if (!p) return 0;
    enum { NR = 512 }; static int ry[NR], rx0[NR], rx1[NR]; int nr = 0;
    for (uint32_t r = 0; r < H && nr < NR; r++) {
        const uint8_t *row = p + (size_t)r * W * 4; int n = 0, best = 0, b0 = 0, b1 = 0;
        for (uint32_t x = 0; x <= W; x++) {
            int hit = 0; if (x < W) { const uint8_t *q0 = row + x * 4; uint8_t q[3] = {q0[g_tap.bgr ? 2 : 0], q0[1], q0[g_tap.bgr ? 0 : 2]}; hit = c->col == 'k' ? tap_ck(q) : c->col == 'b' ? q[0] < 24 && q[1] < 24 && q[2] < 24 : c->col == 'r' ? q[0] > 200 && q[1] < 70 && q[2] < 100 : c->col == 'y' ? q[0] > 215 && q[1] > 150 && q[1] < 245 && q[2] < 125 : q[0] > 225 && q[1] > 225 && q[2] > 225; }
            if (hit) n++; else { if (n > best && (c->col == 'k' ? n <= c->v0 : c->col != 'b' || n <= c->v1)) { best = n; b0 = (int)x - n; b1 = (int)x; } n = 0; } }
        if (best >= c->run) { ry[nr] = g_tap.flip ? (int)(H - 1 - r) : (int)r; rx0[nr] = b0; rx1[nr] = b1; nr++; }
    }
    g_tap.dbg[0] = nr; g_tap.dbg[1] = 0; { const uint8_t *q = p + ((size_t)(H / 2) * W + W / 2) * 4; g_tap.dbg[2] = q[0] << 16 | q[1] << 8 | q[2]; }
    if (!nr) return 0;
    // the runs in groups (close in y, overlapping in x); the group with the most rows is the cursor
    static int grp[NR]; int ng = 0, bestg = -1, bestn = 0;
    for (int i = 0; i < nr; i++) grp[i] = -1;
    for (int i = 0; i < nr; i++) { if (grp[i] >= 0) continue; grp[i] = ng; int changed = 1;
        while (changed) { changed = 0;
            for (int j = 0; j < nr; j++) if (grp[j] < 0) for (int k = 0; k < nr; k++) if (grp[k] == ng && abs(ry[j] - ry[k]) <= c->run * 3 / 2 && rx0[j] < rx1[k] && rx0[k] < rx1[j]) { grp[j] = ng; changed = 1; break; } }
        ng++; }
    for (int g = 0; g < ng; g++) { int n = 0; for (int i = 0; i < nr; i++) n += grp[i] == g; if (n > bestn) { bestn = n; bestg = g; } }
    float gb[32][4]; int gn[32]; if (ng > 32) ng = 32;   // each group's box and rows
    for (int g = 0; g < ng; g++) { gb[g][0] = gb[g][1] = 1e9f; gb[g][2] = gb[g][3] = -1e9f; gn[g] = 0; }
    for (int i = 0; i < nr; i++) { int g = grp[i]; if (g >= 32) continue; gn[g]++;
        if (rx0[i] < gb[g][0]) gb[g][0] = (float)rx0[i]; if (rx1[i] > gb[g][2]) gb[g][2] = (float)rx1[i]; if (ry[i] < gb[g][1]) gb[g][1] = (float)ry[i]; if (ry[i] > gb[g][3]) gb[g][3] = (float)ry[i]; }
    if (bestg >= 32) return 0;
    float x0 = gb[bestg][0], y0 = gb[bestg][1], x1 = gb[bestg][2], y1 = gb[bestg][3], w = x1 - x0;
    // its other edge: the group of the most rows that spans much the same columns, within 1.6 widths above or below (the frame's top and bottom are apart by a tile)
    int pg = -1, pn = 0;
    for (int g = 0; g < ng; g++) { if (g == bestg) continue;
        float ov = (gb[g][2] < x1 ? gb[g][2] : x1) - (gb[g][0] > x0 ? gb[g][0] : x0), gw = gb[g][2] - gb[g][0];
        float dy = gb[g][1] > y1 ? gb[g][1] - y1 : y0 - gb[g][3];
        if (ov >= .5f * (w < gw ? w : gw) && gw < 1.6f * w && w < 1.6f * gw && dy > 0 && dy < 1.6f * w && gn[g] > pn) { pn = gn[g]; pg = g; } }
    if (pg >= 0) { if (gb[pg][0] < x0) x0 = gb[pg][0]; if (gb[pg][2] > x1) x1 = gb[pg][2]; if (gb[pg][1] < y0) y0 = gb[pg][1]; if (gb[pg][3] > y1) y1 = gb[pg][3]; }
    else if (gn[bestg] < 30 && !(c->col == 'b' && gn[bestg] >= 6) && !(c->col == 'k' && y1 - y0 > (float)c->run)) {   // (k: its two edges are near enough to be one group)
        g_tap.dbg[1] = ng; return 0; }   // one edge alone (a filled box, 30 rows or more, is the cursor itself: the Rules button's, a menu's row): where the tile is can't be told (above or below it); read again
    if (c->col == 'k') { float mx = (x0 + x1) / 2, my = (y0 + y1) / 2, h = (float)c->v1 / 2; x0 = mx - h; x1 = mx + h; y0 = my - h; y1 = my + h; }
    if (c->col == 'b') y0 = y1 - (float)c->v0;
    bx[0] = x0; bx[1] = y0; bx[2] = x1; bx[3] = y1; return 1;
}
// once per lower frame (bot_show, the last submit done): the step after the last read back
static void tap_step(void) {
    if (!g_tap.on) return;
    if (g_tap.zone ? strcmp(vkb_bot_screen(), g_tap.zscr) : g_tap.cfg < 0 || strcmp(vkb_bot_screen(), g_tapc[g_tap.cfg].scr)) { tap_stop("the screen changed"); return; }
    static int pace[3] = {-1}; if (pace[0] < 0) { pace[0] = 1; pace[1] = 1; pace[2] = 6; const char *e = getenv("DM_BOT_TAP_PACE"); if (e) sscanf(e, "%d,%d,%d", &pace[0], &pace[1], &pace[2]);
        for (int i = 0; i < 3; i++) if (pace[i] < 1) pace[i] = 1; }
    if (g_tap.btn) { if (--g_tap.hold <= 0) { tap_btn_set(0); g_tap.btn = 0; if (g_tap.first == 2) { tap_stop("pressed on the cursor's place"); return; }
            g_tap.wait = g_tap.qi < g_tap.nq ? pace[1] : pace[2]; } return; }   // between two presses of the burst: let go a moment; after the last: the cursor's slide settles
    if (g_tap.wait > 0) { g_tap.wait--; return; }
    if (g_tap.qi < g_tap.nq) { uint64_t k = g_tap.q[g_tap.qi++]; g_tap.btn = k; g_tap.hold = pace[0] + (g_tap.zone ? 1 : 0); tap_btn_set(k); return; }   // the burst's next press
    if (g_tap.zone) { tap_stop("the zone's keys pressed"); return; }
    if (!g_tap.copied) { g_tap.want = 1; return; }
    g_tap.copied = 0;
    float b[4]; if (!tap_find(&g_tapc[g_tap.cfg], b)) { if (g_tapc[g_tap.cfg].col == 'b' && g_tap.first && g_tap.miss == 3) { g_tap.first = 0; g_tap.miss++; g_tap.q[0] = DM_BTN_UP; g_tap.nq = 1; g_tap.qi = 0; return; }
        if (++g_tap.miss > 20) { uint32_t qx = (uint32_t)(g_tap.fx * (float)g_tap.bw), qy = (uint32_t)(g_tap.fy * (float)g_tap.bh); if (g_tap.flip) qy = g_tap.bh - 1 - qy;
            if (g_tap.map && qx < g_tap.bw && qy < g_tap.bh) { const uint8_t *q = g_tap.map + ((size_t)qy * g_tap.bw + qx) * 4; LOG("[bot] tap: the pixel tapped: %d,%d,%d,%d%s", q[0], q[1], q[2], q[3], g_tap.bgr ? " (bgr)" : ""); }   // (to find a cursor's colour in the image: the screen's is graded)
            LOG("[bot] tap: no cursor: %d rows of its colour, %d groups, middle pixel %06x, image %ux%u", g_tap.dbg[0], g_tap.dbg[1], g_tap.dbg[2], g_tap.bw, g_tap.bh); tap_stop("no cursor found"); } else g_tap.wait = 0; return; }   // read again at once: its frame flashes white now and then (the course grid's)
    g_tap.miss = 0;
    float tx = g_tap.fx * (float)g_tap.bw, ty = g_tap.fy * (float)g_tap.bh, cx = (b[0] + b[2]) / 2, cy = (b[1] + b[3]) / 2, cw = b[2] - b[0], ch = b[3] - b[1];
    if (cw < 16) cw = 16; if (ch < 16) ch = 16;
    float dy = (ty - cy) / ch, dx = (tx - cx) / cw;
    int nv = fabsf(dy) > .55f ? (int)lroundf(dy) : 0, nh = fabsf(dx) > .55f ? (int)lroundf(dx) : 0;
    if (!nv && fabsf(dy) > .55f) nv = dy > 0 ? 1 : -1; if (!nh && fabsf(dx) > .55f) nh = dx > 0 ? 1 : -1;
    if (g_tapc[g_tap.cfg].rows && !nv && g_tap.first == 1 && (tx - b[0]) / cw > g_tapc[g_tap.cfg].v0 / 100.f) {   // a menu of rows with values (the Rules menu): on the cursor's row, its value part: left / right of the value
        uint64_t k = (tx - b[0]) / cw < g_tapc[g_tap.cfg].v1 / 100.f ? DM_BTN_LEFT : DM_BTN_RIGHT; g_tap.first = 2; g_tap.btn = k; g_tap.hold = pace[0] + 1; tap_btn_set(k);
        LOG("[bot] tap: on the row's value: %s", k == DM_BTN_LEFT ? "left" : "right"); return; }
    if (g_tapc[g_tap.cfg].rows) nh = 0;   // rows: up and down only
    if (g_tapc[g_tap.cfg].two) { nv = 0; nh = nh > 0 ? 1 : nh < 0 ? -1 : 0; }   // ,s: two buttons side by side (Start Over, Retry): one press, two wrap round to the same one
    if (!nv && !nh) {
        if (g_tap.first == 1) { g_tap.first = 2; g_tap.btn = DM_BTN_A; g_tap.hold = pace[0] + 1; tap_btn_set(DM_BTN_A); LOG("[bot] tap: on the cursor %.0f,%.0f: A", cx, cy); }
        else tap_stop("the cursor is on the place tapped");
        return; }
    g_tap.first = 0;
    if (++g_tap.steps > 4) { tap_stop("not there after 4 bursts: let go"); return; }
    // the whole way at once (one press per tile, rows first), then read again to correct: the cursor's position is the game's at once, its frame slides after
    g_tap.nq = g_tap.qi = 0;
    int hf = g_tapc[g_tap.cfg].last && nv > 0;   // ,l: a last row that is not full (Road Trip's machines): down from past its end lands on its last tile, so across first, then down
    for (int v = 0; v < 2; v++) if (v == hf) { for (int i = 0; i < abs(nv) && g_tap.nq < 32; i++) g_tap.q[g_tap.nq++] = nv > 0 ? DM_BTN_DOWN : DM_BTN_UP; }
        else for (int i = 0; i < abs(nh) && g_tap.nq < 32; i++) g_tap.q[g_tap.nq++] = nh > 0 ? DM_BTN_RIGHT : DM_BTN_LEFT;
    LOG("[bot] tap: cursor %.0f,%.0f %.0fx%.0f, tap %.0f,%.0f: %d down, %d right", cx, cy, cw, ch, tx, ty, nv, nh);
}
// in the lower frame's command buffer, after the composite: the HUD image copied to the read back buffer when a step wants it
static void tap_copy(const vkb_frame *fr) {
    if (!g_tap.on || !g_tap.want) return;
    VkImage src = fr->bot; uint32_t W = fr->bw, H = fr->bh; int ox = 0, oy = 0;
    if (g_tap.top) {   // a tap on the upper screen (its menu is there, DM_BOT_TAP ...t): the game's picture, its crop
        src = fr->img; W = fr->crop[2] > 0 ? (uint32_t)fr->crop[2] : fr->w; H = fr->crop[3] > 0 ? (uint32_t)fr->crop[3] : fr->h; ox = fr->crop[0]; oy = fr->crop[1];
        g_tap.bgr = fr->fmt == VK_FORMAT_B8G8R8A8_UNORM || fr->fmt == VK_FORMAT_B8G8R8A8_SRGB; }
    else g_tap.bgr = 0;
    if (!src || !W || !H) return;
    if (!tap_buf(W, H)) { tap_stop("no read back buffer"); return; }
    g_tap.bw = W; g_tap.bh = H; g_tap.flip = fr->flip;
    VkMemoryBarrier m0 = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT, .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT};
    vkCmdPipelineBarrier(g_bcb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &m0, 0, NULL, 0, NULL);
    VkBufferImageCopy rg = {.bufferOffset = 0, .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .imageOffset = {ox, oy, 0}, .imageExtent = {W, H, 1}};
    vkCmdCopyImageToBuffer(g_bcb, src, VK_IMAGE_LAYOUT_GENERAL, g_tap.buf, 1, &rg);
    VkMemoryBarrier m1 = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT, .dstAccessMask = VK_ACCESS_HOST_READ_BIT};
    vkCmdPipelineBarrier(g_bcb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &m1, 0, NULL, 0, NULL);
    g_tap.want = 0; g_tap.copied = 1;
}
// a tap's place on the lower screen (fractions of its width and height, from the top left): tap to select on a DM_BOT_TAP screen, else the map / speedometer swap
static void JNICALL n_bottom_tap(JNIEnv *e, jclass c);
static void JNICALL n_bottom_tap_at(JNIEnv *e, jclass c, jfloat fx, jfloat fy) {
    pthread_mutex_lock(&g_bmu);
    tapz_cfg(); { const char *sn = vkb_bot_screen(); float px = fx * (float)vkb_bot_w, py = fy * (float)vkb_bot_h;
        for (int i = 0; i < g_ntapz; i++) { const bot_tapz *z = &g_tapz[i]; if (strcmp(z->scr, sn) || px < z->r[0] || py < z->r[1] || px > z->r[0] + z->r[2] || py > z->r[1] + z->r[3]) continue;
            if (g_tap.on) tap_stop("a new tap");
            g_tap.on = 1; g_tap.zone = 1; g_tap.top = 0; g_tap.cfg = -1; snprintf(g_tap.zscr, sizeof g_tap.zscr, "%s", sn); g_tap.steps = g_tap.miss = 0; g_tap.wait = 0; g_tap.want = g_tap.copied = 0; g_tap.first = 0;
            g_tap.nq = g_tap.qi = 0; for (int j = 0; j < z->nk; j++) g_tap.q[g_tap.nq++] = z->k[j];
            LOG("[bot] tap: %.0f,%.0f on %s: zone %d, %d key(s)", px, py, sn, i, z->nk);
            pthread_mutex_unlock(&g_bmu); return; } }
    int cfg = tap_cfg_for(vkb_bot_screen());
    if (cfg >= 0 && g_tapc[cfg].top) cfg = -1;   // its menu is on the upper screen: taps there (tap_top)
    if (cfg >= 0) {
        if (g_tap.on) tap_stop("a new tap");
        g_tap.on = 1; g_tap.top = 0; g_tap.cfg = cfg; g_tap.fx = fx; g_tap.fy = fy; g_tap.steps = g_tap.miss = g_tap.rev = g_tap.nq = g_tap.qi = 0; g_tap.last = 0; g_tap.first = 1; g_tap.wait = 0; g_tap.want = 1; g_tap.copied = 0;
        LOG("[bot] tap: %.2f,%.2f on %s: to the cursor", fx, fy, g_tapc[cfg].scr);
        pthread_mutex_unlock(&g_bmu); return; }
    pthread_mutex_unlock(&g_bmu);
    n_bottom_tap(e, c);
}
// A tap on the lower screen (BottomScreen.java), in a ride: the map and the speedometer change places (rules a / b, gfx_vk_bottom.inc)
static void JNICALL n_bottom_tap(JNIEnv *e, jclass c) {
    (void)e; (void)c;
    if (!atomic_load(&vkb_bot_gate)) return;
    int s = !atomic_load(&vkb_bot_swap); atomic_store(&vkb_bot_swap, s);
    LOG("[bot] tap: the %s below, the %s above", s ? "speedometer" : "map", s ? "map" : "speedometer");
}
// a finger put on the upper screen (n_gametouch; fractions of the game's picture): on a DM_BOT_TAP screen marked t (its menu above, 12-13: the Rules menu back on top), tap to
// select there, read from the game's picture; 1: taken
static int tap_top(float fx, float fy) {
    pthread_mutex_lock(&g_bmu);
    int cfg = tap_cfg_for(vkb_bot_screen());
    if (cfg < 0 || !g_tapc[cfg].top) { pthread_mutex_unlock(&g_bmu); return 0; }
    if (g_tap.on) tap_stop("a new tap");
    g_tap.on = 1; g_tap.top = 1; g_tap.cfg = cfg; g_tap.fx = fx; g_tap.fy = fy; g_tap.steps = g_tap.miss = g_tap.rev = g_tap.nq = g_tap.qi = 0; g_tap.last = 0; g_tap.first = 1; g_tap.wait = 0; g_tap.want = 1; g_tap.copied = 0;
    LOG("[bot] tap: %.2f,%.2f above on %s: to the cursor", fx, fy, g_tapc[cfg].scr);
    pthread_mutex_unlock(&g_bmu); return 1;
}
// frame_draw, the frame held: its lower screen image (or the background) shown below, once per game frame
static void bot_show(const vkb_frame *fr) {
    if (!g_dev || g_cpu == 1) return;
    bot_gate();
    pthread_mutex_lock(&g_bmu);
    if (g_bwin_set) { g_bwin_set = 0; ANativeWindow *w = g_bwin_new; g_bwin_new = NULL; bot_down(); g_bwin = w; if (!bot_up()) bot_down(); }
    if (!g_bsc || fr->n == g_bshown) { pthread_mutex_unlock(&g_bmu); return; }
    g_bshown = fr->n;
    if (vkWaitForFences(g_dev, 1, &g_bfence, 1, 0) != VK_SUCCESS) { pthread_mutex_unlock(&g_bmu); return; }   // the last one still on the GPU: this frame is not shown below (no wait here)
    uint32_t idx; VkResult r = vkAcquireNextImageKHR(g_dev, g_bsc, 0, g_bacq, VK_NULL_HANDLE, &idx);
    if (r != VK_SUCCESS && r != VK_SUBOPTIMAL_KHR) { pthread_mutex_unlock(&g_bmu); return; }   // none free yet: the next frame
    vkResetFences(g_dev, 1, &g_bfence); vkResetCommandBuffer(g_bcb, 0);
    VkCommandBufferBeginInfo cbi = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
    vkBeginCommandBuffer(g_bcb, &cbi);
    tap_step();   // tap to select: the last read back (its submit done: the fence above)
    int composed = bc_draw(fr, idx);   // the composite pass (its own layouts: the image ends ready to present)
    if (!composed) {   // the blit path (no composite pass)
    VkImageMemoryBarrier b = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .srcAccessMask = 0, .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
        .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = g_bimg[idx], .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    VkMemoryBarrier mw = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT, .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT};   // the replay's draws into the image
    vkCmdPipelineBarrier(g_bcb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &mw, 0, NULL, 1, &b);
    if (fr->bot && fr->bw && fr->bh) {
        VkImageBlit bl = {.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .srcOffsets = {{0, 0, 0}, {(int32_t)fr->bw, (int32_t)fr->bh, 1}},
                          .dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .dstOffsets = {{0, 0, 0}, {(int32_t)g_bext.width, (int32_t)g_bext.height, 1}}};
        if (fr->flip) { bl.srcOffsets[0].y = (int32_t)fr->bh; bl.srcOffsets[1].y = 0; }
        vkCmdBlitImage(g_bcb, fr->bot, VK_IMAGE_LAYOUT_GENERAL, g_bimg[idx], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &bl, VK_FILTER_LINEAR);
    } else {
        static float bg[4] = {-1}; if (bg[0] < 0) { unsigned v = 0; const char *s = getenv("DM_BOT_BG"); if (s) v = (unsigned)strtoul(s, NULL, 16);
            bg[0] = (float)(v >> 16 & 255) / 255.f; bg[1] = (float)(v >> 8 & 255) / 255.f; bg[2] = (float)(v & 255) / 255.f; bg[3] = 1; }
        VkClearColorValue cc; memcpy(cc.float32, bg, sizeof bg); VkImageSubresourceRange all = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        vkCmdClearColorImage(g_bcb, g_bimg[idx], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &cc, 1, &all);
    }
    b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; b.dstAccessMask = 0; b.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL; b.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    vkCmdPipelineBarrier(g_bcb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, NULL, 0, NULL, 1, &b);
    }
    if (composed) bstill_copy(fr, idx); bshot_copy(idx);
    tap_copy(fr);   // and the HUD image read back for its next step
    vkEndCommandBuffer(g_bcb);
    VkPipelineStageFlags ws = composed ? VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT : VK_PIPELINE_STAGE_TRANSFER_BIT;
    VkSubmitInfo si = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .waitSemaphoreCount = 1, .pWaitSemaphores = &g_bacq, .pWaitDstStageMask = &ws, .commandBufferCount = 1, .pCommandBuffers = &g_bcb,
                       .signalSemaphoreCount = 1, .pSignalSemaphores = &g_bdone};
    VkPresentInfoKHR pi = {.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR, .waitSemaphoreCount = 1, .pWaitSemaphores = &g_bdone, .swapchainCount = 1, .pSwapchains = &g_bsc, .pImageIndices = &idx};
    pthread_mutex_lock(&vkb()->qmu); vkQueueSubmit(g_q, 1, &si, g_bfence); r = vkQueuePresentKHR(g_q, &pi); pthread_mutex_unlock(&vkb()->qmu);
   // not waited for: the image is one of three the replay draws in turn, and its next use is queued after this read
    if (r == VK_ERROR_OUT_OF_DATE_KHR) { ANativeWindow *w = g_bwin; ANativeWindow_acquire(w); bot_down(); g_bwin = w; if (!bot_up()) bot_down(); }
    if (!g_bframes++) LOG("[bot] lower screen: first picture %s", fr->bot ? "with the HUD" : "(background only)");
    pthread_mutex_unlock(&g_bmu);
}
