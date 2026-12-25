// ---- Shaders prepared at the first start (DM_VK_PREPARE): a "Compiling shaders" hold ----
// The start-up lists (pk_prewarm, ck_main) and the compute fill (ck_fill) make what earlier sessions met while the game runs, on low-priority threads, capped per start
// (DM_VK_PREWARM 3000 graphics, DM_VK_CS_PREWARM 2048 compute, DM_VK_CS_FILL 1000 more compute a start). After a new host build, a new SPIR-V set or another driver every
// one of those is a compile again, and the game meets the rest during play: Kirby Air Riders on an AYN Thor (TurnipZ 0.5.0) cold made 2,572 graphics list entries in
// 2,564 s on the list's thread while the game played (about 1 s each), and its compute shaders took 0.5-0.9 s each where the driver's cache lacked them, several a
// race on the replay thread. So at the first start after such a change the game is held, as the pause menu holds it, while several threads at the game's priority build
// everything known before it goes on:
//  - every graphics list entry (no 3000 cap): the first DM_VK_PREWARM of them kept in g_pipes through the app's pipeline cache, as pk_prewarm keeps them, so its run after
//    this finds them there; the rest built past the app's cache (t_lm_nocache: the driver's disk cache only, as the compute fill builds) and destroyed at once, so RAM and
//    the cache file every start reads whole grow by what the lists' runs would have kept, not by thousands more;
//  - every compute list shader: the first DM_VK_CS_PREWARM through ck_entry (kept, as ck_main's), the rest as the fill's, built past the app's cache and destroyed;
//  - every compute shader of <DM_SPV_DIR>/../cs_keys.txt neither listed nor done at an earlier start (<cache>.cfill1, appended as each is done, as ck_fill does).
// Without the driver's disk cache (the system's driver) only the kept parts are built: a pipeline built past the app's cache would be lost at once.
// Where: at present 30, where prewarm_start started the lists (mtl_present, under g_bk), a thread of its own (prep_main) decides and, when needed, holds the GUEST, not the
// replay thread: front_prep_hold (front_android.c) is the pause menu's hold (the guest clock frozen with reads waiting, audio and vibration suspended, no input), so the
// game's threads stop where they are and the replay drains what was submitted. Holding the replay inside mtl_present instead would keep it from returning to a game whose
// threads wait for it, past NVN's SyncWait stall cap (DM_NVN_SYNC_STALL_MAX_MS, 30 s) on a 20-minute hold; by present 30 the texture pool's set is decided (pool_known) or
// about to be, so the threads' loads need not wait for the replay's; and the front end keeps drawing over a game that answers nothing, as under the menu.
// The decision: the stamp (prep_stamp.h) against this start's chain (prep_chain: the driver, the host's build, the SPIR-V set, cs_keys.txt and the translation switches)
// and the lists' sizes. DM_VK_PREPARE=1 (Kirby's android_defaults.txt): when the stamp says so; 2: at every start (a test); 0 or unset: never (the lists run as before).
// DM_VK_PREPARE_THREADS=<1-8> (default 6): the threads that build. More than one at once on Turnip has not lost the device on the Adreno 740 in the lists' two-thread
// runs; a driver that does should run with 1. Each stops under the compute list's memory floor (DM_VK_CS_PREWARM_FLOOR_MB, default 2048 MB available). A crash inside a
// compute shader's load or build is the compute list's to catch (each thread uses list thread w's marker, ck_guard_init), inside a graphics build the play guard's
// (pb_mark: that pipeline is not built again under this driver and host build).
// Skip (the screen's button, or a controller's B: vkb_prep_skip) lets the game go at once; each thread stops after the shader it is on, and then the lists run as they
// always did at their low priority (what this built is "there already" for them), and the fill's DM_VK_CS_FILL a start goes on with what is left. The stamp is written
// complete only at the end of a preparation that ran to it, so the next start holds again for what is left (its fill's done list kept: PREP_RESUME).
#include <dirent.h>
#include "prep_stamp.h"
int front_prep_hold(int on);   // front_android.c: the guest held (1) or let go (0); returns 0 where the front end cannot hold it (front_cli.c), and nothing is prepared
extern char **environ;
static struct { _Atomic int state, skip, stop; _Atomic long done, total; _Atomic uint64_t t0, t1; } g_prep;   // state: 0 not yet decided, 1 deciding, 2 holding, 3 over
static struct { _Atomic int gmade, ghad, gbad, gout, cmade, cbad, cout, clater, fmade, fbad, fout, flater; } g_prc;   // the threads' counts: graphics, compute list past its cap, fill
typedef struct { uint8_t kind, keep; uint32_t i; } prep_item;   // kind 'g' a graphics list record, 'c' a compute list shader, 'f' a fill shader; i: its index in its array
static prep_item *g_pr_it; static size_t g_pr_n; static _Atomic size_t g_pr_next; static _Atomic int g_pr_live;   // g_pr_live: threads still building
static uint8_t *g_pr_g, *g_pr_c, *g_pr_f;   // the records (PK_REC each), the compute list's and the fill's keys (CK_REC each)
static FILE *g_pr_fout; static pthread_mutex_t g_pr_fmu = PTHREAD_MUTEX_INITIALIZER;   // the fill's done list, appended as each is done

