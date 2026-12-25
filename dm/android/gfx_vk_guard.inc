#include <ucontext.h>
// ---- DM_NVN_SYNC_GUARD: an early SyncWait with the placed pools write-guarded until the GPU has run the frame ----
// Kirby Air Riders waits on the receipt of the frame it fenced a moment before (nvn_queue.inc nvn_sync_wait), and the GPU then idles while the game makes the next frame: on an
// AYN Thor a City Trial frame took 27-29 ms with the GPU busy 17-20 ms of it (12-15). DM_NVN_SYNC_ENCODED=1 returned once the receipt was encoded and gained about 4 ms a frame,
// but the game then rewrote memory the GPU still read in place (raw global memory, storage buffers bound in their placed pools: gfx_vk_gmem*.inc) and the GPU hung 7-8 times a
// race (torn lists, 107,265-instance draws; 11-22). Here the early return arms a guard first: every placed segment is made read-only, and a game thread writing one waits in
// the fault handler (gd_hook) until the GPU has completed the receipt's fence; a guard thread (vk-guard) waits for that fence, makes the segments writable again and puts back
// the dirty tracker's own protection (nvn_dirty_reprotect), then disarms. The game's reads are not held (a result the GPU writes in place is read as it is at that moment).
// The replay, completion and guard threads never wait here (the GPU's progress can depend on them): a write of theirs makes its page writable (gd_free) and goes on; their
// writes are ordered against the GPU already (gm_ip_write). A host write (a system call into a guarded page fails rather than faults: gd_prep) waits the same way.
// One window at a time: a SyncWait while the last is still armed waits as before. A wait in the handler longer than GD_CAP_MS gives up (a red line) and writes anyway.
// DM_NVN_SYNC_GUARD=1 (env.txt, or a game's android_defaults.txt; off by default)
enum { GD_MAX = 8192, GD_CAP_MS = 3000 };
static struct { uintptr_t lo, hi; } g_gd[GD_MAX];
static _Atomic int g_ngd, g_gd_armed;
static _Atomic uint64_t g_gd_fence;
static __thread int t_gd_free;   // replay / completion / guard thread
static uintptr_t g_gd_pg = 4096;
static pthread_mutex_t g_gd_mu = PTHREAD_MUTEX_INITIALIZER; static pthread_cond_t g_gd_cv = PTHREAD_COND_INITIALIZER;
static _Atomic uint64_t g_gd_arms, g_gd_busy, g_gd_arm_ns, g_gd_dis_ns, g_gd_faults, g_gd_wait_ns, g_gd_free, g_gd_preps, g_gd_reprot, g_gd_caps, g_gd_segs, g_gd_win_ns;
// DM_NVN_SYNC_GUARD=2: only the pages chunks still to run use in place are guarded: read by a binding (gm_seg rd / frd stamps past the chunks done) or written in place
// (an in-place write-back entry of a chunk in flight or being recorded). Raw loads and stores through pointers are not seen: a page only they reach is not guarded
static int guard_on(void) { static int v = -1; if (v < 0) { const char *e = getenv("DM_NVN_SYNC_GUARD"); v = e && (*e == '1' || *e == '2') && !vk_safe() ? *e - '0' : 0;
    if (v) LOG("[vk] DM_NVN_SYNC_GUARD=%d: SyncWait on a frame's receipt ends once it is encoded, %s write-guarded until the GPU has run it", v, v == 2 ? "the placed pages chunks in flight use in place" : "the placed pools"); } return v; }
