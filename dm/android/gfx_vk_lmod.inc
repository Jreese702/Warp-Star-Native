// ---------------- Shader modules made when a pipeline needs them (VK_EXT_shader_module_identifier) ----------------
// Samsung's Xclipse 950 driver does a compile's work in vkCreateShaderModule: 0.8-0.9 ms a module against about 0.1 on the Adreno 830, and its pipeline cache does
// not keep that work. Brilliant Diamond's 8,844 modules took 6-10 s of every start on a Galaxy Z Flip 7 (its first frame at 10-12 s, 3-4 on the Pad 3), while its
// 2,982 pipelines came out of the cache in 0.2-0.4 s. With VK_EXT_shader_module_identifier (and pipeline creation cache control) a module is only its identifier,
// a hash of its code (0.005 ms there), until a pipeline needs it: a pipeline is asked for from the identifiers first, with
// VK_PIPELINE_CREATE_FAIL_ON_PIPELINE_COMPILE_REQUIRED_BIT, which the driver's cache serves (2 ms) or answers VK_PIPELINE_COMPILE_REQUIRED (0.02 ms). Only then are
// its modules made, from the files again through the same rewrites, and the pipeline compiled as before. The SPIR-V is not kept meanwhile (Brilliant Diamond's
// modules are about 28 KB each). Without the extension, or with DM_VK_MODULE_ID=0 (env.txt), every module is made at once, as before
typedef struct { uint32_t set; int n; uint16_t b[SPV_BILIN_MAX]; } lm_bl;   // a fragment shader's samples of these bindings filtered by the shader (spv_bilin.h; n 0: none)
typedef struct lmod { _Atomic(VkShaderModule) m; uint32_t miss, idn, rsg; int alpha, tff; uint64_t e5; lm_bl bl; const spv_bmap *bm; uint8_t fam; const lm_hp *hp; uint8_t id[VK_MAX_SHADER_MODULE_IDENTIFIER_SIZE_EXT]; char path[]; } lmod;   // miss: ps_variant's (0: the file as it is); fam: a list kernel family shader's (t_lm_fam, which lm_module sets from it, so the module is made again as it was first); hp: its shader's arrays read through the pools (t_lm_hp, the same way: the vshader's, which outlives the module); alpha: spv_alpha.h's test added to the code; tff: 1 the vertex shader wrapped for the fragment-stage capture (spv_tffrag.h), 2 the vertex shader made a fragment shader over points (spv_vsfrag.h), 3 the vertex shader without its memory writes (spv_nostore.h), 4 both 1 and 3; bl: spv_bilin's bindings (gfx_vk_bilin.inc ps_bl_mod)
static _Atomic uint64_t g_lm_ids, g_lm_hit, g_lm_miss;   // modules known by their identifier; pipelines the driver's cache gave for identifiers; pipelines that needed modules after all
static __thread int t_pool_info;   // what spv_pool did to the modules lm_code made since sh_get cleared it
static __thread int t_harr_info;   // what spv_harr did to them (SPV_HARR_SHRUNK, SPV_HARR_FAIL), the same way
static __thread const lm_hp *t_lm_hp;   // the texture arrays the module lm_code is making reads through the pools (vshader hp; sh_load and the variants' makers set it, lm_module from the lmod's hp)
static __thread int t_hp_info;   // what spv_hpool did to the modules lm_code made since sh_load cleared it (SPV_HPOOL_DONE, SPV_HPOOL_FAIL)
// The module's code as it is made (to free): the file, a vertex or fragment shader's attribute arrays split (spv_inarr); a fragment shader variant's unwritten inputs made constants (spv_drop_inputs), else the vertex pipeline's
// storage made read-only where the GPU needs it (spv_readonly); then physical pointers through the pools' array where the driver refuses them (gm_np_code), texture arrays whose handles are in a uniform buffer through the pools (spv_fit_hpool), the pool set (spv_pool_fit), arrays longer than stage_set writes (spv_fit_harr), a kernel's warp as its workgroup (spv_fit_wg32), the subgroup rewrites (spv_fit), shared memory fences (spv_fit_shfence) and, last, the set's binding numbers compacted (spv_bind.h). first: the module's first
// making, which tells *b0, logs and dumps (made again for a pipeline, it says nothing new)
static uint32_t *lm_code(const char *path, uint32_t miss, int alpha, int tff, uint64_t e5, const lm_bl *bl, const spv_bmap *bm, int first, int *b0, size_t *onw) {
    size_t n = 0; uint32_t *code = spv_read(path, &n); if (!code) return NULL;
    t_wide_rsg = 0;
    uint32_t *ia = NULL; size_t ian = spv_fit_inarr(code, n, path, &ia); if (ian) { free(code); code = ia; n = ian; }   // first: a shader's attribute arrays become an input per location, which spv_drop_inputs can then drop one by one
    if (tff == 2) {   // the vertex shader as a fragment shader (spv_vsfrag.h), after the attribute split and before the rewrites below, so the rewrites below see a fragment shader: spv_readonly, spv_fit_vsinit and spv_fit_precise leave it alone
        size_t cap = n + 3 * 32 + 64, k = 0; uint32_t *o = malloc(cap * 4), *s = malloc(2 * (size_t)code[3] * 4); spv_vsf_io io;
        if (o && s) k = spv_vsf_fs(code, n, s, o, cap, &io);
        free(s); free(code);
        if (!k) { free(o); if (first) LOG("[RED] [vk] %s: an input that is neither a vertex attribute nor a built-in a fragment shader can be handed, so its memory writes cannot run in the fragment stage", path); return NULL; }
        code = o; n = k;
        const char *d = getenv("DM_DUMP_DIR");   // for spirv-val
        if (first && d) { char q[700]; mkdir(d, 0777); const char *b = strrchr(path, '/'); snprintf(q, sizeof q, "%s/vsf_%.16s.fs.spv", d, b ? b + 1 : path); FILE *f = fopen(q, "wb"); if (f) { fwrite(code, 4, n, f); fclose(f); } }
    }
    if (tff == 1 || tff == 4) {   // first, so the rewrites below see the wrapper as any other code
        size_t cap = n + 400, k = 0; uint32_t *o = malloc(cap * 4);
        if (o) k = spv_tff_vs(code, n, o, cap);
        free(code);
        if (!k) { free(o); if (first) LOG("[RED] [vk] %s: no vec4 position to place, so its transform feedback cannot be captured in the fragment stage", path); return NULL; }
        code = o; n = k;
        const char *d = getenv("DM_DUMP_DIR");   // for spirv-val
        if (first && d) { char q[700]; mkdir(d, 0777); const char *b = strrchr(path, '/'); snprintf(q, sizeof q, "%s/tff_%.16s.vs.spv", d, b ? b + 1 : path); FILE *f = fopen(q, "wb"); if (f) { fwrite(code, 4, n, f); fclose(f); } }
    }
    if (e5) {   // a compute variant whose storage images at these bindings are E5B9G9R9 textures bound through R32_UINT views (spv_e5.h): RGB9E5 packed and unpacked by the shader
        uint32_t *s = malloc(5 * (size_t)code[3] * 4), *o = NULL; size_t need = 0, k = 0; int what = 0;
        if (s) { spv_e5(code, n, e5, s, NULL, 0, &need, &what); if (need && (o = malloc(need * 4))) k = spv_e5(code, n, e5, s, o, need, &need, &what); }
        free(s); free(code);
        if (!k) { free(o); if (first) LOG("[RED] [vk] %s: its storage image at binding mask %#llx is an E5B9G9R9 texture, and spv_e5 cannot rewrite the shader for it (%s): its dispatches are skipped", path, (unsigned long long)e5, what == SPV_E5_KEPT ? "another use of the image" : "no such image"); return NULL; }
        code = o; n = k;
        if (first) LOG("[vk] %s: its storage images at binding mask %#llx are E5B9G9R9 textures: stored through R32_UINT views, RGB9E5 packed by the shader (spv_e5)", path, (unsigned long long)e5);
    }
    if (miss) {
        size_t on = 0; uint32_t *v = spv_drop_inputs(code, n, miss, &on); free(code); if (!v) return NULL; code = v; n = on;
        const char *d = getenv("DM_DUMP_DIR");   // for spirv-val
        if (first && d) { char q[700]; mkdir(d, 0777); const char *b = strrchr(path, '/'); snprintf(q, sizeof q, "%s/var_%.16s_%x.spv", d, b ? b + 1 : path, miss); FILE *f = fopen(q, "wb"); if (f) { fwrite(code, 4, n, f); fclose(f); } }
    } else {
        if (b0) *b0 |= spv_b0_used(code, n);
        if (tff == 3 || tff == 4) {   // its writes made by its fragment form first (gfx_vk_draw.inc vsw_pre): the draw's own module without them, as a GPU without vertex-stage stores takes it
            uint32_t *s = malloc(2 * (size_t)code[3] * 4), *o = malloc(n * 4); size_t on = 0; int dr = 0;
            if (s && o) on = spv_nostore(code, n, s, o, n, &dr);
            if (on) { free(code); code = o; n = on; o = NULL; } else if (first) LOG("[RED] [vk] %s: its memory writes cannot be taken out (an atomic on an image texel or an atomic flag): its rasterized draws keep them", path);
            free(s); free(o);
        }
        if (!g_vk_feat.vertexPipelineStoresAndAtomics) {   // the Mali-G76: the vertex pipeline's storage resources must be NonWritable (spv_readonly.h)
            size_t cap = n + 3 * (size_t)code[3], on = 0; int wr = 0;
            uint32_t *s = malloc(2 * (size_t)code[3] * 4), *o = malloc(cap * 4);
            if (s && o && (on = spv_readonly(code, n, s, o, cap, &wr))) { free(code); code = o; n = on; o = NULL; }
            if (wr && first) LOG("[RED] [vk] %s writes %d storage resource(s) from the vertex pipeline: the GPU has no vertexPipelineStoresAndAtomics, the driver may refuse it", path, wr);
            free(s); free(o);
        }
    }
    uint32_t *nph = NULL; size_t nphn = spv_fit_nophys(code, n, path, &nph); if (nphn) { free(code); code = nph; n = nphn; }   // raw memory off: no physical pointer read (spv_nophys.h)
    uint32_t *gp = NULL; size_t gpn = spv_fit_gmpage(code, n, path, &gp); if (gpn) { free(code); code = gp; n = gpn; }   // raw memory helpers read the page map before they search (spv_gmpage.h)
    uint32_t *gc = NULL; size_t gcn = spv_fit_gmcache(code, n, path, &gc); if (gcn) { free(code); code = gc; n = gcn; }   // raw memory helpers' last entry kept in private words (spv_gmcache.h)
    uint32_t *np = NULL; size_t npn = gm_np_code(code, n, path, first, &np); if (npn) { free(code); code = np; n = npn; }   // raw memory without physical pointers (spv_noptr.h)
    uint32_t *vi = NULL; size_t vn = spv_fit_vsinit(code, n, path, &vi); if (vn) { free(code); code = vi; n = vn; }   // vertex outputs start as (0,0,0,1)
    { int hpf = 0; uint32_t *hq = NULL; size_t hqn = spv_fit_hpool(code, n, path, first, &hq, &hpf); if (hqn) { free(code); code = hq; n = hqn; }   // texture arrays read through the pools by ID (spv_hpool.h), which spv_pool then moves into the pool set
      if (hpf) { free(code); return NULL; } }   // no module: its layout lacks those arrays (sh_load loads the shader again without, hpoff; a later variant is not made)
    uint32_t *pf = NULL; size_t pn = spv_pool_fit(code, n, path, &pf); if (pn) { free(code); code = pf; n = pn; }   // the texture pool by ID moved into the pool set
    uint32_t *ha = NULL; size_t hn = spv_fit_harr(code, n, path, &ha); if (hn) { free(code); code = ha; n = hn; }   // arrays past what stage_set writes shortened to it
    uint32_t *wg = NULL; size_t wgn = spv_fit_wg32(code, n, path, &wg); if (wgn) { free(code); code = wg; n = wgn; }   // a task / mesh kernel's warp as its workgroup (spv_wg32.h)
    uint32_t *wa = NULL; size_t wan = spv_fit_wagg(code, n, path, &wa); if (wan) { free(code); code = wa; n = wan; }   // before the subgroup rewrites: a warp's 32-shuffle trees made clustered reductions (spv_wagg.h)
    uint32_t *fit = NULL; size_t fn = spv_fit(code, n, path, &fit); if (fn) { free(code); code = fit; n = fn; }
    uint32_t *fs = NULL; size_t fsn = spv_fit_fsum(code, n, path, &fs); if (fsn) { free(code); code = fs; n = fsn; }   // after the subgroup rewrites: float atomic adds summed across the subgroup (spv_fsum.h)
    uint32_t *tl = NULL; size_t tln = spv_fit_tlocal(code, n, path, &tl); if (tln) { free(code); code = tl; n = tln; }   // shared memory used as per-invocation slots made Private (spv_tlocal.h), before spv_tgspill
    uint32_t *sf = NULL; size_t sfn = spv_fit_shfence(code, n, path, &sf); if (sfn) { free(code); code = sf; n = sfn; }   // shared memory loads after a store fenced (spv_shfence.h, DM_SPV_SHFENCE): after spv_tlocal (its private slots need none), before spv_loopcap (its counters are Function words, the fences go where they would without it) and spv_tgspill (it widens them with the barriers)
    uint32_t *lc = NULL; size_t lcn = spv_fit_loopcap(code, n, path, &lc); if (lcn) { free(code); code = lc; n = lcn; }   // compute loops capped (spv_loopcap.h, DM_SPV_LOOPCAP)
    uint32_t *us = NULL; size_t usn = spv_fit_u16(code, n, path, &us); if (usn) { free(code); code = us; n = usn; }   // 16-bit storage-buffer stores made 16-bit stores (spv_u16.h), before spv_bind numbers the view's binding with the buffer's
    t_wg32 = 0;
    uint32_t *ly = NULL; size_t ln = spv_fit_layer(code, n, path, &ly); if (ln) { free(code); code = ly; n = ln; }
    uint32_t *lb = NULL; size_t lbn = tff == 1 || tff == 2 || tff == 4 || alpha ? 0 : spv_fit_lbase(code, n, path, &lb); if (lbn) { free(code); code = lb; n = lbn; }   // the layer less or plus a base (not in the capture's wrapper, nor beside the alpha test's push constant)
    uint32_t *ts = NULL; size_t tn = spv_fit_tgs(code, n, path, &ts); if (tn) { free(code); code = ts; n = tn; }   // shared memory past the GPU's limit (spv_tgspill)
    uint32_t *lt = NULL; size_t ltn = spv_fit_loopcount(code, n, path, &lt); if (ltn) { free(code); code = lt; n = ltn; }   // compute loops counting their trips (spv_loopcount.h, DM_SPV_LOOPCOUNT): after the caps, and after the compute rewrites, which so see the module as without it
    uint32_t *pr = NULL; size_t prn = spv_fit_precise(code, n, path, &pr); if (prn) { free(code); code = pr; n = prn; }   // FMUL and FADD unfused where vertices are placed
    uint32_t *rx = NULL; size_t rxn = spv_fit_relax(code, n, path, tff, &rx); if (rxn) { free(code); code = rx; n = rxn; }   // the listed fragment shaders' arithmetic mediump (DM_SPV_RELAX_FS; off: nothing)
    if (alpha) {   // NVN's alpha test, run in a wrapper entry point (spv_alpha.h); a shader it does not apply to is no module
        size_t cap = n + 256; uint32_t *o = malloc(cap * 4), fn_id = 0;
        size_t on = o ? spv_alpha(code, n, o, cap, &fn_id) : 0;
        free(code);
        if (!on) { free(o); if (first) LOG("[RED] [vk] fragment shader %s: an alpha test is set, but the shader has no float vec4 colour 0 to test (an integer target or no such output): the draw keeps the shader as it is", path); return NULL; }
        code = o; n = on;
    }
    if (bm) spv_bind_remap(code, n, bm);   // last, so every rewrite above saw the numbers the file has (spv_bind.h; sh_get gave the layout the same map)
    if (bl && bl->n) {   // after it: the slots' binding numbers are the layout's (sh_get remapped them); a variant only ps_bl_mod asks for, so none is made without its gathers
        size_t need = 0; int left = 0; spv_bilin(code, n, bl->set, bl->b, bl->n, NULL, 0, &need, &left);
        uint32_t *o = need ? malloc(need * 4) : NULL; size_t k = o ? spv_bilin(code, n, bl->set, bl->b, bl->n, o, need, NULL, NULL) : 0;
        free(code); if (!k) { free(o); return NULL; }
        if (left && first) LOG("[RED] [vk] %s: %d sample(s) of its textures this GPU doesn't filter linearly are left nearest (projective, or an operand spv_bilin doesn't take)", path, left);
        code = o; n = k;
    }
    *onw = n; return code;
}
static VkShaderModule lm_create(const uint32_t *code, size_t nw, const char *what) {
    VkShaderModule m = VK_NULL_HANDLE; VkShaderModuleCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = nw * 4, .pCode = code};
    uint64_t t0 = clock_gettime_nsec_np(CLOCK_MONOTONIC);
    if (vkCreateShaderModule(g_vk.dev, &ci, NULL, &m) != VK_SUCCESS) { LOG("[RED] [vk] shader module %s refused by the driver", what); m = VK_NULL_HANDLE; }
    atomic_fetch_add(&g_mod_ns, clock_gettime_nsec_np(CLOCK_MONOTONIC) - t0); atomic_fetch_add(&g_mod_made, 1);
    return m;
}
// ---- The rewrites' results kept across starts (DM_LMCACHE, 12-15) ----
// With module identifiers a module is only the identifier of its rewritten code until a pipeline needs it, but every start ran all of lm_code's rewrites again to get
// that identifier: Kirby Air Riders' 8,000 shaders took the start-up lists 42 s of CPU on the AYN Thor (lm_code and the spv_* passes nearly all of it), 29 to 91 s of
// wall time, often into the first City Trial. A file beside the pipeline cache (<DM_PIPELINE_CACHE>.lmc1) keeps, per module, the identifier and what the rewrites told
// the shader's loading (the support buffer bit, t_wide_rsg, t_wg32 and the pool, array, layer-base and hpool info bits). The key: the file (path, size, mtime), every
// argument of lm_code (the binding map and the pool arrays by content), the pool set's size, the subgroup size and stages; the file's header: the driver's pipeline cache
// UUID and version, this build, and every DM_ setting that can change a module (lmc_other). Not used with DM_SPV_LOOPCOUNT (it hands out counters) or without
// identifiers. DM_LMCACHE=0 off, 1 on, 2 verify: every hit made again and compared (a [RED] line for each difference)
static uint32_t pool_key_n(void);   // gfx_vk_pool.inc: the pool set's size once decided, else 0
typedef struct { uint8_t idn, b0; uint8_t id[VK_MAX_SHADER_MODULE_IDENTIFIER_SIZE_EXT]; uint32_t rsg; int32_t wg32, pool, harr, hp, lbase; } lmc_val;
typedef struct { uint64_t k0, k1; lmc_val v; } lmc_rec;
enum { LMC_BITS = 15 };
static lmc_rec *g_lmc; static int g_lmc_n, g_lmc_on = -1; static FILE *g_lmc_f; static pthread_mutex_t g_lmc_mu = PTHREAD_MUTEX_INITIALIZER;
static _Atomic uint64_t g_lmc_hit, g_lmc_miss, g_lmc_bad;
static uint64_t lmc_fnv(const void *p, size_t n, uint64_t h) { const uint8_t *b = p; for (size_t i = 0; i < n; i++) h = (h ^ b[i]) * 0x100000001b3ull; return h; }
// The settings that change no module this cache keeps: the lower screen's (DM_BOT_*: its variants go from lm_code straight to a module, bot_fc_mod, never through lm_new_x) and
// a few that are not the replay's. In the label they threw every record away at each change of the lower screen or of a test's setting: Kirby Air Riders then rewrote its
// shaders again as the next area loaded on Road Trip's road (12-24)
static int lmc_other(const char *e) {
    static const char *const no[] = {"DM_LMCACHE", "DM_BOT_", "DM_RUMBLE=", "DM_MAP_POPULATE=", "DM_VK_PROG_PREFETCH="};
    for (size_t i = 0; i < sizeof no / sizeof *no; i++) if (!strncmp(e, no[i], strlen(no[i]))) return 1;
    return 0;
}
static void lmc_salt(uint8_t out[16]) {
    uint64_t a = 0xcbf29ce484222325ull, b = 0x84222325cbf29ce4ull;
    a = lmc_fnv(g_vk.props.pipelineCacheUUID, VK_UUID_SIZE, a); b = lmc_fnv(&g_vk.props.driverVersion, 4, b);
    static const char build[] = __DATE__ " " __TIME__; a = lmc_fnv(build, sizeof build, a); b = lmc_fnv(build, sizeof build, b ^ 1);
    extern char **environ;
    for (char **e = environ; e && *e; e++) if (!strncmp(*e, "DM_", 3) && !lmc_other(*e)) { size_t n = strlen(*e) + 1; a ^= lmc_fnv(*e, n, 0xcbf29ce484222325ull); b ^= lmc_fnv(*e, n, 0x1234567887654321ull); }   // order-free
    memcpy(out, &a, 8); memcpy(out + 8, &b, 8);
}
static lmc_rec *lmc_slot(uint64_t k0, uint64_t k1) {   // under g_lmc_mu: the record of the key, or the empty slot for it
    for (uint32_t i = (uint32_t)k0 & ((1u << LMC_BITS) - 1);; i = (i + 1) & ((1u << LMC_BITS) - 1)) { lmc_rec *r = &g_lmc[i]; if ((!r->k0 && !r->k1) || (r->k0 == k0 && r->k1 == k1)) return r; }
}
static int lmc_on(void) {   // under g_lmc_mu
    if (g_lmc_on >= 0) return g_lmc_on;
    const char *e = getenv("DM_LMCACHE"), *c = getenv("DM_PIPELINE_CACHE"); g_lmc_on = e && *e ? atoi(e) : 0;
    if (!g_smid || !c || lcnt_on()) g_lmc_on = 0;   // (DM_DUMP_DIR, which the Android front end always sets: a hit writes no spirv-val copy of a variant, which only a miss needs)
    if (!g_lmc_on) return 0;
    if (!(g_lmc = calloc(1u << LMC_BITS, sizeof *g_lmc))) return g_lmc_on = 0;
    char p[700]; snprintf(p, sizeof p, "%s.lmc1", c); uint8_t salt[16], head[16]; lmc_salt(salt);
    FILE *f = fopen(p, "rb"); int kept = 0, stale = 0;
    if (f) { if (fread(head, 16, 1, f) == 1 && !memcmp(head, salt, 16)) { lmc_rec r; while (fread(&r, sizeof r, 1, f) == 1) if ((r.k0 || r.k1) && g_lmc_n < (3 << LMC_BITS) / 4) { lmc_rec *q = lmc_slot(r.k0, r.k1); if (!q->k0 && !q->k1) g_lmc_n++; *q = r; kept++; } }
             else stale = 1; fclose(f); }
    g_lmc_f = fopen(p, stale || !kept ? "wb" : "ab"); if (g_lmc_f && (stale || !kept)) fwrite(salt, 16, 1, g_lmc_f);
    LOG("[vk] rewritten modules' identifiers kept across starts (DM_LMCACHE=%d): %d read from %s%s", g_lmc_on, kept, p, stale ? " (made by another build, driver or setting: started again)" : "");
    return g_lmc_on;
}
static int lmc_key(const char *path, uint32_t miss, int alpha, int tff, uint64_t e5, const lm_bl *bl, const spv_bmap *bm, uint64_t *k0, uint64_t *k1) {
    struct stat st; if (stat(path, &st)) return 0;
    uint64_t a = 0xcbf29ce484222325ull, b = 0x9e3779b97f4a7c15ull;
#define LMC_ADD(p, n) do { a = lmc_fnv((p), (n), a); b = lmc_fnv((p), (n), b); } while (0)
    LMC_ADD(path, strlen(path)); int64_t sz = st.st_size, mt = (int64_t)st.st_mtim.tv_sec * 1000000000 + st.st_mtim.tv_nsec; LMC_ADD(&sz, 8); LMC_ADD(&mt, 8);
    LMC_ADD(&miss, 4); LMC_ADD(&alpha, 4); LMC_ADD(&tff, 4); LMC_ADD(&e5, 8);
    int nb = bl ? bl->n : 0; LMC_ADD(&nb, 4); if (nb) { LMC_ADD(&bl->set, 4); LMC_ADD(bl->b, (size_t)nb * sizeof bl->b[0]); }
    uint32_t nm = bm ? bm->n : 0xffffffffu; LMC_ADD(&nm, 4); if (bm && bm->n <= SPV_BIND_MAX) { LMC_ADD(bm->from, bm->n * 4); LMC_ADD(bm->to, bm->n * 4); }
    LMC_ADD(&t_lm_fam, 1);
    int nh = t_lm_hp ? t_lm_hp->n : -1; LMC_ADD(&nh, 4); if (nh > 0) LMC_ADD(t_lm_hp->a, (size_t)nh * sizeof t_lm_hp->a[0]);
    uint32_t pn = pool_key_n(); LMC_ADD(&pn, 4); LMC_ADD(&g_sg_size, 4); LMC_ADD(&g_sg_stages, 4);
#undef LMC_ADD
    *k0 = a | 1; *k1 = b; return 1;
}
// The module of a .spv file (and a fragment shader's variant): its identifier where the GPU takes identifiers, else made now. NULL: no file, or the driver refused it
static lmod *lm_new_x(const char *path, uint32_t miss, int alpha, int tff, uint64_t e5, const lm_bl *bl, const spv_bmap *bm, int *b0) {
    // DM_LMCACHE: the identifier and the rewrites' reports from an earlier start, without the rewrites
    uint64_t k0 = 0, k1 = 0; int lmc = 0; lmc_rec *hit = NULL; lmc_val hv;
    pthread_mutex_lock(&g_lmc_mu); lmc = lmc_on(); pthread_mutex_unlock(&g_lmc_mu);
    if (lmc && lmc_key(path, miss, alpha, tff, e5, bl, bm, &k0, &k1)) { pthread_mutex_lock(&g_lmc_mu); lmc_rec *r = lmc_slot(k0, k1); if (r->k0 == k0 && r->k1 == k1) { hv = r->v; hit = r; } pthread_mutex_unlock(&g_lmc_mu); }
    else lmc = 0;
    if (hit && lmc == 1) {
        size_t pl = strlen(path) + 1; lmod *l = calloc(1, sizeof *l + pl); if (!l) return NULL;
        if (b0 && !miss) *b0 |= hv.b0; t_wide_rsg = hv.rsg; t_wg32 = hv.wg32; t_pool_info |= hv.pool; t_harr_info |= hv.harr; t_hp_info |= hv.hp; t_lbase_info |= hv.lbase;
        memcpy(l->path, path, pl); l->rsg = hv.rsg; l->miss = miss; l->alpha = alpha; l->tff = tff; l->e5 = e5; if (bl) l->bl = *bl; l->bm = bm; l->fam = t_lm_fam; l->hp = t_lm_hp;
        l->idn = hv.idn; memcpy(l->id, hv.id, hv.idn); atomic_fetch_add(&g_lm_ids, 1); atomic_fetch_add(&g_lmc_hit, 1);
        return l;
    }
    int sp = t_pool_info, sh = t_harr_info, shp = t_hp_info, slb = t_lbase_info, lb0 = 0;
    if (lmc) { t_pool_info = t_harr_info = t_hp_info = t_lbase_info = 0; }
    size_t n = 0; uint32_t *code = lm_code(path, miss, alpha, tff, e5, bl, bm, 1, lmc ? &lb0 : b0, &n);
    lmc_val nv; memset(&nv, 0, sizeof nv);
    if (lmc) { nv.b0 = (uint8_t)lb0; nv.rsg = t_wide_rsg; nv.wg32 = t_wg32; nv.pool = t_pool_info; nv.harr = t_harr_info; nv.hp = t_hp_info; nv.lbase = t_lbase_info;
               t_pool_info |= sp; t_harr_info |= sh; t_hp_info |= shp; t_lbase_info |= slb; if (b0 && !miss) *b0 |= lb0; }
    if (!code) return NULL;
    size_t pl = strlen(path) + 1; lmod *l = calloc(1, sizeof *l + pl); if (!l) { free(code); return NULL; }
    memcpy(l->path, path, pl); l->rsg = t_wide_rsg; l->miss = miss; l->alpha = alpha; l->tff = tff; l->e5 = e5; if (bl) l->bl = *bl; l->bm = bm; l->fam = t_lm_fam; l->hp = t_lm_hp;
    if (g_smid) {
        VkShaderModuleCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = n * 4, .pCode = code};
        VkShaderModuleIdentifierEXT id = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_IDENTIFIER_EXT};
        g_smid(g_vk.dev, &ci, &id);
        l->idn = id.identifierSize < sizeof l->id ? id.identifierSize : (uint32_t)sizeof l->id; memcpy(l->id, id.identifier, l->idn);
        if (l->idn) atomic_fetch_add(&g_lm_ids, 1);
        if (lmc && l->idn) {
            nv.idn = (uint8_t)l->idn; memcpy(nv.id, l->id, l->idn);
            pthread_mutex_lock(&g_lmc_mu);
            if (hit) {   // verify (DM_LMCACHE=2)
                if (memcmp(&hv, &nv, sizeof nv)) { atomic_fetch_add(&g_lmc_bad, 1); static _Atomic int nl; if (atomic_fetch_add(&nl, 1) < 16)
                    LOG("[RED] [vk] DM_LMCACHE verify: %s (miss %#x, tff %d) differs from the kept one: id %s, b0 %d/%d, rsg %u/%u, wg32 %d/%d, pool %#x/%#x, harr %#x/%#x, hp %#x/%#x, lbase %#x/%#x",
                        path, miss, tff, hv.idn == nv.idn && !memcmp(hv.id, nv.id, nv.idn) ? "same" : "DIFFERENT", hv.b0, nv.b0, hv.rsg, nv.rsg, hv.wg32, nv.wg32, hv.pool, nv.pool, hv.harr, nv.harr, hv.hp, nv.hp, hv.lbase, nv.lbase); }
                else atomic_fetch_add(&g_lmc_hit, 1);
            } else if (g_lmc_n < (3 << LMC_BITS) / 4) {
                lmc_rec *r = lmc_slot(k0, k1); if (!r->k0 && !r->k1) { r->k0 = k0; r->k1 = k1; r->v = nv; g_lmc_n++; if (g_lmc_f) { fwrite(r, sizeof *r, 1, g_lmc_f); fflush(g_lmc_f); } }
                atomic_fetch_add(&g_lmc_miss, 1);
            }
            pthread_mutex_unlock(&g_lmc_mu);
        }
    }
    if (!l->idn) { VkShaderModule m = lm_create(code, n, path); if (!m) { free(code); free(l); return NULL; } atomic_store(&l->m, m); }
    free(code); return l;
}
static lmod *lm_new_e(const char *path, uint32_t miss, int alpha, uint64_t e5, const spv_bmap *bm, int *b0) { return lm_new_x(path, miss, alpha, 0, e5, NULL, bm, b0); }
static lmod *lm_new_a(const char *path, uint32_t miss, int alpha, const spv_bmap *bm, int *b0) { return lm_new_e(path, miss, alpha, 0, bm, b0); }
static lmod *lm_new_t(const char *path, const spv_bmap *bm, int *b0) { return lm_new_x(path, 0, 0, 1, 0, NULL, bm, b0); }   // the vertex shader wrapped for the fragment-stage capture
static lmod *lm_new_vsf(const char *path, const spv_bmap *bm, int *b0) { return lm_new_x(path, 0, 0, 2, 0, NULL, bm, b0); }   // the vertex shader made a fragment shader (spv_vsfrag.h)
static lmod *lm_new_nost(const char *path, const spv_bmap *bm, int *b0) { return lm_new_x(path, 0, 0, 3, 0, NULL, bm, b0); }   // the vertex shader without its memory writes (spv_nostore.h)
static lmod *lm_new_tn(const char *path, const spv_bmap *bm, int *b0) { return lm_new_x(path, 0, 0, 4, 0, NULL, bm, b0); }   // the fragment-stage capture's wrapper, without the shader's memory writes
static lmod *lm_new_b(const char *path, uint32_t miss, int alpha, uint32_t set, const uint16_t *b, int nb, const spv_bmap *bm) {   // a fragment shader's samples of bindings b filtered by it (spv_bilin.h)
    lm_bl bl; memset(&bl, 0, sizeof bl); bl.set = set; bl.n = nb < SPV_BILIN_MAX ? nb : SPV_BILIN_MAX; for (int i = 0; i < bl.n; i++) bl.b[i] = b[i];
    return lm_new_x(path, miss, alpha, 0, 0, &bl, bm, NULL); }