static uint64_t prep_ms(uint64_t ns) { return ns / 1000000ull; }
static long prep_avail_mb(void) {
    unsigned long long kb = 0; char ln[160]; FILE *f = fopen("/proc/meminfo", "r");
    if (f) { while (fgets(ln, sizeof ln, f)) if (sscanf(ln, "MemAvailable: %llu kB", &kb) == 1) break; fclose(f); }
    return kb ? (long)(kb >> 10) : -1;
}
static int prep_mem_ok(void) {   // the compute list's floor (ck_mem_ok), without its side effect of stopping the lists for the session
    static long fl = -1; if (fl < 0) { const char *e = getenv("DM_VK_CS_PREWARM_FLOOR_MB"); fl = e ? atol(e) : 2048; }
    if (fl <= 0) return 1;
    long a = prep_avail_mb(); if (a < 0 || a >= fl) return 1;
    if (!atomic_exchange(&g_prep.stop, 1)) LOG("[vk] prepare: stopped at %ld MB available (DM_VK_CS_PREWARM_FLOOR_MB %ld); the game goes on, and the next start prepares the rest", a, fl);
    return 0;
}
static size_t prep_read_small(const char *p, char *buf, size_t n) {   // a small file whole (NUL-ended); 0: none
    FILE *f = fopen(p, "rb"); if (!f) return 0;
    size_t got = fread(buf, 1, n - 1, f); fclose(f); buf[got] = 0; return got;
}
static void prep_write_small(const char *p, const char *txt) {   // written whole through a new file and a rename, so a kill never leaves half a stamp
    char tmp[760]; snprintf(tmp, sizeof tmp, "%s.new", p); FILE *f = fopen(tmp, "wb"); if (!f) return;
    int ok = fputs(txt, f) >= 0; ok &= !fclose(f); if (ok) rename(tmp, p); else remove(tmp);
}
// What the driver's binaries of this game's shaders depend on, hashed (prep_stamp.h), and said in words in desc
static uint64_t prep_chain(char *desc, size_t dn) {
    const char *drv = vk_driver_name(); const char *dm_build_commit(void); const char *host = dm_build_commit();
    // DM_VK_PREPARE_HOST=<tag>: this tag stands for the host's build in the chain, so a new build that changes no translation (the lower screen's work, 12-12) keeps
    // the stamp: no 50 s "Compiling shaders" after every install. Changed by hand when the translation changes; a stale stamp costs compiles in play, not wrong pictures
    // (the driver's caches are keyed by the modules themselves)
    { const char *ph = getenv("DM_VK_PREPARE_HOST"); if (ph && *ph) host = ph; }
    uint64_t h = PREP_FNV0;
    h = prep_fnv_s(h, drv ? drv : "system"); h = prep_fnv_s(h, g_vk.props.deviceName); h = prep_fnv(h, &g_vk.props.driverVersion, 4); h = prep_fnv_s(h, host);
    char p[760], st[4096]; snprintf(p, sizeof p, "%s/.spv_build.stamp", g_spv_dir);   // the translation's inputs (dm/tools: its "sig")
    size_t sn = prep_read_small(p, st, sizeof st); h = prep_fnv(h, st, sn);
    long files = 0; DIR *d = opendir(g_spv_dir); if (d) { struct dirent *de; while ((de = readdir(d))) files++; closedir(d); }   // a set with files added or removed
    h = prep_fnv(h, &files, sizeof files);
    struct stat ks; snprintf(p, sizeof p, "%s/../cs_keys.txt", g_spv_dir); long long kb = stat(p, &ks) ? -1 : (long long)ks.st_size; h = prep_fnv(h, &kb, sizeof kb);
    int nsw = 0; h = prep_fnv(h, (uint64_t[]){prep_env_hash(environ, &nsw)}, 8);
    snprintf(desc, dn, "driver %s (%s, %#x), host %s, SPIR-V set %s (%ld files%s), cs_keys.txt %lld bytes, %d translation switches", drv ? drv : "system", g_vk.props.deviceName,
             g_vk.props.driverVersion, host, g_spv_dir, files, sn ? ", .spv_build.stamp" : ", no .spv_build.stamp", kb, nsw);
    return h;
}
static void prep_stamp_path(char *p, size_t n) { const char *c = getenv("DM_PIPELINE_CACHE"), *drv = vk_driver_name(); snprintf(p, n, "%s.prep1.%s", c ? c : "", drv ? drv : "system"); }
static void prep_stamp_write(uint64_t chain, long gn, long cn, int complete, const char *desc) {
    char p[720], t[1400]; prep_stamp_path(p, sizeof p);
    int k = prep_stamp_fmt(t, sizeof t, chain, gn, cn, complete);
    if (k > 0 && (size_t)k < sizeof t) snprintf(t + k, sizeof t - (size_t)k, "%s\n%s\n", complete ? "finished" : "begun (skipped or stopped if it says so still)", desc);
    prep_write_small(p, t);
}

