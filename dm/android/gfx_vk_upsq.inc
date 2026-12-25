// ---------------- A game's upscaler network replaced by a bilinear scale and a signed square (included by gfx_vk.c after gfx_vk_bcdec.inc) ----------------
// Ocarina of Time upscales its 1440x810 scene to 1920x1080 with a neural network in one compute dispatch (agl's NDSR, fa3033d05c0a41d6: HMMA tiles through shared
// memory). It draws the picture right since its input is written (#193) and its warp operations fit 64-lane subgroups (#189), but it is the frame's slowest step: on the
// OnePlus Pad 3's Adreno 830 21 of a frame's 45 ms of GPU work (Kokiri Forest 10.4 fps, 15.8 replaced), on the Galaxy Z Fold 8's Adreno 840 GPU 73 against 41-48 ms (11.0
// fps, 16.0-17.8 replaced). DeathKhan's nx2android fork replaced it on the Odin 3's Adreno 830 (8569eeb); the idea is theirs, written anew here.
// - Which dispatches: with DM_VK_UPSCALER_SQUARE=1 (Ocarina of Time's android_defaults.txt), a compute shader with the network's interface: one combined 2D texture, one
//   2D storage image it loads and stores (no atomics), one read-only storage buffer, and nothing else. The game picks one of four networks by its dynamic resolution
//   (fa3033d05c0a41d6, 7c511cc23ff85d14, b106afba1a18faa9, d99fbeeb53d38847), all of that interface, as BananaNative matches them (ndsr_iface); so do 49 more of its compute
//   shaders, other networks. So a dispatch is replaced only when its input is E5B9G9R9 (a335c1db6270c355's square-root colour, the networks' input) and its output a larger
//   B10G11R11 image; any other runs as it is. DM_VK_UPSCALER_SQUARE_CS lists keys to replace besides (comma separated). stage_set notes the shader's first texture and first
//   image as it binds them (g_upsq_src, g_upsq_dst), and vk_dispatch records this in place of the network's dispatch.
// - What: shaders/upscale_square.comp samples the input bilinearly at each output texel's centre and writes x * |x| into an RGBA16F intermediate of the output's size,
//   which a blit converts into the output. The network's input holds square-root encoded colour and its output linear colour, so the square is the decode; only an
//   E5B9G9R9 input is that encoding (a B10G11R11 one is linear, as BananaNative found), so that input and a B10G11R11 output is the one pair replaced. A listed key with
//   another runs the network with a red line.
// - Written directly (DM_VK_UPSQ_DIRECT, on by default): the intermediate and its blit are a round trip through memory. At Kirby Air Riders' 1920x1080 the dispatch writes
//   16.6 MB of RGBA16F, the blit reads them back and writes 8.3 MB of A2B10G10R10 into the output, 41.5 MB a frame, behind one more full barrier (a drain of the GPU) and a
//   16.6 MB image of its own. shaders/upscale_square_direct.comp is the same scale with a store that names no format, so it writes the output itself through a storage view
//   in the output's own format: 8.3 MB, no intermediate, no blit, one barrier fewer. The output is the image the network loads and stores (stage_set binds it to the
//   network's image slot, so it has STORAGE use: img_up gave it that or the network would not bind), and the store is the same kind of access the network made. Only when
//   - the device was made with shaderStorageImageWriteWithoutFormat (gfx_vk.c asks for it when the GPU has it; the AYN Thor's Turnip says "storage image write without
//     format 1"), the output has STORAGE use and its format has STORAGE_IMAGE for optimal tiling,
//   - and the format is neither sRGB (the blit encodes linear colour into sRGB as it writes, which is not asked of a store: such an output stays with the blit, its
//     colour as before) nor E5B9G9R9 (an E5B9G9R9 image is stored through an R32_UINT view whose shader packs RGB9E5: storage_view, spv_e5.h).
//   Any other output takes the intermediate and the blit, as before. The colour is what it was, the :raw keys included: the shaders' colour code is the same and pc.plain
//   is the same value, so the signed square, the colour as it is (raw, alpha filtered) and the sRGB decode (alpha 1) each reach the output as before. What changes is
//   where the value is rounded to the output's format: at the store, not after an fp16 step. A 10-bit channel can land one step of 1/1023 apart where the fp16 rounding
//   crossed a 10-bit rounding point; both clamp to [0, 1]. The input still has to be filtered linearly; the blit's own needs (BLIT_DST on the output's format, TRANSFER_DST
//   use, RGBA16F storage and blit source) do not apply to a direct write.
// DM_VK_UPSCALER_SQUARE=0 or DM_VK_UPSCALER_SQUARE_CS=0 (env.txt): every network runs, as the game made it. DM_VK_UPSQ_DIRECT=0: through the intermediate and the blit, as before
static const uint32_t k_upsq_cs[] =
#include "shaders/upscale_square.comp.inc"
;
static const uint32_t k_upsq_direct_cs[] =
#include "shaders/upscale_square_direct.comp.inc"
;
static VkShaderModule g_upsq_m; static VkDescriptorSetLayout g_upsq_dsl; static VkPipelineLayout g_upsq_pl; static VkPipeline g_upsq_p; static VkSampler g_upsq_smp;
static VkShaderModule g_upsq_dm; static VkPipeline g_upsq_dp;   // the direct write's shader and pipeline (upscale_square_direct.comp), on g_upsq_pl: the same set and push constants
static struct { VkImage img; VkDeviceMemory mem; VkImageView iv; uint32_t w, h; } g_upsq_tmp;   // the RGBA16F intermediate, kept while the output's size stays
static uint64_t g_upsq_n;   // dispatches replaced
static int upsq_off(void) { const char *a = getenv("DM_VK_UPSCALER_SQUARE"), *b = getenv("DM_VK_UPSCALER_SQUARE_CS"); return (a && !strcmp(a, "0")) || (b && !strcmp(b, "0")); }
// whether DM_VK_UPSCALER_SQUARE_CS lists the compute shader key (16 hex digits): 1, or 2 for a key listed as <key>:raw (a same-format network that writes its
// colour as encoded, with no sRGB decode at its end: the scale stores it as it is)
static int upsq_listed(const char *key) {
    static char l[1024]; static int init;
    if (!init) { init = 1; const char *e = getenv("DM_VK_UPSCALER_SQUARE_CS"); snprintf(l, sizeof l, "%s", e && strcmp(e, "0") ? e : "");
        if (l[0]) LOG("[vk] upscaler networks replaced by a bilinear scale and a signed square: %s (DM_VK_UPSCALER_SQUARE_CS)", l); }
    for (const char *p = l; *p; ) { if (!strncmp(p, key, 16) && (p[16] == ',' || !p[16] || p[16] == ':')) return p[16] == ':' && !strncmp(p + 17, "raw", 3) ? 2 : 1; p = strchr(p, ','); if (!p) break; p++; }
    return 0;
}
// 1: a listed key; 2: the network's interface with DM_VK_UPSCALER_SQUARE=1 (the dispatch still checks its formats and sizes: upsq_run); 0: neither, or switched off
static int upsq_match(const vshader *s) {
    static int mode = -1;
    if (mode < 0) { const char *e = getenv("DM_VK_UPSCALER_SQUARE"); mode = upsq_off() ? 0 : e && *e == '1';
        if (upsq_off()) LOG("[vk] DM_VK_UPSCALER_SQUARE=0: a game's upscaler network runs as it is");
        else if (mode) LOG("[vk] DM_VK_UPSCALER_SQUARE=1: an upscaler network of the NDSR interface, square-root E5B9G9R9 colour in, is replaced by a bilinear scale and a signed square"); }
    if (s->stage != SH_CS || upsq_off()) return 0;
    if (upsq_listed(s->key)) return 1;   // (upsq_run asks again whether it is raw)
    if (!mode) return 0;
    return s->nsb == 1 && !(s->sb[0].flags & 1) && s->ntx == 1 && s->tx[0].type == 3 && s->tx[0].array <= 1 && !s->tx[0].separate
        && s->nim == 1 && s->im[0].type == 3 && s->im[0].array <= 1 && s->im[0].flags == 7 ? 2 : 0;   // images' flags 7: loaded and stored, no atomics
}
static int upsq_init(void) {   // the shader, sampler, layouts and pipeline, once; 0 when they cannot be made (the network then runs)
    static int failed; if (g_upsq_p) return 1; if (failed) return 0;
    VkShaderModuleCreateInfo mc = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = sizeof k_upsq_cs, .pCode = k_upsq_cs};
    VkSamplerCreateInfo sc = {.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO, .magFilter = VK_FILTER_LINEAR, .minFilter = VK_FILTER_LINEAR, .mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST,
                              .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE};
    VkDescriptorSetLayoutBinding b[2] = {{0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL}, {1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL}};
    VkDescriptorSetLayoutCreateInfo dl = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 2, .pBindings = b};
    VkPushConstantRange pr = {VK_SHADER_STAGE_COMPUTE_BIT, 0, 12};
    VkPipelineLayoutCreateInfo pl = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pushConstantRangeCount = 1, .pPushConstantRanges = &pr};
    int ok = vkCreateShaderModule(g_vk.dev, &mc, NULL, &g_upsq_m) == VK_SUCCESS && vkCreateSampler(g_vk.dev, &sc, NULL, &g_upsq_smp) == VK_SUCCESS
          && vkCreateDescriptorSetLayout(g_vk.dev, &dl, NULL, &g_upsq_dsl) == VK_SUCCESS;
    pl.pSetLayouts = &g_upsq_dsl;
    ok = ok && vkCreatePipelineLayout(g_vk.dev, &pl, NULL, &g_upsq_pl) == VK_SUCCESS;
    VkComputePipelineCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO, .layout = g_upsq_pl,
                                      .stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = g_upsq_m, .pName = "main"}};
    ok = ok && vkCreateComputePipelines(g_vk.dev, pcache(), 1, &ci, NULL, &g_upsq_p) == VK_SUCCESS;
    if (!ok) { failed = 1; g_upsq_p = VK_NULL_HANDLE; RED_ONCE(126, "upscaler replacement: its shader, layouts or pipeline could not be made: the network runs"); }
    return ok;
}
static int upsq_tmp(uint32_t w, uint32_t h) {   // the intermediate at the output's size; the one it replaces goes when the current chunk completes
    if (g_upsq_tmp.img && g_upsq_tmp.w == w && g_upsq_tmp.h == h) return 1;
    VkImageCreateInfo ic = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = VK_FORMAT_R16G16B16A16_SFLOAT, .extent = {w, h, 1}, .mipLevels = 1, .arrayLayers = 1,
                            .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL, .usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                            .sharingMode = VK_SHARING_MODE_EXCLUSIVE, .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED};
    VkImage img = VK_NULL_HANDLE; VkDeviceMemory mem = VK_NULL_HANDLE; VkImageView iv = VK_NULL_HANDLE; VkMemoryRequirements mr;
    int ok = vkCreateImage(g_vk.dev, &ic, NULL, &img) == VK_SUCCESS;
    if (ok) { vkGetImageMemoryRequirements(g_vk.dev, img, &mr); uint32_t mt = vkb_mem_type(mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        VkMemoryAllocateInfo ma = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = mr.size, .memoryTypeIndex = mt == UINT32_MAX ? vkb_mem_type(mr.memoryTypeBits, 0) : mt};
        ok = vkAllocateMemory(g_vk.dev, &ma, NULL, &mem) == VK_SUCCESS && vkBindImageMemory(g_vk.dev, img, mem, 0) == VK_SUCCESS; }
    VkImageViewCreateInfo vc = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = img, .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = VK_FORMAT_R16G16B16A16_SFLOAT,
                                .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    ok = ok && vkCreateImageView(g_vk.dev, &vc, NULL, &iv) == VK_SUCCESS;
    VkCommandBuffer c = ok ? cb() : VK_NULL_HANDLE;
    if (!c) { if (iv) vkDestroyImageView(g_vk.dev, iv, NULL); if (img) vkDestroyImage(g_vk.dev, img, NULL); if (mem) vkFreeMemory(g_vk.dev, mem, NULL);
        RED_ONCE(127, "upscaler replacement: no %ux%u intermediate: the network runs", w, h); return 0; }
    VkImageMemoryBarrier b = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .dstAccessMask = VK_ACCESS_SHADER_WRITE_BIT, .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_GENERAL,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = img, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    vkCmdPipelineBarrier(c, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, NULL, 0, NULL, 1, &b);
    if (g_upsq_tmp.img) { dead_add(1, (uint64_t)g_upsq_tmp.iv); dead_add(3, (uint64_t)g_upsq_tmp.img); dead_add(4, (uint64_t)g_upsq_tmp.mem); }
    g_upsq_tmp.img = img; g_upsq_tmp.mem = mem; g_upsq_tmp.iv = iv; g_upsq_tmp.w = w; g_upsq_tmp.h = h;
    return 1;
}
// DM_VK_UPSQ_DIRECT (env.txt): 1 (default) writes the network's output directly where it can (upsq_direct_view); 0 always through the RGBA16F intermediate and the blit
static int upsq_direct_on(void) {
    static int v = -1;
    if (v < 0) { const char *e = getenv("DM_VK_UPSQ_DIRECT"); v = !(e && *e == '0');
        if (!v) LOG("[vk] DM_VK_UPSQ_DIRECT=0: the upscaler replacement's scale goes through an RGBA16F intermediate and a blit into the network's output, as before"); }
    return v;
}
// an sRGB format: srgb_twin pairs each 8-bit UNORM format and each block UNORM format with its sRGB form, and in every pair the sRGB one has the higher number
static int upsq_srgb(VkFormat f) { VkFormat t = srgb_twin(f); return t != VK_FORMAT_UNDEFINED && t < f; }
static int upsq_init_direct(void) {   // the direct write's shader and pipeline, once (after upsq_init: its layouts); 0 when they cannot be made (the blit path then runs)
    static int failed; if (g_upsq_dp) return 1; if (failed || !upsq_init()) return 0;
    VkShaderModuleCreateInfo mc = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = sizeof k_upsq_direct_cs, .pCode = k_upsq_direct_cs};
    int ok = vkCreateShaderModule(g_vk.dev, &mc, NULL, &g_upsq_dm) == VK_SUCCESS;
    VkComputePipelineCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO, .layout = g_upsq_pl,
                                      .stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = g_upsq_dm, .pName = "main"}};
    ok = ok && vkCreateComputePipelines(g_vk.dev, pcache(), 1, &ci, NULL, &g_upsq_dp) == VK_SUCCESS;
    if (!ok) { failed = 1; g_upsq_dp = VK_NULL_HANDLE; RED_ONCE(205, "upscaler replacement: the direct write's shader or pipeline could not be made: through the RGBA16F intermediate and a blit"); }
    return ok;
}
// The output's own storage view when the scale can write it directly (the conditions above, ff: its format's optimal-tiling features), else VK_NULL_HANDLE and *why says
// what stands in the way. Level 0 and layer 0 in the output's own format, the texels the blit wrote; the view is the table's (view_get), so it goes with its image
static VkImageView upsq_direct_view(const vtex *d, VkFormatFeatureFlags ff, const char **why) {
    *why = !upsq_direct_on() ? "DM_VK_UPSQ_DIRECT=0" : !g_vk_feat.shaderStorageImageWriteWithoutFormat ? "the device has no storage image write without format"
         : !(d->usage & VK_IMAGE_USAGE_STORAGE_BIT) ? "it has no storage use" : !(ff & VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT) ? "its format is no storage format here"
         : upsq_srgb(d->fmt) ? "it is sRGB (the blit encodes it)" : d->fmt == VK_FORMAT_E5B9G9R9_UFLOAT_PACK32 ? "it is E5B9G9R9 (stored packed through R32_UINT)"
         : !upsq_init_direct() ? "its pipeline could not be made" : NULL;
    if (*why) return VK_NULL_HANDLE;
    VkFormat vf = g_view_fmt; g_view_fmt = VK_FORMAT_UNDEFINED;   // (the image's own format, whatever a caller left)
    VkImageView iv = view_get(d, VK_IMAGE_VIEW_TYPE_2D, 0, 1, 0, 1, VK_IMAGE_ASPECT_COLOR_BIT, NULL);
    g_view_fmt = vf;
    if (!iv) *why = "no storage view of it";
    return iv;
}
static VkDescriptorSet upsq_set(VkImageView src, VkImageView dst) {   // one of the current chunk's own sets, written now (as bcd_set): the input, and the intermediate or the output (direct)
    chunk *c = cur(); if (!c) return VK_NULL_HANDLE;
    if (c->ups_used == c->nups) {
        VkDescriptorSet s = ds_alloc(g_upsq_dsl); if (!s) return VK_NULL_HANDLE;
        if (c->nups == c->cups) { c->cups = c->cups ? 2 * c->cups : 4; c->ups = realloc(c->ups, (size_t)c->cups * sizeof *c->ups); }
        c->ups[c->nups++] = s;
    }
    VkDescriptorSet set = c->ups[c->ups_used++];
    VkDescriptorImageInfo ii[2] = {{g_upsq_smp, src, VK_IMAGE_LAYOUT_GENERAL}, {VK_NULL_HANDLE, dst, VK_IMAGE_LAYOUT_GENERAL}};
    VkWriteDescriptorSet w[2] = {{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, NULL, set, 0, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &ii[0], NULL, NULL},
                                 {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, NULL, set, 1, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &ii[1], NULL, NULL}};
    vkUpdateDescriptorSets(g_vk.dev, 2, w, 0, NULL);
    return set;
}
// In place of a listed network's dispatch, with what stage_set noted: 1 when recorded, 0 when it cannot be (the caller dispatches the network)
static int upsq_run(const vshader *sh) {
    vtex *s = g_upsq_src, *d = g_upsq_dst; VkImageView siv = g_upsq_src_iv;
    if (!s || !d || !siv || s == d || s->conv || d->conv || s->samples > 1 || d->samples > 1 || d->type != VK_IMAGE_TYPE_2D || d->aspect != VK_IMAGE_ASPECT_COLOR_BIT || d->w < s->w || d->h < s->h) return 0;
    // plain: a listed network whose input and output share one format (Kirby Air Riders' 8e1f2bfeed153d12, RGB10A2 in and out, 67 ms of an AYN Thor's frame at its
    // 1536x864 level). That network decodes sRGB into linear colour as its last step, so the scale does too (2); DM_VK_UPSCALER_PLAIN=raw: the colour as it is (1)
    static int raw = -1; if (raw < 0) { const char *e = getenv("DM_VK_UPSCALER_PLAIN"); raw = e && !strcmp(e, "raw"); }
    int plain = sh->upsq == 1 && s->fmt == d->fmt && s->fmt != VK_FORMAT_E5B9G9R9_UFLOAT_PACK32 ? (raw || upsq_listed(sh->key) == 2 ? 1 : 2) : 0;
    if ((!plain && (s->fmt != VK_FORMAT_E5B9G9R9_UFLOAT_PACK32 || d->fmt != VK_FORMAT_B10G11R11_UFLOAT_PACK32)) || (d->w == s->w && d->h == s->h)) {   // not the NDSR networks' square-root input, or no upscale
        if (sh->upsq == 1) RED_ONCE(128, "upscaler replacement: input format %d and output format %d are neither the pair it decodes (E5B9G9R9 square-root colour in, B10G11R11 out) nor one format: the network runs", s->fmt, d->fmt);
        return 0; }
    VkFormatProperties ip, op, tp; vkGetPhysicalDeviceFormatProperties(g_vk.pd, s->fmt, &ip); vkGetPhysicalDeviceFormatProperties(g_vk.pd, d->fmt, &op);
    // the output written directly (DM_VK_UPSQ_DIRECT: div, its storage view), else through the intermediate and the blit, which have needs of their own
    const char *why = "its input cannot be filtered";
    VkImageView div = ip.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT ? upsq_direct_view(d, op.optimalTilingFeatures, &why) : VK_NULL_HANDLE;
    if (!div) {
        vkGetPhysicalDeviceFormatProperties(g_vk.pd, VK_FORMAT_R16G16B16A16_SFLOAT, &tp);
        if (!(ip.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT) || !(op.optimalTilingFeatures & VK_FORMAT_FEATURE_BLIT_DST_BIT) || !(d->usage & VK_IMAGE_USAGE_TRANSFER_DST_BIT)
            || (tp.optimalTilingFeatures & (VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT | VK_FORMAT_FEATURE_BLIT_SRC_BIT)) != (VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT | VK_FORMAT_FEATURE_BLIT_SRC_BIT)) {
            RED_ONCE(129, "upscaler replacement: the GPU cannot filter format %d, blit to format %d or store and blit RGBA16F: the network runs", s->fmt, d->fmt); return 0; }
        if (!upsq_init() || !upsq_tmp(d->w, d->h)) return 0;
    }
    VkDescriptorSet set = upsq_set(siv, div ? div : g_upsq_tmp.iv); VkCommandBuffer c = cb(); if (!set || !c) return 0;
    uint32_t pc[3] = {d->w, d->h, (uint32_t)plain};
    cb_barrier();
    vkCmdBindPipeline(c, VK_PIPELINE_BIND_POINT_COMPUTE, div ? g_upsq_dp : g_upsq_p);
    vkCmdBindDescriptorSets(c, VK_PIPELINE_BIND_POINT_COMPUTE, g_upsq_pl, 0, 1, &set, 0, NULL);
    vkCmdPushConstants(c, g_upsq_pl, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc, pc);
    vkCmdDispatch(c, (d->w + 7) / 8, (d->h + 7) / 8, 1);
    cb_barrier();   // (direct: the output's writes before what reads it next; else the intermediate's before the blit)
    if (!div) {
        VkImageBlit bl = {{VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {{0, 0, 0}, {(int32_t)d->w, (int32_t)d->h, 1}}, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {{0, 0, 0}, {(int32_t)d->w, (int32_t)d->h, 1}}};
        vkCmdBlitImage(c, g_upsq_tmp.img, VK_IMAGE_LAYOUT_GENERAL, d->img, VK_IMAGE_LAYOUT_GENERAL, 1, &bl, VK_FILTER_NEAREST);
        cb_barrier();
    }
    bf_reset();   // the next draw or dispatch binds its own state again (a compute pipeline and push constants through another layout)
    crumb('c', div ? "upscale_square_direct" : "upscale_square", "", (d->w + 7) / 8, (d->h + 7) / 8);
    // which way it went, said once for each (a later output of another format can take the other)
    static int told_direct, told_blit;
    if (div && !told_direct) { told_direct = 1;
        LOG("[vk] upscaler replacement: the scale writes the network's output s%llu %ux%u (vk%d) directly through a storage view: no RGBA16F intermediate, no blit (DM_VK_UPSQ_DIRECT=0: through them)",
            (unsigned long long)d->serial, d->w, d->h, d->fmt); }
    if (!div && !told_blit) { told_blit = 1;
        LOG("[vk] upscaler replacement: the scale goes through an RGBA16F intermediate and a blit into the network's output s%llu %ux%u (vk%d): not written directly, %s",
            (unsigned long long)d->serial, d->w, d->h, d->fmt, why); }
    if (g_upsq_n++ < 4) LOG("[vk] upscaler network %s replaced (%s): s%llu %ux%u (vk%d) scaled to s%llu %ux%u (vk%d) by a bilinear filter%s, %s", sh->key,
                            sh->upsq == 1 ? "listed" : "by its interface", (unsigned long long)s->serial, s->w, s->h, s->fmt, (unsigned long long)d->serial, d->w, d->h, d->fmt,
                            plain == 2 ? " and an sRGB decode" : plain ? " (colour as it is)" : " and a signed square", div ? "written directly" : "through an intermediate and a blit");
    return 1;
}
