// ---------------- Loop trip counts (DM_SPV_LOOPCOUNT, a diagnostic; off by default, and nothing is made, rewritten or bound when off) ----------------
// Kirby Air Riders' City Trial on an AYN Thor (Adreno 740, Turnip): rare GPU hangs (kgsl "gpu timeout", gpu_slow's "hang recovery cut it short") in the family of about 7,865
// compute shaders that build and walk lists of 320-byte nodes (storage through c0 words 196, 220, 228 and 232: lc_family), after which a game thread spins forever on a byte the
// cut submission was to write and the match freezes. DM_VK_BC names the dispatch (1927ff971edb3600 in an uncapped 10-minute match), not the loop that ran away, and capping the
// loops (spv_loopcap.h, DM_SPV_LOOPCAP) made the hangs worse. Here the picked shaders' loops only count their trips (spv_loopcount.h: at each power of two and each multiple of
// 4096 trips of one entry of a loop, an atomic max of the count into the loop's counter when it holds less, in guarded blocks of a function the pass adds; no loop's exit
// changes), and the counters are read where the replay already reports a hang: after a submission the hang recovery cut short (gpu_slow) and a lost device (gpu_fault_log).
// A report sets the counters against the host's copy of them (lcnt_snap, taken with the periodic statistics, every 300 frames), so the counts the cut submission left are told
// from the ones earlier dispatches left: first the 8 loops whose counts rose since the copy, then the 4 highest that did not, as
//   [RED] [vk] loop count: <key> loop <site> (function %<id>, header %<label>): <max trips> trips in one invocation (rose from <was> since the copy taken <s> s before | as in the copy ...)
// (site: the loop's OpLoopMerge in the module's order, from 0; the ids are the module's as the rewrites before this pass left it, which keep the file's own: spirv-dis of the
// .spv shows them). The periodic statistics (mtl_mem_stat, once a minute at most) give a count line, with the loops seen running (a count of 1 or more: every loop that ran
// writes 1 at its first trip, so a non-zero number there says the counters work on this GPU and a report after a hang that names nothing can be read), and the top 4 the same
// way once any count passed 65536 (a list holds at most 4,096 nodes, so a walk of more is a runaway). A count is the trips one invocation made in one entry of the loop (the
// shader sets it back to 0 at the loop's merge block), a counter the most any made (never reset), rounded down to a power of two below 4096 and to a multiple of 4096 past it.
// The counters: one host-visible, host-coherent storage buffer of LCNT_SLOTS words made at the first picked shader, each rewritten module a block of its own (as many words as
// its loops, rounded up to minStorageBufferOffsetAlignment), reached through one descriptor set at LCNT_SET: a dynamic storage buffer of SPV_LOOPCOUNT_MAX words whose offset
// each dispatch gives (lcnt_bind). So a module's code holds only its own site numbers, not where its block is, and stays the same from run to run: the driver's pipeline cache
// keeps the rewritten pipelines (a device address baked into the module would differ every run), in a file of its own while the switch is on (pcache: <file>.lcnt, started
// from the normal file, which is left as it is for the runs after). The picked shaders' pipeline layouts take the set (cpipe_make), whether or not their modules were
// rewritten (a set no module uses is never read). A GPU that binds 6 sets or fewer (sets 0-3 the stages', 4 the texture pool's, 5 raw memory's array) leaves it off.
// A chunk with a dispatch that bound the counters ends with the barrier that makes its writes available to the host (chunk lcnt, chunk_submit, as raw stores' chunks do), so
// the counts of the chunks that completed are in memory. Whether a count the GPU was writing when the hang recovery cut the submission reaches memory is the driver's (the
// atomics go through the GPU's L2; a recovery that resets the GPU without writing it back loses what it held, and the cut chunk never reaches its barrier): a loop that runs
// away and is cut may show less than it ran, or nothing, which a report says as "no counted loop's count rose"; one that ends past 65536 shows in the minute line.
// DM_SPV_LOOPCOUNT=<key>[,<key>...] (env.txt, or a game's android_defaults.txt): those compute shaders (16 hex digits each); =family: Kirby Air Riders' list kernel family
// (lc_family, from res.json when the shader loads); =all: every compute shader; any of them together (all,family,<key>). With DM_SPV_LOOPCAP picking the same module both
// apply: spv_loopcap first (its counts and capped exits), then this, so a capped loop shows its cap
enum { LCNT_SET = 6, LCNT_SLOTS = 1 << 20, LCNT_MODS = 1 << 16, LCNT_HASH = 1 << 17, LCNT_REPORTS = 16 };
typedef struct { char key[17]; uint32_t base; _Atomic uint32_t n; spv_lcnt_site *site; } lcnt_mod;   // a picked shader: its counters [base, base + n) once its module was rewritten (n 0: none yet)
static struct {
    _Atomic int on; int all, fam; const char *keys;   // on: made (stored last, so a thread that reads it without lcnt_on's once sees the rest); DM_SPV_LOOPCOUNT, as read
    uint32_t al, used, nmod, ncounted, nloops;   // a block's alignment in words; counters handed out; shaders picked; of them rewritten, and their loops (g_lcnt_mu)
    lcnt_mod *mod; uint32_t *hash;   // the picked shaders (lcnt_pick), by index; their keys' hash: index + 1
    VkBuffer b; VkDeviceMemory m; const volatile uint32_t *p; VkDescriptorSetLayout dsl; VkDescriptorPool dp; VkDescriptorSet ds;
    uint32_t *snap; uint64_t snap_ns;   // the host's copy of the counters and when it was taken (lcnt_snap; g_lcnt_snap_mu): a report after a hang tells what rose since
    _Atomic uint64_t binds; uint64_t last_min;   // dispatches that bound the counters (the replay's); the last minute line (mtl_mem_stat's thread)
} g_lcnt;
static pthread_mutex_t g_lcnt_mu = PTHREAD_MUTEX_INITIALIZER;   // nmod, the hash and each mod's taking of its block (lcnt_pick and spv_fit_loopcount run on any thread that loads a shader)
static pthread_mutex_t g_lcnt_snap_mu = PTHREAD_MUTEX_INITIALIZER;   // the copy (mtl_mem_stat's thread writes it, the thread that saw the hang reads it)
static pthread_once_t g_lcnt_once = PTHREAD_ONCE_INIT;
static int lc_family(const vshader *s);   // (below, beside sh_load)
static void lcnt_init(void) {
    const char *e = getenv("DM_SPV_LOOPCOUNT"); if (!e || !*e || !strcmp(e, "0")) return;
    int nk = 0;
    for (const char *q = e; *q; ) { size_t k = strcspn(q, ",");
        if (k == 3 && !strncmp(q, "all", 3)) g_lcnt.all = 1;
        else if (k == 6 && !strncmp(q, "family", 6)) g_lcnt.fam = 1;
        else if (k == 16 && strspn(q, "0123456789abcdef") >= 16) nk++;
        else if (k) LOG("[RED] [vk] DM_SPV_LOOPCOUNT: \"%.*s\" is neither a shader key (16 lower-case hex digits), family nor all: left out", (int)(k < 40 ? k : 40), q);
        q += k; if (*q == ',') q++; }
    if (!g_lcnt.all && !g_lcnt.fam && !nk) return;
    g_lcnt.keys = e;
    if (g_vk.props.limits.maxBoundDescriptorSets <= LCNT_SET) { LOG("[RED] [vk] DM_SPV_LOOPCOUNT: off, the GPU binds %u descriptor sets at once and the counters take set %d", g_vk.props.limits.maxBoundDescriptorSets, LCNT_SET); return; }
    VkDeviceSize sz = ((VkDeviceSize)LCNT_SLOTS + SPV_LOOPCOUNT_MAX) * 4;   // (a block at the end still has the descriptor's range behind it)
    VkBufferCreateInfo bc = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = sz, .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT};
    const char *why = NULL; void *p = NULL;
    if (vkCreateBuffer(g_vk.dev, &bc, NULL, &g_lcnt.b) != VK_SUCCESS) why = "vkCreateBuffer";
    else { VkMemoryRequirements mr; vkGetBufferMemoryRequirements(g_vk.dev, g_lcnt.b, &mr);
        uint32_t mt = vkb_mem_type(mr.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT);
        if (mt == UINT32_MAX) mt = vkb_mem_type(mr.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        VkMemoryAllocateInfo ma = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = mr.size, .memoryTypeIndex = mt};
        if (mt == UINT32_MAX) why = "no host-visible, coherent memory type";
        else if (vkAllocateMemory(g_vk.dev, &ma, NULL, &g_lcnt.m) != VK_SUCCESS) why = "vkAllocateMemory";
        else if (vkBindBufferMemory(g_vk.dev, g_lcnt.b, g_lcnt.m, 0) != VK_SUCCESS || vkMapMemory(g_vk.dev, g_lcnt.m, 0, sz, 0, &p) != VK_SUCCESS) why = "vkMapMemory"; }
    VkDescriptorSetLayoutBinding lb = {0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL};
    VkDescriptorSetLayoutCreateInfo lc = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 1, .pBindings = &lb};
    VkDescriptorPoolSize ps = {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC, 1};
    VkDescriptorPoolCreateInfo pc = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 1, .poolSizeCount = 1, .pPoolSizes = &ps};
    if (!why && (vkCreateDescriptorSetLayout(g_vk.dev, &lc, NULL, &g_lcnt.dsl) != VK_SUCCESS || vkCreateDescriptorPool(g_vk.dev, &pc, NULL, &g_lcnt.dp) != VK_SUCCESS)) why = "its descriptor set layout or pool";
    VkDescriptorSetAllocateInfo ai = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = g_lcnt.dp, .descriptorSetCount = 1, .pSetLayouts = &g_lcnt.dsl};
    if (!why && vkAllocateDescriptorSets(g_vk.dev, &ai, &g_lcnt.ds) != VK_SUCCESS) why = "vkAllocateDescriptorSets";
    if (!why && (!(g_lcnt.mod = calloc(LCNT_MODS, sizeof *g_lcnt.mod)) || !(g_lcnt.hash = calloc(LCNT_HASH, sizeof *g_lcnt.hash)) ||
                 !(g_lcnt.snap = calloc(LCNT_SLOTS, sizeof *g_lcnt.snap)))) why = "memory";   // (the copy's pages are taken as the blocks are copied: about 0.5 MB for Kirby's family)
    if (why) { LOG("[RED] [vk] DM_SPV_LOOPCOUNT: off, the counters could not be made (%s)", why); return; }   // (what was made is kept: a diagnostic, once)
    memset(p, 0, (size_t)sz); g_lcnt.p = p;
    VkDescriptorBufferInfo bi = {g_lcnt.b, 0, SPV_LOOPCOUNT_MAX * 4};
    VkWriteDescriptorSet wr = {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = g_lcnt.ds, .dstBinding = 0, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC, .pBufferInfo = &bi};
    vkUpdateDescriptorSets(g_vk.dev, 1, &wr, 0, NULL);
    VkDeviceSize al = g_vk.props.limits.minStorageBufferOffsetAlignment; g_lcnt.al = al >= 4 ? (uint32_t)(al / 4) : 1;
    atomic_store_explicit(&g_lcnt.on, 1, memory_order_release);
    LOG("[vk] DM_SPV_LOOPCOUNT=%s: the loops of %s count their trips (spv_loopcount; no exit changed): counters of %u words in a host-visible buffer at set %d, blocks of %u words; each "
        "holds the most trips of an entry of its loop at a power of two (1 once the loop ran) or a multiple of %u; after a cut or lost submission the loops whose counts rose are logged, "
        "and the minute's statistics give the loops seen running and the top 4 once one passes 65536", e,
        g_lcnt.all ? "every compute shader" : g_lcnt.fam && nk ? "the list kernel family and the listed compute shaders" : g_lcnt.fam ? "the list kernel family (lc_family)" : "the listed compute shaders",
        (unsigned)LCNT_SLOTS, LCNT_SET, g_lcnt.al, SPV_LOOPCOUNT_EVERY);
}
static int lcnt_on(void) { pthread_once(&g_lcnt_once, lcnt_init); return atomic_load_explicit(&g_lcnt.on, memory_order_relaxed); }
static uint32_t lcnt_slot(const char *key) {   // the hash's slot for a 16-digit key (g_lcnt_mu held): the key's, or the empty one it would take
    uint64_t k = 0; for (int i = 0; i < 16; i++) k = k << 4 | (uint64_t)(key[i] <= '9' ? key[i] - '0' : key[i] - 'a' + 10);
    for (uint32_t h = (uint32_t)((k * 0x9E3779B97F4A7C15ull) >> 47) & (LCNT_HASH - 1);; h = (h + 1) & (LCNT_HASH - 1)) {
        uint32_t x = g_lcnt.hash[h]; if (!x || !memcmp(g_lcnt.mod[x - 1].key, key, 16)) return h; }
}
static uint32_t lcnt_find(const char *key) {   // a picked shader's index + 1; 0: not picked
    pthread_mutex_lock(&g_lcnt_mu); uint32_t x = g_lcnt.hash[lcnt_slot(key)]; pthread_mutex_unlock(&g_lcnt_mu); return x;
}
// sh_load: whether compute shader s (its key and res.json's facts read) is picked; → its index + 1 (vshader lcnt), 0: not. Before its modules, which spv_fit_loopcount then rewrites
static uint32_t lcnt_pick(const vshader *s) {
    if (s->stage != SH_CS || !lcnt_on()) return 0;
    int pick = g_lcnt.all || (g_lcnt.fam && lc_family(s));
    for (const char *q = g_lcnt.keys; !pick && (q = strstr(q, s->key)); q += 16) pick = (q == g_lcnt.keys || q[-1] == ',') && (!q[16] || q[16] == ',');
    if (!pick) return 0;
    pthread_mutex_lock(&g_lcnt_mu);
    uint32_t h = lcnt_slot(s->key), x = g_lcnt.hash[h];
    if (!x && g_lcnt.nmod < LCNT_MODS && g_lcnt.nmod < LCNT_HASH / 2) { lcnt_mod *m = &g_lcnt.mod[g_lcnt.nmod]; memcpy(m->key, s->key, 16); m->key[16] = 0; x = g_lcnt.hash[h] = ++g_lcnt.nmod; }
    pthread_mutex_unlock(&g_lcnt_mu);
    if (!x) RED_ONCE(206, "DM_SPV_LOOPCOUNT: %u shaders picked, the most it keeps: %s and later ones not counted", (unsigned)LCNT_MODS, s->key);
    return x;
}
// The compute module with its loops counting their trips (spv_loopcount.h), in *out (to free); 0 when it is no picked shader's (lcnt_pick), has no loop, or the counters are full.
// lm_code, after the other compute rewrites (spv_fit_loopcap, spv_fit_u16, spv_fit_tgs), which so see the module as they would without it: both this and the cap may pick a module
static size_t spv_fit_loopcount(const uint32_t *code, size_t nw, const char *what, uint32_t **out) {
    *out = NULL;
    if (!what || !lcnt_on() || !spv_loopcount_wanted(code, nw)) return 0;
    const char *b = strrchr(what, '/'); b = b ? b + 1 : what;   // the key: the 16 hex digits of the file's name
    if (strspn(b, "0123456789abcdef") < 16) return 0;
    uint32_t x = lcnt_find(b); if (!x) return 0;
    size_t cap = nw + SPV_LOOPCOUNT_EXTRA(SPV_LOOPCOUNT_MAX) + 64; int nl = 0, left = 0;
    uint32_t *s = malloc(2 * (size_t)code[3] * 4), *o = malloc(cap * 4); spv_lcnt_site *site = malloc(SPV_LOOPCOUNT_MAX * sizeof *site);
    size_t k = s && o && site ? spv_loopcount(code, nw, LCNT_SET, 0, s, o, cap, site, &nl, &left) : 0; free(s);
    if (!k) { free(o); free(site); if (spv_watched(what)) LOG("[vk] %s: spv_loopcount found no loop to count", what); return 0; }
    lcnt_mod *m = &g_lcnt.mod[x - 1]; int fresh = 0, full = 0; uint32_t had;
    pthread_mutex_lock(&g_lcnt_mu);
    had = atomic_load_explicit(&m->n, memory_order_relaxed);
    if (!had) { uint32_t need = ((uint32_t)nl + g_lcnt.al - 1) / g_lcnt.al * g_lcnt.al;   // its block, the first time a module of it is made
        if (g_lcnt.used + need > LCNT_SLOTS) full = 1;
        else { m->base = g_lcnt.used; g_lcnt.used += need; m->site = site; site = NULL; g_lcnt.ncounted++; g_lcnt.nloops += (uint32_t)nl; fresh = 1;
               atomic_store_explicit(&m->n, (uint32_t)nl, memory_order_release); } }   // (lcnt_bind reads n before base)
    pthread_mutex_unlock(&g_lcnt_mu);
    free(site);
    if (full || (had && (uint32_t)nl > had)) {   // no block, or a variant with more loops than its block (they would count into the next shader's): as it is
        free(o);
        if (full) RED_ONCE(207, "DM_SPV_LOOPCOUNT: all %u counters handed out: %s and later shaders not counted", (unsigned)LCNT_SLOTS, m->key);
        else RED_ONCE(208, "DM_SPV_LOOPCOUNT: a module of %s has %d loops, the first had %u: that one not counted", m->key, nl, had);
        return 0; }
    static _Atomic int nlog;
    if (fresh && (atomic_fetch_add(&nlog, 1) < 16 || vk_debug() || spv_watched(what)))
        LOG("[vk] %s: %d loops count their trips into counters %u-%u (spv_loopcount%s)", what, nl, m->base, m->base + (uint32_t)nl - 1, left ? "; more loops than it counts" : "");
    *out = o; return k;
}
// vk_dispatch: a picked shader's counters at LCNT_SET, its block by the dynamic offset (its pipeline's layout has the set: cpipe_make). None while no module of it counts.
// The chunk is marked: its end makes the counters' writes available to the host (chunk_submit)
static void lcnt_bind(VkCommandBuffer c, VkPipelineLayout pl, const vshader *s) {
    const lcnt_mod *m = &g_lcnt.mod[s->lcnt - 1];
    if (!atomic_load_explicit(&m->n, memory_order_acquire)) return;
    uint32_t off = m->base * 4;
    vkCmdBindDescriptorSets(c, VK_PIPELINE_BIND_POINT_COMPUTE, pl, LCNT_SET, 1, &g_lcnt.ds, 1, &off);
    atomic_fetch_add_explicit(&g_lcnt.binds, 1, memory_order_relaxed); C->lcnt = 1;
}
typedef struct { uint32_t v, was, mod, site; } lcnt_top;   // a loop's count, the copy's (lcnt_snap), its shader and site
typedef struct { uint32_t nmod, ncounted, nloops, used, most, ran, rose; } lcnt_sum;   // shaders picked, of them counted, their loops, counters handed out; the most trips of any loop;
                                                                                        // the loops seen running (a count), those whose count rose since the copy