// A module whose code exists only in memory (the capture's fragment shader, spv_tffrag.h), made now: no file to make it again from. what names it in logs
static lmod *lm_gen(const uint32_t *code, size_t nw, const char *what) {
    size_t pl = strlen(what) + 1; lmod *l = calloc(1, sizeof *l + pl); if (!l) return NULL;
    memcpy(l->path, what, pl);
    VkShaderModule m = lm_create(code, nw, what); if (!m) { free(l); return NULL; }
    atomic_store(&l->m, m); return l;
}
static lmod *lm_new(const char *path, uint32_t miss, const spv_bmap *bm, int *b0) { return lm_new_a(path, miss, 0, bm, b0); }
static VkShaderModule lm_module(lmod *l) {   // the module itself, made now when it was its identifier only; VK_NULL_HANDLE: the driver refused it
    VkShaderModule m = atomic_load(&l->m); if (m) return m;
    uint8_t fam0 = t_lm_fam; t_lm_fam = l->fam;   // made as lm_new_x made it (DM_SPV_SHFENCE=family), on whichever thread
    const lm_hp *hp0 = t_lm_hp; t_lm_hp = l->hp;   // and with the same arrays read through the pools (DM_VK_HARR_POOL)
    size_t n = 0; uint32_t *code = lm_code(l->path, l->miss, l->alpha, l->tff, l->e5, l->bl.n ? &l->bl : NULL, l->bm, 0, NULL, &n); t_lm_fam = fam0; t_lm_hp = hp0; if (!code) return VK_NULL_HANDLE;
    VkShaderModule made = lm_create(code, n, l->path); free(code); if (!made) return VK_NULL_HANDLE;
    VkShaderModule none = VK_NULL_HANDLE;
    if (!atomic_compare_exchange_strong(&l->m, &none, made)) { vkDestroyShaderModule(g_vk.dev, made, NULL); return none; }   // another thread's pipeline made it meanwhile
    return made;
}
static __thread uint64_t t_lm_big, t_lm_mem;   // the largest pipeline object the driver made in this thread's last lm_pipeline, and all it made (the memory report; gfx_vk_pheavy.inc)
static void lm_pstats(VkPipeline p, lmod *const *lms, uint32_t ns) {   // DM_VK_PIPE_STATS: the pipeline's statistics, named by its shaders' files
    if (!g_ps_on) return;
    char w[200]; size_t n = 0; w[0] = 0;
    for (uint32_t i = 0; i < ns && i < 5 && n < sizeof w; i++) { const char *b = strrchr(lms[i]->path, '/'); n += (size_t)snprintf(w + n, sizeof w - n, "%s%s", i ? " + " : "", b ? b + 1 : lms[i]->path); }
    ps_report(p, w, t_lm_mem, t_lm_big);
}
// A graphics (gp) or compute (cp) pipeline whose ns stages st name the modules lms: from the identifiers of those not made yet when the driver's cache has the
// pipeline, else with the modules made now. Called with or without the replay's lock, as pipe_make and cpipe_get are
// t_lm_nocache: this thread's builds go past the app's pipeline cache (VK_NULL_HANDLE), so only the driver's own caches keep them: its on-disk shader cache (Mesa's, which
// vk_driver.c turns on for a DM_VK_DRIVER driver) and its per-device one. The compute fill (ck_fill) compiles shaders no session has dispatched yet that way, so they reach
// the disk without growing the cache file every start reads whole into memory
static __thread int t_lm_nocache;
// DM_VK_CS_WAVE=<lanes>:<key>[,<key>...] or <lanes>:all (12-15, off): the listed compute shaders' pipelines require that subgroup size (VK_EXT_subgroup_size_control,
// 64 or 128 on Turnip's Adreno 740, which otherwise picks itself and reports 128). A shader of Maxwell's 32-lane warps is rewritten for any size (spv_wide), so only the
// speed changes: Kirby Air Riders' dc18d866b6690050 (64x4, long branchy loops, 184 dispatches and 103 ms of GPU in a City Trial loading frame) runs its branches per wave.
// A module whose broadcasts need their own size (rsg) keeps it
static uint32_t cs_wave(const char *path) {
    static int init; static uint32_t lanes; static char keys[4096]; static int all;
    if (!__atomic_load_n(&init, __ATOMIC_ACQUIRE)) {
        static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER; pthread_mutex_lock(&mu);
        if (!init) { const char *e = getenv("DM_VK_CS_WAVE"); const char *c = e ? strchr(e, ':') : NULL;
            if (c && g_cs_sgsize) { lanes = (uint32_t)atoi(e); if (lanes != 64 && lanes != 128) lanes = 0; snprintf(keys, sizeof keys, ",%s,", c + 1); all = !strcmp(c + 1, "all");
                if (lanes) LOG("[vk] DM_VK_CS_WAVE: compute shaders %s run in subgroups of %u lanes", all ? "(all)" : c + 1, lanes); }
            else if (e) LOG("[RED] [vk] DM_VK_CS_WAVE=%s not used: %s", e, !c ? "the form is <lanes>:<key>,..." : "the device cannot require a compute subgroup size");
            __atomic_store_n(&init, 1, __ATOMIC_RELEASE); }
        pthread_mutex_unlock(&mu); }
    if (!lanes) return 0;
    if (all) return lanes;
    const char *b = strrchr(path, '/'); b = b ? b + 1 : path; char k[24]; size_t n = strspn(b, "0123456789abcdef"); if (n < 16) return 0;
    snprintf(k, sizeof k, ",%.16s,", b); return strstr(keys, k) ? lanes : 0;
}
static VkPipelineCache lm_pc(void) { return t_lm_nocache ? VK_NULL_HANDLE : pcache(); }
static VkResult lm_pipeline(VkGraphicsPipelineCreateInfo *gp, VkComputePipelineCreateInfo *cp, VkPipelineShaderStageCreateInfo *st, lmod *const *lms, uint32_t ns, VkPipeline *out) {
    VkPipelineShaderStageModuleIdentifierCreateInfoEXT sid[5]; int byid = 0;
    uint32_t rsz = lms[0]->rsg; if (cp && ns == 1 && !rsz) rsz = cs_wave(lms[0]->path);   // DM_VK_CS_WAVE
    VkPipelineShaderStageRequiredSubgroupSizeCreateInfoEXT rq = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_REQUIRED_SUBGROUP_SIZE_CREATE_INFO_EXT, .requiredSubgroupSize = rsz};
    int rs = cp && ns == 1 && rsz;   // a compute module whose constant shuffles are broadcasts for that many lanes (spv_wide.h): the size it was made for
    for (uint32_t i = 0; i < ns && i < 5; i++) {
        st[i].module = atomic_load(&lms[i]->m);
        if (!st[i].module) { sid[i] = (VkPipelineShaderStageModuleIdentifierCreateInfoEXT){.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_MODULE_IDENTIFIER_CREATE_INFO_EXT,
                                                                                         .identifierSize = lms[i]->idn, .pIdentifier = lms[i]->id};
                             st[i].pNext = &sid[i]; byid = 1; }
    }
    if (rs) { rq.pNext = (void *)st[0].pNext; st[0].pNext = &rq; }
    VkPipelineCreateFlags *fl = gp ? &gp->flags : &cp->flags; VkResult pr;
    if (g_ps_on) *fl |= ps_flags();   // DM_VK_PIPE_STATS
    t_mr_pipe = t_mr_pipe_big = 0;   // what the driver makes for it on this thread (the memory report's callback, when asked for)
    if (byid) {
        *fl |= VK_PIPELINE_CREATE_FAIL_ON_PIPELINE_COMPILE_REQUIRED_BIT_EXT;
        pr = gp ? vkCreateGraphicsPipelines(g_vk.dev, lm_pc(), 1, gp, NULL, out) : vkCreateComputePipelines(g_vk.dev, lm_pc(), 1, cp, NULL, out);
        *fl &= ~(VkPipelineCreateFlags)VK_PIPELINE_CREATE_FAIL_ON_PIPELINE_COMPILE_REQUIRED_BIT_EXT;
        if (pr == VK_SUCCESS) { atomic_fetch_add(&g_lm_hit, 1); t_lm_big = t_mr_pipe_big; t_lm_mem = t_mr_pipe; lm_pstats(*out, lms, ns); return pr; }
        // VK_PIPELINE_COMPILE_REQUIRED, the cache's answer for a pipeline it does not have (any other answer is taken as that too): the modules, then a compile
        atomic_fetch_add(&g_lm_miss, 1); *out = VK_NULL_HANDLE;
        for (uint32_t i = 0; i < ns && i < 5; i++) if (!st[i].module) { if (rs && !i) rq.pNext = NULL; else st[i].pNext = NULL; if (!(st[i].module = lm_module(lms[i]))) return VK_ERROR_INITIALIZATION_FAILED; }
    }
    pr = gp ? vkCreateGraphicsPipelines(g_vk.dev, lm_pc(), 1, gp, NULL, out) : vkCreateComputePipelines(g_vk.dev, lm_pc(), 1, cp, NULL, out);
    t_lm_big = t_mr_pipe_big; t_lm_mem = t_mr_pipe;
    if (pr == VK_SUCCESS) lm_pstats(*out, lms, ns);
    return pr;
}
