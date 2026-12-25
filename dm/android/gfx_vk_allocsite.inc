// DM_VK_ALLOC_SITES=1 (env.txt, a diagnostic): the replay's own Vulkan memory by the line that allocated it. Every vkAllocateMemory and vkFreeMemory below this file goes
// through as_alloc / as_free, which keep each live allocation's size and site; a line goes out each time the live total passes another 256 MB up, with the 8 sites holding the
// most, and at once for any single allocation of 128 MB or more. Why: on an AYN Thor (Turnip) Kirby Air Riders' GPU memory went from 1.9 to 8.5 GB in about 6 s, ~30-50 s in,
// and the low-memory killer ended the game; Turnip's VK_EXT_device_memory_report names every object "device memory", so DM_VK_MEMREPORT could not say whose it was
enum { AS_SITES = 96, AS_CAP = 1 << 16 };
typedef struct { const char *f; int l; int64_t live, n, peak; } as_site;
typedef struct { uint64_t m, sz; int s; } as_ent;   // m: the handle (0 free, AS_DEAD a removed entry)
#define AS_DEAD UINT64_MAX
static as_site g_as_site[AS_SITES]; static int g_as_ns;
static as_ent *g_as_tab; static int64_t g_as_total, g_as_next = 256ll << 20; static uint64_t g_as_lost;
static pthread_mutex_t g_as_mu = PTHREAD_MUTEX_INITIALIZER;
static int as_on(void) { static int v = -1; if (v < 0) { const char *e = getenv("DM_VK_ALLOC_SITES"); v = e && *e == '1'; } return v; }
static uint32_t as_slot(uint64_t m) { return (uint32_t)((m * 0x9E3779B97F4A7C15ull) >> 40) & (AS_CAP - 1); }
static void as_log(const char *why) {   // under g_as_mu
    int ix[AS_SITES]; for (int i = 0; i < g_as_ns; i++) ix[i] = i;
    for (int i = 0; i < g_as_ns; i++) for (int j = i + 1; j < g_as_ns; j++) if (g_as_site[ix[j]].live > g_as_site[ix[i]].live) { int t = ix[i]; ix[i] = ix[j]; ix[j] = t; }
    char s[1200]; size_t n = 0; s[0] = 0;
    for (int i = 0; i < g_as_ns && i < 8 && n < sizeof s; i++) { const as_site *t = &g_as_site[ix[i]]; const char *b = strrchr(t->f, '/');
        n += (size_t)snprintf(s + n, sizeof s - n, "%s%s:%d %.1f MB in %lld (peak %.1f)", i ? "; " : "", b ? b + 1 : t->f, t->l, t->live / 1048576.0, (long long)t->n, t->peak / 1048576.0); }
    LOG("[vk] alloc sites (%s): %.1f MB live: %s; %llu frees not found (DM_VK_ALLOC_SITES)", why, g_as_total / 1048576.0, s, (unsigned long long)g_as_lost);
}
static VkResult as_alloc(VkDevice d, const VkMemoryAllocateInfo *ai, const VkAllocationCallbacks *a, VkDeviceMemory *m, const char *f, int l) {
    VkResult r = vkAllocateMemory(d, ai, a, m);
    if (r != VK_SUCCESS || !as_on()) return r;
    uint64_t h = (uint64_t)*m, sz = ai->allocationSize;
    pthread_mutex_lock(&g_as_mu);
    if (!g_as_tab) g_as_tab = calloc(AS_CAP, sizeof *g_as_tab);
    int s = -1; for (int i = 0; i < g_as_ns; i++) if (g_as_site[i].l == l && g_as_site[i].f == f) { s = i; break; }
    if (s < 0 && g_as_ns < AS_SITES) { s = g_as_ns++; g_as_site[s] = (as_site){f, l, 0, 0, 0}; }
    if (s >= 0 && g_as_tab) {
        uint32_t k = as_slot(h); for (uint32_t p = 0; p < AS_CAP; p++, k = (k + 1) & (AS_CAP - 1)) if (!g_as_tab[k].m || g_as_tab[k].m == AS_DEAD) { g_as_tab[k] = (as_ent){h, sz, s}; break; }
        as_site *t = &g_as_site[s]; t->live += (int64_t)sz; t->n++; if (t->live > t->peak) t->peak = t->live;
        g_as_total += (int64_t)sz;
        if (sz >= (128ull << 20)) { const char *b = strrchr(f, '/'); LOG("[vk] alloc sites: one allocation of %.1f MB at %s:%d (memory type %u)", sz / 1048576.0, b ? b + 1 : f, l, ai->memoryTypeIndex); }
        if (g_as_total >= g_as_next) { g_as_next = g_as_total + (256ll << 20); as_log("passed another 256 MB"); }
    }
    pthread_mutex_unlock(&g_as_mu);
    return r;
}
static void as_free(VkDevice d, VkDeviceMemory m, const VkAllocationCallbacks *a) {
    if (m && as_on()) {
        uint64_t h = (uint64_t)m; int found = 0;
        pthread_mutex_lock(&g_as_mu);
        if (g_as_tab) { uint32_t k = as_slot(h); for (uint32_t p = 0; p < AS_CAP && g_as_tab[k].m; p++, k = (k + 1) & (AS_CAP - 1)) if (g_as_tab[k].m == h) {
            as_site *t = &g_as_site[g_as_tab[k].s]; t->live -= (int64_t)g_as_tab[k].sz; t->n--; g_as_total -= (int64_t)g_as_tab[k].sz;
            if (g_as_total < g_as_next - (512ll << 20)) g_as_next = g_as_total + (256ll << 20);   // after a drop, the next rise is reported again
            g_as_tab[k].m = AS_DEAD; found = 1; break; } }
        if (!found) g_as_lost++;
        pthread_mutex_unlock(&g_as_mu);
    }
    vkFreeMemory(d, m, a);
}
#define vkAllocateMemory(d, ai, a, m) as_alloc(d, ai, a, m, __FILE__, __LINE__)
#define vkFreeMemory(d, m, a) as_free(d, m, a)