static void lcnt_put(lcnt_top *t, int k, int *nt, lcnt_top x) {   // x into t, the k highest, most first
    if (!k || (*nt == k && x.v <= t[k - 1].v)) return;
    int at = *nt < k ? (*nt)++ : k - 1;
    while (at > 0 && t[at - 1].v < x.v) { t[at] = t[at - 1]; at--; }
    t[at] = x;
}
// The counted loops with the most trips past min, most first: those whose count rose since the host's copy into r (kr at most), the others into o (ko at most); with kr 0
// all into o. *nr, *no: how many; *u: the counts, the most of any, the loops seen running and those that rose. With g_lcnt_snap_mu held
static void lcnt_tops(lcnt_top *r, int kr, int *nr, lcnt_top *o, int ko, int *no, uint32_t min, lcnt_sum *u) {
    *nr = *no = 0;
    pthread_mutex_lock(&g_lcnt_mu); *u = (lcnt_sum){g_lcnt.nmod, g_lcnt.ncounted, g_lcnt.nloops, g_lcnt.used, 0, 0, 0}; pthread_mutex_unlock(&g_lcnt_mu);
    for (uint32_t i = 0; i < u->nmod; i++) {
        const lcnt_mod *m = &g_lcnt.mod[i]; uint32_t n = atomic_load_explicit(&m->n, memory_order_acquire);
        for (uint32_t q = 0; q < n; q++) {
            uint32_t v = g_lcnt.p[m->base + q], was = g_lcnt.snap[m->base + q]; if (v > u->most) u->most = v;
            u->ran += v != 0; u->rose += v > was;
            if (v <= min) continue;
            lcnt_top x = {v, was, i, q};
            if (kr && v > was) lcnt_put(r, kr, nr, x); else lcnt_put(o, ko, no, x); } }
}
// The host's copy of the counters, now (mtl_mem_stat's thread, with g_lcnt_snap_mu held): the counted blocks only
static void lcnt_snap(void) {
    pthread_mutex_lock(&g_lcnt_mu); uint32_t nm = g_lcnt.nmod; pthread_mutex_unlock(&g_lcnt_mu);
    for (uint32_t i = 0; i < nm; i++) {
        const lcnt_mod *m = &g_lcnt.mod[i]; uint32_t n = atomic_load_explicit(&m->n, memory_order_acquire);
        for (uint32_t q = 0; q < n; q++) g_lcnt.snap[m->base + q] = g_lcnt.p[m->base + q]; }
    g_lcnt.snap_ns = clock_gettime_nsec_np(CLOCK_MONOTONIC);
}
// age: how old the copy is, as the lines say it; then each loop with its count and how it stands against the copy
static void lcnt_lines(const lcnt_top *t, int nt, const char *age) {
    for (int i = 0; i < nt; i++) { const lcnt_mod *m = &g_lcnt.mod[t[i].mod]; char how[112];
        if (t[i].v > t[i].was) snprintf(how, sizeof how, "rose from %u since %s", t[i].was, age); else snprintf(how, sizeof how, "as in %s", age);
        LOG("[RED] [vk] loop count: %s loop %u (function %%%u, header %%%u): %u trips in one invocation (%s)", m->key, t[i].site, m->site[t[i].site].fn, m->site[t[i].site].hdr, t[i].v, how); }
}
static void lcnt_age(char *b, size_t n, uint64_t at) {   // what the counts are set against: the copy taken at, or (none yet, the copy all 0) the start
    if (!at) snprintf(b, n, "the start (no copy taken yet)");
    else snprintf(b, n, "the copy taken %.0f s before", (double)(clock_gettime_nsec_np(CLOCK_MONOTONIC) - at) / 1e9);
}
// gpu_slow (a submission the hang recovery cut short) and gpu_fault_log (the device lost): the 8 loops whose counts rose since the host's copy, most first, then the 4 highest
// that did not. what: which; seq: the submission (0: none)
static void lcnt_hang(const char *what, unsigned long long seq) {
    if (!atomic_load_explicit(&g_lcnt.on, memory_order_acquire)) return;
    static _Atomic int n; if (atomic_fetch_add(&n, 1) >= LCNT_REPORTS) return;
    lcnt_top r[8], o[4]; lcnt_sum u; int nr, no; char age[64];
    pthread_mutex_lock(&g_lcnt_snap_mu);
    lcnt_tops(r, 8, &nr, o, 4, &no, 0, &u); lcnt_age(age, sizeof age, g_lcnt.snap_ns);
    pthread_mutex_unlock(&g_lcnt_snap_mu);
    char sq[40] = ""; if (seq) snprintf(sq, sizeof sq, " (submission %llu)", seq);
    if (!u.ran) {   // the positive control failed: no loop ever counted, so this report says nothing about the hang
        LOG("[RED] [vk] loop count after %s%s: no counted loop has run (%u shaders' %u loops counted, %llu dispatches bound the counters; DM_SPV_LOOPCOUNT): the counters do not work "
            "here, or no picked shader ran", what, sq, u.ncounted, u.nloops, (unsigned long long)atomic_load_explicit(&g_lcnt.binds, memory_order_relaxed));
        return; }
    if (!nr) LOG("[RED] [vk] loop count after %s%s: no counted loop's count rose since %s (%u of %u loops seen running, so the counters work; DM_SPV_LOOPCOUNT): "
                 "the cut dispatch's counts did not reach memory, or its loops passed no count they had not passed before", what, sq, age, u.ran, u.nloops);
    else { LOG("[RED] [vk] loop count after %s%s: %u loops' counts rose since %s, of %u shaders' %u loops, %u seen running (DM_SPV_LOOPCOUNT; the most trips of an "
               "entry, a power of two below %u, a multiple of it past it), the %d that rose the most first:", what, sq, u.rose, age, u.ncounted, u.nloops, u.ran, SPV_LOOPCOUNT_EVERY, nr);
           lcnt_lines(r, nr, age); }
    if (no) { LOG("[RED] [vk] loop count after %s%s: the %d highest that did not rise:", what, sq, no); lcnt_lines(o, no, age); }
}
// mtl_mem_stat (every 300 frames): the host's copy taken again; once a minute at most, the count line, and the top 4 once a count passed 65536
static void lcnt_minute(void) {
    if (!atomic_load_explicit(&g_lcnt.on, memory_order_acquire)) return;
    uint64_t now = clock_gettime_nsec_np(CLOCK_MONOTONIC); int line = !g_lcnt.last_min || now - g_lcnt.last_min >= 60000000000ull;
    lcnt_top t[4]; lcnt_sum u = {0}; int nr = 0, nt = 0; char age[64] = "";
    pthread_mutex_lock(&g_lcnt_snap_mu);
    if (line) { lcnt_tops(NULL, 0, &nr, t, 4, &nt, 65536, &u); lcnt_age(age, sizeof age, g_lcnt.snap_ns); }
    lcnt_snap();
    pthread_mutex_unlock(&g_lcnt_snap_mu);
    if (!line) return;
    g_lcnt.last_min = now;
    LOG("[vk] loop count (DM_SPV_LOOPCOUNT): %u shaders picked, %u of them with counted loops (%u loops, %u of %u counters), %llu dispatches bound the counters, %u of the loops seen "
        "running (0: the counters do not work); the most trips of a loop in one invocation %u (cumulative)", u.nmod, u.ncounted, u.nloops, u.used, (unsigned)LCNT_SLOTS,
        (unsigned long long)atomic_load_explicit(&g_lcnt.binds, memory_order_relaxed), u.ran, u.most);
    if (nt) { LOG("[RED] [vk] loop count: %d loops past 65536 trips in one invocation (a list walk of more is a runaway), the most first:", nt); lcnt_lines(t, nt, age); }
}