static uint64_t g_gd_pages; static _Atomic uint64_t g_gd_none;
static int gd_add(int n, uintptr_t lo, uintptr_t hi) {   // a range into g_gd (built in no order; gd_sort after)
    lo &= ~(g_gd_pg - 1); hi = (hi + g_gd_pg - 1) & ~(g_gd_pg - 1);
    if (hi <= lo) return n;
    if (n && g_gd[n - 1].hi >= lo && g_gd[n - 1].lo <= lo) { if (hi > g_gd[n - 1].hi) g_gd[n - 1].hi = hi; return n; }
    if (n >= GD_MAX) return n;
    g_gd[n].lo = lo; g_gd[n].hi = hi; return n + 1;
}
static int gd_cmp(const void *a, const void *b) { uintptr_t x = *(const uintptr_t *)a, y = *(const uintptr_t *)b; return x < y ? -1 : x > y; }
static int gd_sort(int n) {   // sorted by lo, overlaps merged
    qsort(g_gd, (size_t)n, sizeof g_gd[0], gd_cmp);
    int k = 0; for (int i = 0; i < n; i++) { if (k && g_gd[k - 1].hi >= g_gd[i].lo) { if (g_gd[i].hi > g_gd[k - 1].hi) g_gd[k - 1].hi = g_gd[i].hi; } else g_gd[k++] = g_gd[i]; }
    return k;
}
static int gd_hot(void) {   // DM_NVN_SYNC_GUARD=2's pages; callers hold g_gm_pl
    pthread_mutex_lock(&g_cmu); uint64_t done = g_seq_done; int n = 0;
    for (int f = 0; f < g_fifo_n; f++) { const chunk *c = g_fifo[f]; for (int i = 0; i < c->nwb; i++) if (c->wb[i].inpl) n = gd_add(n, (uintptr_t)c->wb[i].dst, wb_end(&c->wb[i])); }
    pthread_mutex_unlock(&g_cmu);
    // (C, the chunk being recorded, is the replay's own: not read from this thread. Its work comes after the receipt's fence, which the submitted chunks reach)
    pthread_mutex_lock(&g_gm_mu);
    for (int i = 0; i < g_ngm; i++) { const gm_seg *s = &g_gm[i]; if (!s->rd) continue;
        size_t np = (s->hi - s->lo) >> 12, run = 0; int open = 0;
        for (size_t p = 0; p <= np; p++) {
            int hot = p < np && (s->rd[p] > done || (s->frd && s->frd[p] > done));
            if (hot) { if (!open) { run = p; open = 1; } continue; }
            if (open) { n = gd_add(n, s->lo + (run << 12), s->lo + (p << 12)); g_gd_pages += p - run; open = 0; } } }
    pthread_mutex_unlock(&g_gm_mu);
    return gd_sort(n);
}
void mtl_guard_thread_free(void) { t_gd_free = 1; }   // the queue replay (nvn_queue.inc nq_worker)
static uint64_t gd_now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec * 1000000000ull + (uint64_t)t.tv_nsec; }
static int gd_find(uintptr_t a) {   // signal-handler safe: the table is written only while disarmed
    int lo = 0, hi = atomic_load(&g_ngd);
    while (lo < hi) { int m = (lo + hi) / 2; if (g_gd[m].hi <= a) lo = m + 1; else hi = m; }
    return lo < atomic_load(&g_ngd) && g_gd[lo].lo <= a;
}
static int gd_wait(void) {   // a game thread: until disarmed, or GD_CAP_MS (0: gave up). Signal-handler safe
    uint64_t t0 = gd_now();
    while (atomic_load(&g_gd_armed)) {
        if (gd_now() - t0 > (uint64_t)GD_CAP_MS * 1000000ull) { atomic_fetch_add(&g_gd_caps, 1); return 0; }
        sched_yield(); }
    atomic_fetch_add(&g_gd_wait_ns, gd_now() - t0); return 1;
}
// DM_NVN_SYNC_GUARD's notes (12-16): the game's writes that waited, page and writing instruction, the first GD_NOTE distinct pairs, logged by the guard thread once disarmed
enum { GD_NOTE = 48 };
static struct { uintptr_t pg, pc, lr; uint32_t n; } g_gdn[GD_NOTE]; static _Atomic int g_ngdn; static int g_gdn_logged;
static void gd_note(uintptr_t a, void *uc) {   // signal-handler safe (lock-free append; a pair seen before only counted)
    uintptr_t pc = uc ? (uintptr_t)((ucontext_t *)uc)->uc_mcontext.pc : 0, lr = uc ? (uintptr_t)((ucontext_t *)uc)->uc_mcontext.regs[30] : 0, pg = a & ~(uintptr_t)4095;
    int n = atomic_load(&g_ngdn); for (int i = 0; i < n && i < GD_NOTE; i++) if (g_gdn[i].pg == pg && g_gdn[i].pc == pc && g_gdn[i].lr == lr) { g_gdn[i].n++; return; }
    int k = atomic_fetch_add(&g_ngdn, 1); if (k < GD_NOTE) { g_gdn[k].pg = pg; g_gdn[k].pc = pc; g_gdn[k].lr = lr; g_gdn[k].n = 1; }
}
static void gd_note_log(void) {   // the guard thread
    int n = atomic_load(&g_ngdn); if (n > GD_NOTE) n = GD_NOTE;
    if (n <= g_gdn_logged || (g_gdn_logged && n < GD_NOTE)) return;   // once at 8 notes, then once full
    if (!g_gdn_logged && n < 8) return;
    for (int i = 0; i < n; i++) {
        int seg = -1; uintptr_t sl = 0; pthread_mutex_lock(&g_gm_mu); for (int j = 0; j < g_ngm; j++) if (g_gm[j].lo <= g_gdn[i].pg && g_gdn[i].pg < g_gm[j].hi) { seg = j; sl = g_gm[j].lo; break; } pthread_mutex_unlock(&g_gm_mu);
        LOG("[vk] guard note %d: game write to page %#llx (placed piece %d +%#llx) from pc %#llx lr %#llx, %u times", i, (unsigned long long)g_gdn[i].pg, seg, (unsigned long long)(g_gdn[i].pg - sl), (unsigned long long)g_gdn[i].pc, (unsigned long long)g_gdn[i].lr, g_gdn[i].n); }
    g_gdn_logged = n;
}
static int gd_hook(void *addr, int is_write, void *uc) {
    if (!is_write || !atomic_load(&g_gd_armed)) return 0;
    uintptr_t a = (uintptr_t)addr & 0x00ffffffffffffffull;
    if (!gd_find(a)) return 0;
    if (!t_gd_free) { gd_note(a, uc); gwp_add(a & ~(uintptr_t)4095); }
    if (t_gd_free || !gd_wait()) {   // passes: its page writable now, unless the dirty tracker holds it (its own fault comes next and unprotects it)
        if (nvn_dirty_holds(a)) return 0;
        mprotect((void *)(a & ~(g_gd_pg - 1)), g_gd_pg, PROT_READ | PROT_WRITE); atomic_fetch_add(&g_gd_free, 1); return 1; }
    atomic_fetch_add(&g_gd_faults, 1);
    return 1;   // written again on the page made writable (or the tracker's fault)
}
static void gd_prep(void *addr, size_t len) {   // the host is about to write guest memory itself
    if (!len || !atomic_load(&g_gd_armed)) return;
    uintptr_t a = (uintptr_t)addr & 0x00ffffffffffffffull, e = a + len; int hit = 0;
    for (uintptr_t p = a & ~(g_gd_pg - 1); p < e && !hit; p += g_gd_pg) hit = gd_find(p);
    if (!hit) return;
    atomic_fetch_add(&g_gd_preps, 1);
    if (!t_gd_free && gd_wait()) return;
    uintptr_t lo = a & ~(g_gd_pg - 1), hi = (e + g_gd_pg - 1) & ~(g_gd_pg - 1);
    mprotect((void *)lo, hi - lo, PROT_READ | PROT_WRITE);   // (the tracker's own pre-write hook releases and stamps the pages it holds)
}
static void *gd_thread(void *arg) {
    (void)arg; pthread_setname_np(pthread_self(), "vk-guard"); t_gd_free = 1;
    pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
    for (;;) {
        pthread_mutex_lock(&g_gd_mu); while (!atomic_load(&g_gd_armed)) pthread_cond_wait(&g_gd_cv, &g_gd_mu); pthread_mutex_unlock(&g_gd_mu);
        uint64_t f = atomic_load(&g_gd_fence), t0 = gd_now();
        while (!mtl_wait(f, 1000000000ull)) {}
        uint64_t t1 = gd_now(), rp = 0;
        pthread_mutex_lock(&g_gm_pl);
        int n = atomic_load(&g_ngd);
        for (int i = 0; i < n; i++) { mprotect((void *)g_gd[i].lo, g_gd[i].hi - g_gd[i].lo, PROT_READ | PROT_WRITE); rp += nvn_dirty_reprotect(g_gd[i].lo, g_gd[i].hi); }
        gd_note_log();
        atomic_store(&g_gd_armed, 0);
        pthread_mutex_unlock(&g_gm_pl);
        uint64_t t2 = gd_now();
        atomic_fetch_add(&g_gd_dis_ns, t2 - t1); atomic_fetch_add(&g_gd_win_ns, t1 - t0); atomic_fetch_add(&g_gd_reprot, rp);
    }
    return NULL;
}
void gd_setup_ext(void) {   // at the replay's first use of the device (chunks_init), before the game's frames: the fault hook goes first, ahead of the dirty tracker's
    if (!guard_on()) return;
    g_gd_pg = (uintptr_t)getpagesize();
    dm_fault_hook_register_first(gd_hook); dm_guest_write_prep_register(gd_prep);
    pthread_t th; if (!pthread_create(&th, NULL, gd_thread, NULL)) pthread_detach(th);
}
static void gd_stat(void) {
    uint64_t k = atomic_load(&g_gd_arms); if (!k) return;
    LOG("[vk] DM_NVN_SYNC_GUARD: %llu early SyncWaits (%llu more waited as before: the last window still armed); %.1f ranges guarded (%.0f hot pages), arming %.3f ms, GPU left %.2f ms after it, "
        "disarming %.3f ms (%.1f tracker runs protected again) a window, %llu ended early with nothing to guard; game writes that waited %llu (%.2f ms each), host writes %llu, replay/completion writes passed %llu, gave up after %d ms %llu",
        (unsigned long long)k, (unsigned long long)atomic_load(&g_gd_busy), (double)atomic_load(&g_gd_segs) / k, (double)g_gd_pages / k, atomic_load(&g_gd_arm_ns) / 1e6 / k, atomic_load(&g_gd_win_ns) / 1e6 / k,
        atomic_load(&g_gd_dis_ns) / 1e6 / k, (double)atomic_load(&g_gd_reprot) / k, (unsigned long long)atomic_load(&g_gd_none), (unsigned long long)atomic_load(&g_gd_faults),
        atomic_load(&g_gd_faults) ? atomic_load(&g_gd_wait_ns) / 1e6 / atomic_load(&g_gd_faults) : 0.0, (unsigned long long)atomic_load(&g_gd_preps), (unsigned long long)atomic_load(&g_gd_free),
        GD_CAP_MS, (unsigned long long)atomic_load(&g_gd_caps));
    if (atomic_load(&g_gd_caps)) { static int red; if (!red++) LOG("[RED] [vk] DM_NVN_SYNC_GUARD: a game write waited %d ms for the GPU and was let through", GD_CAP_MS); }
}
// nvn_queue.inc nvn_sync_wait: the receipt's fence is encoded and the GPU has not run it. 1: armed, the wait may end now; 0: wait as before
int mtl_guard_arm(uint64_t fence) {
    if (!guard_on() || atomic_load(&g_done) >= fence) return 0;
    if (atomic_load(&g_gd_armed)) { atomic_fetch_add(&g_gd_busy, 1); return 0; }
    uint64_t t0 = gd_now();
    pthread_mutex_lock(&g_gm_pl);
    int n = 0;
    if (guard_on() == 2) n = gd_hot();
    else { pthread_mutex_lock(&g_gm_mu);
        for (int i = 0; i < g_ngm && n < GD_MAX; i++) {
            uintptr_t lo = g_gm[i].lo & ~(g_gd_pg - 1), hi = (g_gm[i].hi + g_gd_pg - 1) & ~(g_gd_pg - 1);
            if (n && g_gd[n - 1].hi >= lo) { if (hi > g_gd[n - 1].hi) g_gd[n - 1].hi = hi; } else { g_gd[n].lo = lo; g_gd[n].hi = hi; n++; } }
        pthread_mutex_unlock(&g_gm_mu); }
    if (!n) { pthread_mutex_unlock(&g_gm_pl); if (guard_on() != 2) return 0;
        atomic_fetch_add(&g_gd_none, 1); return 1; }   // =2 and nothing in flight uses a placed page in place: nothing to guard
    atomic_store(&g_ngd, n); atomic_store(&g_gd_fence, fence);
    pthread_mutex_lock(&g_gd_mu); atomic_store(&g_gd_armed, 1); pthread_cond_signal(&g_gd_cv); pthread_mutex_unlock(&g_gd_mu);   // armed before the protection lands: the faults it makes are known
    for (int i = 0; i < n; i++) mprotect((void *)g_gd[i].lo, g_gd[i].hi - g_gd[i].lo, PROT_READ);
    pthread_mutex_unlock(&g_gm_pl);
    atomic_fetch_add(&g_gd_arm_ns, gd_now() - t0); atomic_fetch_add(&g_gd_segs, (uint64_t)n);
    if (!(atomic_fetch_add(&g_gd_arms, 1) % 600) && atomic_load(&g_gd_arms) > 1) gd_stat();
    return 1;
}