// One graphics list record built (as pk_prewarm's entry, without its marker: the play guard's slot catches a crash): kept in g_pipes, or past the app's cache and destroyed
enum { PR_MADE, PR_HAD, PR_BAD, PR_OUT };
static int prep_graphics(const uint8_t *r, int keep) {
    pk_head h; int32_t z; rp_key rk;
    memcpy(&h, r, sizeof h); memcpy(&z, r + sizeof h, 4); memcpy(&rk, r + sizeof h + 4, sizeof rk);
    pthread_mutex_lock(&g_bk);
    pipe_key k; memset(&k, 0, sizeof k); int ok = 1, mk = 0, out = 0, slot, res = PR_OUT;
    for (int j = 0; j < 4 && ok; j++) if (h.sh[j][0]) { h.sh[j][16] = 0; k.sh[j] = sh_get(h.sh[j]); if (!k.sh[j]) ok = 0; }
    if (ok && !pk_stages_ok(&k, &slot)) out = 1;   // the replay makes no such pipeline (pk_stages_ok; pk_prewarm says it)
    if (ok && !out) { k.z = z; k.rk = rk; k.rp = rp_get(&rk); memcpy((uint8_t *)&k + pk_tail_off(), r + sizeof h + 4 + sizeof rk, PK_TAIL); if (!k.rp) ok = 0; }
    if (!out) { if (!ok) res = PR_BAD; else if (nvn_hm_get(&g_pipes, &k)) res = PR_HAD; else { pipe_prep(&k); mk = 1; } }
    pthread_mutex_unlock(&g_bk);
    if (!mk) return res;
    pipe_t *pp = calloc(1, sizeof *pp); uint32_t ns, nva; VkPrimitiveTopology tp; VkResult pr = VK_ERROR_OUT_OF_HOST_MEMORY;
    if (pp) { t_lm_nocache = !keep; pr = pipe_make(&k, pp, &ns, &nva, &tp); t_lm_nocache = 0; }
    res = pr == VK_SUCCESS ? PR_MADE : PR_BAD;
    if (pr == VK_SUCCESS && keep) {
        pthread_mutex_lock(&g_bk);
        if (!nvn_hm_get(&g_pipes, &k)) {
            if (pp->heavy) {   // as pk_prewarm: compiled into the cache, its scratch block not kept (gfx_vk_pheavy.inc)
                vkDestroyPipeline(g_vk.dev, pp->p, NULL); vkDestroyPipelineLayout(g_vk.dev, pp->pl, NULL); pp->p = VK_NULL_HANDLE; pp->pl = VK_NULL_HANDLE; pp->ev = 1;
                g_ph_list++; g_ph_list_bytes += pp->heavy; }
            nvn_hm_put(&g_pipes, &k, pp); pp = NULL; }
        else res = PR_HAD;   // the game made it meanwhile
        pthread_mutex_unlock(&g_bk);
    }
    if (pp) { if (pp->p) vkDestroyPipeline(g_vk.dev, pp->p, NULL); if (pp->pl) vkDestroyPipelineLayout(g_vk.dev, pp->pl, NULL); free(pp); }
    return res;
}
static void *prep_worker(void *arg) {
    int w = (int)(intptr_t)arg, me = gettid(), boost = 0; char nm[16]; snprintf(nm, sizeof nm, "vk-prepare%d", w);
    pthread_setname_np(pthread_self(), nm); setpriority(PRIO_PROCESS, (id_t)me, 0);   // the game's priority: the game is held, and the player waits for this
    for (size_t i; !atomic_load(&g_prep.skip) && !atomic_load(&g_prep.stop) && (i = atomic_fetch_add(&g_pr_next, 1)) < g_pr_n; ) {
        if (!(i & 15) && !prep_mem_ok()) break;
        const prep_item *it = &g_pr_it[i];
        if (it->kind == 'g') {
            int r = prep_graphics(g_pr_g + (size_t)it->i * PK_REC, it->keep);
            atomic_fetch_add(r == PR_MADE ? &g_prc.gmade : r == PR_HAD ? &g_prc.ghad : r == PR_BAD ? &g_prc.gbad : &g_prc.gout, 1);
        } else if (it->kind == 'c' && it->keep) ck_entry(w, me, &boost, g_pr_c + (size_t)it->i * CK_REC);   // (its counts: g_cks)
        else {
            const uint8_t *r = (it->kind == 'c' ? g_pr_c : g_pr_f) + (size_t)it->i * CK_REC; int f = it->kind == 'f';
            int fr = ck_fill_one(w, me, r);
            atomic_fetch_add(fr > 0 ? (f ? &g_prc.fmade : &g_prc.cmade) : !fr ? (f ? &g_prc.fbad : &g_prc.cbad) : fr == -1 ? (f ? &g_prc.fout : &g_prc.cout) : (f ? &g_prc.flater : &g_prc.clater), 1);
            if (f && fr != -2) { pthread_mutex_lock(&g_pr_fmu); if (g_pr_fout) { fwrite(r, CK_REC, 1, g_pr_fout); fflush(g_pr_fout); } pthread_mutex_unlock(&g_pr_fmu); }   // done, as ck_fill's
        }
        atomic_fetch_add(&g_prep.done, 1);
    }
    atomic_fetch_sub(&g_pr_live, 1);
    return NULL;
}
// The lists read as their runs read them (repeats and skipped entries dropped), without rewriting them: pk_prewarm and ck_main do that after
static size_t prep_read_glist(uint8_t **out) {
    FILE *f = pk_open("rb"); *out = NULL; if (!f) return 0;
    nvn_hmap seen = {.klen = PK_REC}; uint8_t *all = NULL; size_t cnt = 0, cap = 0; uint8_t r[PK_REC]; pk_head h;
    while (fread(r, PK_REC, 1, f) == 1) {
        memcpy(&h, r, sizeof h); if (h.magic != PK_MAGIC || h.size != PK_TAIL) break;
        if (pk_skipped(r) || nvn_hm_get(&seen, r)) continue;
        nvn_hm_put(&seen, r, (void *)1);
        if (cnt == cap) { size_t nc = cap ? cap * 2 : 1024; uint8_t *nb = realloc(all, nc * PK_REC); if (!nb) break; all = nb; cap = nc; }
        memcpy(all + cnt++ * PK_REC, r, PK_REC);
    }
    fclose(f); free(seen.keys); free(seen.vals); *out = all; return cnt;
}
static size_t prep_read_clist(uint8_t **out, nvn_hmap *seen) {
    FILE *f = ck_open("rb"); *out = NULL; if (!f) return 0;
    uint8_t *all = NULL; size_t len = 0, cap = 0, cnt = 0; ck_slurp(f, &all, &len, &cap); fclose(f);
    for (size_t o = 0; o + CK_REC <= len; o += CK_REC) {
        const uint8_t *r = all + o; if (!ck_valid(r)) break;
        if (ck_skipped((const char *)r) || nvn_hm_get(seen, r)) continue;
        nvn_hm_put(seen, r, (void *)1); memmove(all + cnt++ * CK_REC, r, CK_REC);
    }
    *out = all; return cnt;
}
static size_t prep_read_fill(uint8_t **out, const nvn_hmap *listed, int fresh, size_t *nall, size_t *ndone) {   // cs_keys.txt's shaders neither listed nor done
    char kp[720]; snprintf(kp, sizeof kp, "%s/../cs_keys.txt", g_spv_dir); *out = NULL; *nall = *ndone = 0;
    FILE *kf = fopen(kp, "rb"); if (!kf) return 0;
    nvn_hmap done = {.klen = 16};
    if (fresh) { FILE *t = ck_fill_open("wb"); if (t) fclose(t); }   // a new chain: what it says is done is not in the driver's cache for these modules
    else { FILE *df = ck_fill_open("rb"); uint8_t r[CK_REC];
           if (df) { while (fread(r, CK_REC, 1, df) == 1) if (ck_valid(r) && !nvn_hm_get(&done, r)) { nvn_hm_put(&done, r, (void *)1); (*ndone)++; } fclose(df); } }
    uint8_t *todo = NULL; size_t nt = 0, cap = 0; char ln[64];
    while (fgets(ln, sizeof ln, kf)) {
        size_t n = strcspn(ln, "\r\n\t "); if (n != 16) continue;
        uint8_t r[CK_REC]; memcpy(r, ln, 16); r[16] = '\n'; if (!ck_valid(r)) continue;
        (*nall)++;
        if (nvn_hm_get(listed, r) || ck_skipped((const char *)r) || nvn_hm_get(&done, r)) continue;
        nvn_hm_put(&done, r, (void *)1);   // (a key twice in the file is done once)
        if (nt == cap) { size_t nc = cap ? 2 * cap : 1024; uint8_t *nb = realloc(todo, nc * CK_REC); if (!nb) break; todo = nb; cap = nc; }
        memcpy(todo + nt++ * CK_REC, r, CK_REC);
    }
    fclose(kf); free(done.keys); free(done.vals); *out = todo; return nt;
}
static void prep_over(void) {   // the lists' runs from here, as every start without a preparation
    atomic_store(&g_prep.t1, clock_gettime_nsec_np(CLOCK_MONOTONIC)); atomic_store(&g_prep.state, 3);
    pthread_mutex_lock(&g_bk); prewarm_start(); pthread_mutex_unlock(&g_bk);
}
static void *prep_main(void *arg) {
    (void)arg; pthread_setname_np(pthread_self(), "vk-prepare"); atomic_store(&g_prep.state, 1);
    pk_guard();   // the lists' guards (and the compute list's markers for every thread below) before anything reads them
    pthread_mutex_lock(&g_bk); sh_dir_init(); pthread_mutex_unlock(&g_bk);
    int mode = prep_mode(); uint64_t td = clock_gettime_nsec_np(CLOCK_MONOTONIC);
    if (!getenv("DM_PIPELINE_CACHE")) { LOG("[vk] prepare: off, no DM_PIPELINE_CACHE (nowhere to keep its stamp)"); prep_over(); return NULL; }
    char desc[900]; uint64_t chain = prep_chain(desc, sizeof desc);
    uint8_t *g = NULL, *c = NULL, *f = NULL; nvn_hmap listed = {.klen = 16};
    size_t gn = prep_read_glist(&g), cn = prep_read_clist(&c, &listed);
    char sp[720], st[1400], rp[740], rt[200]; prep_stamp_path(sp, sizeof sp); snprintf(rp, sizeof rp, "%s.run", sp);
    uint64_t och = 0; long ogn = 0, ocn = 0; int ocomp = 0;
    int have = prep_read_small(sp, st, sizeof st) && prep_stamp_parse(st, &och, &ogn, &ocn, &ocomp);
    int need = prep_need(mode, have, och, ogn, ocn, ocomp, chain, (long)gn, (long)cn);
    int ends = prep_runs(prep_read_small(rp, rt, sizeof rt) > 0, rt, chain);
    long dc0 = vk_driver_disk_cache_bytes();
    if (need == PREP_NONE || need == PREP_RESTAMP) {
        if (need == PREP_RESTAMP) prep_stamp_write(chain, (long)gn, (long)cn, 1, desc);
        LOG("[vk] prepare: not needed (DM_VK_PREPARE=%d): the stamp %s matches this start (%s); the lists %zu graphics, %zu compute%s", mode, sp, desc, gn, cn,
            need == PREP_RESTAMP ? ", grown in play since it was written (their pipelines are in the driver's caches already): the stamp says the new sizes" : "");
        free(g); free(c); free(listed.keys); free(listed.vals); prep_over(); return NULL;
    }
    const char *why = !have ? "no stamp yet (the first start with it)" : mode >= 2 ? "DM_VK_PREPARE=2 (every start)" : need == PREP_RESUME ? "the last one did not finish (skipped, or stopped for memory)" : "the stamp was made for another driver, host build, SPIR-V set or translation switches";
    if (ends >= 2) {
        LOG("[RED] [vk] prepare: needed (%s), but each of the last %d starts ended while it held the game (a crash, a kill, the low-memory killer), so it is not run until the "
            "driver, the host or the SPIR-V set changes (%s); the lists run as before", why, ends, rp);
        free(g); free(c); free(listed.keys); free(listed.vals); prep_over(); return NULL;
    }
    // the work, in this order: what is kept first (the lists' heads, which the replay meets first), then what goes to the driver's disk cache only
    int disk = dc0 >= 0; size_t nall = 0, ndone = 0, fn = disk ? prep_read_fill(&f, &listed, need == PREP_ALL, &nall, &ndone) : 0;
    size_t glim = 3000; { const char *e = getenv("DM_VK_PREWARM"); if (e) glim = (size_t)strtoul(e, NULL, 10); }
    size_t clim = ck_lim(), gk = gn < glim ? gn : glim, ck = cn < clim ? cn : clim, gr = disk ? gn - gk : 0, cr = disk ? cn - ck : 0;
    g_pr_n = gk + ck + gr + cr + fn; g_pr_it = calloc(g_pr_n ? g_pr_n : 1, sizeof *g_pr_it);
    if (!g_pr_it) { free(g); free(c); free(f); free(listed.keys); free(listed.vals); prep_over(); return NULL; }
    size_t n = 0;
    for (size_t i = 0; i < gk; i++) g_pr_it[n++] = (prep_item){'g', 1, (uint32_t)i};
    for (size_t i = 0; i < ck; i++) g_pr_it[n++] = (prep_item){'c', 1, (uint32_t)i};
    for (size_t i = gk; i < gk + gr; i++) g_pr_it[n++] = (prep_item){'g', 0, (uint32_t)i};
    for (size_t i = ck; i < ck + cr; i++) g_pr_it[n++] = (prep_item){'c', 0, (uint32_t)i};
    for (size_t i = 0; i < fn; i++) g_pr_it[n++] = (prep_item){'f', 0, (uint32_t)i};
    g_pr_g = g; g_pr_c = c; g_pr_f = f; free(listed.keys); free(listed.vals);
    if (!n) { prep_stamp_write(chain, (long)gn, (long)cn, 1, desc); LOG("[vk] prepare: needed (%s), but there is nothing to build (no lists, no cs_keys.txt or all done)", why);
              free(g_pr_it); free(g); free(c); free(f); prep_over(); return NULL; }
    int nt = prep_threads(); if ((size_t)nt > n) nt = (int)n;
    LOG("[vk] prepare: needed, %s (%s): %zu to build on %d threads before the game goes on: graphics %zu kept (DM_VK_PREWARM) + %zu to the disk cache, compute list %zu kept "
        "(DM_VK_CS_PREWARM) + %zu to the disk cache, compute fill %zu (of cs_keys.txt's %zu, %zu done at earlier starts)%s; decided in %.2f s; %s", prep_need_name(need), why, n, nt,
        gk, gr, ck, cr, fn, nall, ndone, disk ? "" : "; the driver keeps no disk cache, so only the kept parts", (clock_gettime_nsec_np(CLOCK_MONOTONIC) - td) / 1e9, desc);
    // held from here: the run file first (a start that ends inside the hold is counted), then the stamp as begun, then the guest
    { char t[100]; prep_run_fmt(t, sizeof t, ends + 1, chain); prep_write_small(rp, t); }
    prep_stamp_write(chain, (long)gn, (long)cn, 0, desc);
    atomic_store(&g_prep.total, (long)n);
    if (!front_prep_hold(1)) {
        LOG("[vk] prepare: this front end cannot hold the game (no pause hold), so nothing is prepared and the lists run as before");
        remove(rp); free(g_pr_it); free(g); free(c); free(f); g_pr_it = NULL; prep_over(); return NULL; }
    uint64_t t0 = clock_gettime_nsec_np(CLOCK_MONOTONIC); atomic_store(&g_prep.t0, t0); atomic_store(&g_prep.state, 2);
    // under the lock, what the builds share and would otherwise make on the way: the driver's cache, the empty set layout, the pool set (decided as the replay's first pool
    // shader would decide it, once the game has said how many IDs its pools hold), and the session's first compute shader (g_cs_warm, as ck_entry and ck_fill wait for)
    pthread_mutex_lock(&g_bk);
    (void)pcache();
    if (!g_empty_dsl) { VkDescriptorSetLayoutCreateInfo ec = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO}; vkCreateDescriptorSetLayout(g_vk.dev, &ec, NULL, &g_empty_dsl); }
    if (!pool_known() && g_pool_texn > 0) (void)pool_on();
    for (size_t i = 0; i < n && !g_cs_warm && i < 64; i++) if (g_pr_it[i].kind != 'g') {
        const uint8_t *r = (g_pr_it[i].kind == 'c' ? g_pr_c : g_pr_f) + (size_t)g_pr_it[i].i * CK_REC; char key[17]; memcpy(key, r, 16); key[16] = 0; (void)sh_get(key); }
    pthread_mutex_unlock(&g_bk);
    atomic_store(&g_pc_hold, 1);   // the cache file's saves during play wait (pcache_made_n): this saves it itself, at most every 2 minutes
    g_pr_fout = disk && fn ? ck_fill_open("ab") : NULL;
    int cm0 = atomic_load(&g_cks.made), ch0 = atomic_load(&g_cks.had), cb0 = atomic_load(&g_cks.bad), co0 = atomic_load(&g_cks.out) + atomic_load(&g_cks.gskip);
    pthread_t th[CK_WMAX]; int up[CK_WMAX] = {0};
    for (int w = 0; w < nt; w++) { atomic_fetch_add(&g_pr_live, 1); if (!(up[w] = !pthread_create(&th[w], NULL, prep_worker, (void *)(intptr_t)w))) atomic_fetch_sub(&g_pr_live, 1); }
    uint64_t last_log = t0, last_save = t0;
    while (atomic_load(&g_pr_live) > 0) {   // the progress, every 10 s in the log, and the cache file every 2 minutes
        usleep(250000);
        uint64_t now = clock_gettime_nsec_np(CLOCK_MONOTONIC); long d = atomic_load(&g_prep.done);
        if (now - last_log >= 10000000000ull) { last_log = now; long long eta = prep_eta_ms(d, (long)n, (long long)prep_ms(now - t0)); char el[48] = "time left not known yet";
            if (eta >= 0) snprintf(el, sizeof el, "about %lld s left at this rate", eta / 1000);
            LOG("[vk] prepare: %ld of %zu built in %.0f s (made so far: graphics %d, compute list %d, fill %d), %ld MB available; %s", d, n, (now - t0) / 1e9, atomic_load(&g_prc.gmade),
                atomic_load(&g_cks.made) - cm0 + atomic_load(&g_prc.cmade), atomic_load(&g_prc.fmade), prep_avail_mb(), el); }
        if (now - last_save >= 120000000000ull) { last_save = now; if (pcache_room()) vkb_pipeline_cache_save(); }
    }
    for (int w = 0; w < nt; w++) if (up[w]) pthread_join(th[w], NULL);
    atomic_store(&g_pc_hold, 0);
    pthread_mutex_lock(&g_pr_fmu); if (g_pr_fout) { fclose(g_pr_fout); g_pr_fout = NULL; } pthread_mutex_unlock(&g_pr_fmu);
    long done = atomic_load(&g_prep.done); int stopped = atomic_load(&g_prep.stop);
    int complete = !stopped && (size_t)done >= n;   // (a Skip after the last shader changes nothing)
    int two = 2; if (atomic_compare_exchange_strong(&g_prep.state, &two, 3)) front_prep_hold(0);   // else Skip let it go already (vkb_prep_skip)
    int skipped = atomic_load(&g_prep.skip);
    uint64_t t1 = clock_gettime_nsec_np(CLOCK_MONOTONIC);
    vkb_pipeline_cache_save();
    if (complete) prep_stamp_write(chain, (long)gn, (long)cn, 1, desc);
    remove(rp);
    long dc1 = vk_driver_disk_cache_bytes();
    int cm = atomic_load(&g_cks.made) - cm0, ch = atomic_load(&g_cks.had) - ch0, cb = atomic_load(&g_cks.bad) - cb0, co = atomic_load(&g_cks.out) + atomic_load(&g_cks.gskip) - co0;
    LOG("[vk] prepare: %s after %.1f s, %ld of %zu built on %d threads: graphics %d made (%zu kept at most), %d there already, %d failed, %d left out; compute list kept %d made, %d "
        "there already, %d failed, %d left out; compute list to the disk cache %d made, %d failed, %d left out, %d not now (the pool set); fill %d made, %d failed, %d left out, "
        "%d not now; the driver's disk cache %ld -> %ld bytes; %s", complete ? "complete" : stopped ? "stopped for memory" : skipped ? "skipped" : "ended early", (t1 - t0) / 1e9, done, n, nt,
        atomic_load(&g_prc.gmade), gk, atomic_load(&g_prc.ghad), atomic_load(&g_prc.gbad), atomic_load(&g_prc.gout), cm, ch, cb, co, atomic_load(&g_prc.cmade), atomic_load(&g_prc.cbad),
        atomic_load(&g_prc.cout), atomic_load(&g_prc.clater), atomic_load(&g_prc.fmade), atomic_load(&g_prc.fbad), atomic_load(&g_prc.fout), atomic_load(&g_prc.flater), dc0, dc1,
        complete ? "stamp written: the next start goes straight on" : "no stamp: the next start prepares what is left, and the lists' low-priority runs go on with it now");
    if (g_ph_list) LOG("[vk] prepare: %llu pipelines in all hold scratch blocks: compiled into the cache but not kept, made again at their first use (DM_VK_PIPE_HEAVY)", (unsigned long long)g_ph_list);
    // the lists' runs count from zero (their line says what they did, not this)
    atomic_store(&g_cks.made, 0); atomic_store(&g_cks.had, 0); atomic_store(&g_cks.bad, 0); atomic_store(&g_cks.out, 0); atomic_store(&g_cks.gskip, 0); atomic_store(&g_cks.hv, 0);
    atomic_store(&g_cks.miss, 0); atomic_store(&g_cks.ld_off, 0); atomic_store(&g_cks.ld_on, 0); atomic_store(&g_cks.lost, 0); atomic_store(&g_cks.held, 0);
    atomic_store(&g_cks.held_max, 0); atomic_store(&g_cks.load, 0); atomic_store(&g_cks.build, 0);
    free(g_pr_it); g_pr_it = NULL; free(g_pr_g); free(g_pr_c); free(g_pr_f); g_pr_g = g_pr_c = g_pr_f = NULL;
    prep_over();
    return NULL;
}
// mtl_present at present 30, under g_bk: the preparation's thread, which starts the lists itself when it is over; or the lists now (DM_VK_PREPARE off)
static void prep_or_prewarm_start(void) {
    static int started; if (started++) return;
    pthread_t th;
    if (prep_mode() && !pthread_create(&th, NULL, prep_main, NULL)) { pthread_detach(th); return; }
    atomic_store(&g_prep.state, 3); prewarm_start();
}
// Gamepad.java's "Compiling shaders" screen (front_android.c nativePrepStatus): o = state (0 not yet decided, 1 deciding, 2 holding, 3 over or off), built, to build,
// ms since the hold began, ms left (-1 not known yet)
int vkb_prep_status(long long o[5]) {
    int s = prep_mode() ? atomic_load(&g_prep.state) : 3; long d = atomic_load(&g_prep.done), n = atomic_load(&g_prep.total); uint64_t t0 = atomic_load(&g_prep.t0);
    long long el = s >= 2 && t0 ? (long long)prep_ms((s == 3 && atomic_load(&g_prep.t1) ? atomic_load(&g_prep.t1) : clock_gettime_nsec_np(CLOCK_MONOTONIC)) - t0) : 0;
    o[0] = s; o[1] = d; o[2] = n; o[3] = el; o[4] = s == 2 ? prep_eta_ms(d, n, el) : 0;
    return s;
}
// Skip (the screen's button, a controller's B): the game goes on at once; the threads stop after the shader each is on (prep_main)
void vkb_prep_skip(void) {
    int two = 2; if (!atomic_compare_exchange_strong(&g_prep.state, &two, 3)) return;   // (whoever moves it off 2 lets the game go: this, or prep_main at the end)
    atomic_store(&g_prep.t1, clock_gettime_nsec_np(CLOCK_MONOTONIC)); atomic_store(&g_prep.skip, 1);
    LOG("[vk] prepare: skipped by the player at %ld of %ld; the game goes on now, the rest is built during play by the lists' low-priority threads and at the next start",
        atomic_load(&g_prep.done), atomic_load(&g_prep.total));
    front_prep_hold(0);
}
