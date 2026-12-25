// ---- Storage buffers bound in their placed pools (DM_VK_INPLACE) ----
// A storage buffer a shader only reads was copied into the arena once per chunk and compared whole with that copy at every later draw of the chunk (ucopy), unless the
// geometry cache kept it (sb_keep: up to 8 MB, and not written by the game in two frames running). Ocarina of Time's Kokiri Forest reads buffers the game writes every frame:
// on the Galaxy Z Fold 8 that compare was 83% of the replay thread (simpleperf: __memcmp_aarch64 under ucopy, stage_set's read-only storage buffer line), and the copies
// about 165 MB a second to the arena and as much again to the shadows. A placed pool's pages are the GPU's own memory (gfx_vk_gmem.inc), so such a buffer is bound as the
// piece's VkBuffer at its offset: no copy and no compare, and the GPU reads what the game wrote, as on the console.
// - The GPU reads it when it runs, not when the replay records. The game's own writes are ordered by its fences, which complete when the GPU has run the work before them
//   (mtl_sub_commit), as on the console. The replay's writes are not: it writes guest memory on the CPU while it records (uniform buffer updates, small copies and fills:
//   mem_view), and a draw recorded before that write and still to run would read the new bytes. So each page read in place keeps the chunk that last read it (gm_seg rd),
//   and a write by the replay to such a page waits for that chunk first (gm_ip_write: the chunk being recorded is submitted and waited for, one in flight waited for).
//   Write-backs, linear render targets' and large copies land in guest memory when their chunk completes, after everything recorded before them has run; a draw recorded
//   after them lands them first when it reads their range (draw_view), and a dispatch's pending write is bound on the GPU instead (sb_fwd), as before.
// - Not in place: a buffer in no placed piece (raw global memory off, a pool the game never took a buffer address in), one that crosses two pieces, and one at an offset
//   that is not a multiple of minStorageBufferOffsetAlignment. One the shader writes is in place too (gm_inplace_w, below).
// DM_VK_INPLACE=0 (env.txt): copied as before
static int ip_on(void) { static int v = -1; if (v < 0) { const char *e = getenv("DM_VK_INPLACE"); v = !(e && *e == '0'); if (!v) LOG("[vk] DM_VK_INPLACE=0: read-only storage buffers in placed pools are copied as before"); } return v; }
static uint64_t g_ip_binds, g_ip_bytes, g_ip_span, g_ip_unal, g_ip_wcur, g_ip_wfly, g_ip_wfree, g_ip_wnone;
static int g_ip_any;   // a buffer was bound in place (the replay's writes look only then)
static int gm_seg_at(uintptr_t a) {   // the piece holding a, or -1 (caller holds g_gm_mu)
    int lo = 0, hi = g_ngm - 1;
    while (lo <= hi) { int m = (lo + hi) / 2; if (a < g_gm[m].lo) hi = m - 1; else if (a >= g_gm[m].hi) lo = m + 1; else return m; }
    return -1;
}
// a read-only storage buffer [addr, addr + n): 1 with *b, *off, *range the piece's buffer to bind; 0: copy it as before. The replay's thread, under g_bk, with a chunk open
// al: the binding's offset alignment (a storage buffer's for gm_inplace; 4 for an indirect dispatch's arguments, vk_dispatch)
static int gm_inplace_al(uint64_t addr, size_t n, VkDeviceSize al, VkBuffer *b, VkDeviceSize *off, VkDeviceSize *range) {
    if (!n || n > g_vk.props.limits.maxStorageBufferRange || !C || (!g_ngm && !atomic_load(&g_lz_any)) || !ip_on() || !gm_on()) return 0;   // (nothing placed yet but chunked pools: a binding may place its chunks)
    static struct { uint64_t a, n, seq; } memo[512];   // the stamps already made by this chunk: a buffer is often bound by many draws of one chunk
    unsigned h = (unsigned)((addr >> 6) ^ (addr >> 17) ^ n) & 511;
    if (!al) al = 1;
    pthread_mutex_lock(&g_gm_mu);
    int i = gm_seg_at((uintptr_t)addr);
    if (i < 0) {   // in a chunked pool, its chunks not placed yet: placed now, for this binding (gfx_vk_gmem_lazy.inc)
        pthread_mutex_unlock(&g_gm_mu);
        if (!gm_lazy_bind(addr, n)) return 0;
        pthread_mutex_lock(&g_gm_mu);
        if ((i = gm_seg_at((uintptr_t)addr)) < 0) { pthread_mutex_unlock(&g_gm_mu); return 0; } }
    const gm_seg *s = &g_gm[i]; VkDeviceSize o = (VkDeviceSize)(addr - s->lo);
    if (addr + n > s->hi) { pthread_mutex_unlock(&g_gm_mu); g_ip_span++; gm_lazy_cross(addr); return 0; }   // (a chunked pool: made one allocation at the next submission, gfx_vk_gmem_lazy.inc)
    if (o % al) { pthread_mutex_unlock(&g_gm_mu); g_ip_unal++; return 0; }
    if (s->rd && !(memo[h].a == addr && memo[h].n == n && memo[h].seq == C->seq)) {
        uint64_t sq = C->seq; for (size_t p = (size_t)(o >> 12), e = (size_t)((o + n - 1) >> 12); p <= e; p++) s->rd[p] = sq;
        memo[h].a = addr; memo[h].n = n; memo[h].seq = sq;
    }
    VkDeviceSize r = (n + 15) & ~(VkDeviceSize)15; if (o + r > (VkDeviceSize)(s->hi - s->lo)) r = n;   // bound to the 16-byte range, as the copies are, within the piece
    *b = s->b; *off = o; *range = r;
    pthread_mutex_unlock(&g_gm_mu);
    g_ip_binds++; g_ip_bytes += n; g_ip_any = 1; haz_mark(HZ_RD);   // (DM_NVN_SYNC_PROBE: the GPU reads or writes guest memory itself when the chunk runs)
    return 1;
}
// A storage buffer the shader writes, in a placed pool: bound there too, with a write-back that copies nothing (wb_t inpl). CPU reads of its range wait for its chunk as they did
// for the copy's write-back (chunk_hits), a later dispatch reads it on the GPU from the piece (fwd_hit), and when the chunk completes its pages are prepared (chunk_done:
// counted as written, so a kept copy or a texture over them is made again, and writable). It was copied into the arena with a snapshot, and written back by comparing the
// two: in Kokiri Forest about 101 write-backs and 49 MB a frame, copied twice by the replay thread and compared by the completion thread (13.9 ms a frame).
// DM_VK_INPLACE_WRITE=0 (env.txt): written ones copied and written back as before
static int ip_w_on(void) { static int v = -1; if (v < 0) { const char *e = getenv("DM_VK_INPLACE_WRITE"); v = !(e && *e == '0'); if (!v) LOG("[vk] DM_VK_INPLACE_WRITE=0: written storage buffers are copied and written back as before"); } return v; }
static uint64_t g_ip_wbinds, g_ip_wbytes;
// DM_VK_UB_INPLACE=1 (env.txt; off by default): a game uniform buffer in a placed pool is bound there, as a read-only storage buffer is: no copy into the arena, no shadow and no
// compare (ucopy). The replay's own writes are ordered as for storage buffers (gm_ip_write: one to a page read in place waits for that chunk, so a buffer on a page the replay
// wrote lately, mvw_hit, is copied rather than made to wait). The game's are not: the GPU reads the buffer when the chunk runs, and Ocarina of Time, ahead of the replay,
// rewrites some uniform buffers before then, so only one the game has left alone is bound in place (ub_stable.h, below): DM_VK_UB_INPLACE_CHECK then found none of 1.7 million
// changed before their chunk completed, against 573 of 7.7 million when every buffer was bound in place. Off because in that game it saves nothing: most of its uniform buffers
// are written every frame, so only a few percent of its binds qualify, and the replay thread measured +0.6 +/- 0.6 ms a frame with it on (1.8 ms less with every buffer in place)
static int ub_inpl_on(void) { static int v = -1; if (v < 0) { const char *e = getenv("DM_VK_UB_INPLACE"); v = e && *e == '1'; if (v) LOG("[vk] DM_VK_UB_INPLACE=1: uniform buffers in placed pools the game has left alone are bound in place"); } return v; }
static int mvw_hit(uint64_t a, uint64_t n);   // gfx_vk.c
static uint64_t g_ub_inpl, g_ub_inpl_mvw;   // uniform buffers bound in place; not, on a page the replay wrote lately
// DM_VK_UB_INPLACE_CHECK=1 (env.txt; a diagnostic, slow): each uniform buffer bound in place keeps its bytes at the bind (once a chunk per address and size), and the chunk compares
// them with guest memory when it completes, before its own writes land. One that changed was written while the chunk's draws could still read it, where a copy made at the bind
// would have kept the bytes it had then: counted, the first 8 logged
static int ub_inpl_check(void) { static int v = -1; if (v < 0) { const char *e = getenv("DM_VK_UB_INPLACE_CHECK"); v = e && *e == '1'; if (v) LOG("[vk] DM_VK_UB_INPLACE_CHECK=1: uniform buffers bound in place are compared with their bytes at the bind when their chunk completes"); } return v; }
static _Atomic uint64_t g_ubk_n, g_ubk_diff, g_ubk_gone;   // compared; changed; in no pool by then (not compared)
static void ubk_note(uint64_t addr, size_t n) {
    static struct { uint64_t a, n, seq; } memo[1024]; unsigned h = (unsigned)((addr >> 4) ^ (addr >> 16) ^ n) & 1023;
    if (memo[h].a == addr && memo[h].n == n && memo[h].seq == C->seq) return;
    size_t need = C->nubk + 16 + ((n + 7) & ~(size_t)7);
    if (need > C->cubk) { size_t c = need * 2 > 65536 ? need * 2 : 65536; uint8_t *p = realloc(C->ubk, c); if (!p) return; C->ubk = p; C->cubk = c; }
    uint8_t *d = C->ubk + C->nubk; uint64_t nn = n; memcpy(d, &addr, 8); memcpy(d + 8, &nn, 8); memcpy(d + 16, (const void *)(uintptr_t)addr, n); C->nubk = need;
    memo[h].a = addr; memo[h].n = n; memo[h].seq = C->seq;
}
static void ub_inpl_verify(chunk *c) {   // the completion thread, first in chunk_done
    for (size_t k = 0; k + 16 <= c->nubk;) { uint64_t a, n; memcpy(&a, c->ubk + k, 8); memcpy(&n, c->ubk + k + 8, 8);
        if (!mtl_addr(a, n, NULL, NULL)) atomic_fetch_add(&g_ubk_gone, 1);
        else if (atomic_fetch_add(&g_ubk_n, 1), memcmp((const void *)(uintptr_t)a, c->ubk + k + 16, n)) { uint64_t d = atomic_fetch_add(&g_ubk_diff, 1);
            if (d < 8) LOG("[RED] [vk] DM_VK_UB_INPLACE_CHECK: the uniform buffer at %#llx (%llu bytes) bound in place in chunk %llu changed before the chunk completed", (unsigned long long)a, (unsigned long long)n, (unsigned long long)c->seq); }
        k += 16 + ((n + 7) & ~7ull); }
    c->nubk = 0;
}
// Only a buffer the game has left alone is bound in place (ub_stable.h: its pages stamped and write-protected at its first bind, and none written for UBS_STABLE presents since).
// One the game rewrites every frame stays a copy, at a fault every UBS_BACKOFF presents
static const void *ubs_span(const void *a, size_t n) { return nvn_dirty_span(a, n); }
static uint64_t ubs_now(void) { return nvn_dirty_now(); }
static const ubs_ops g_ubs_ops = {ubs_span, ubs_now, nvn_dirty_protect_span, nvn_dirty_since_span};
enum { UBS_N = 16384 };
static ubs_ent g_ubs[UBS_N]; static uint64_t g_ubs_st[3];   // entries made, buffers found written, binds copied while still within UBS_STABLE
static int ub_inplace(uint64_t addr, size_t n, VkBuffer *b, VkDeviceSize *off, size_t *range) {
    if (!ub_inpl_on() || !n || n > g_vk.props.limits.maxUniformBufferRange) return 0;
    if (mvw_hit(addr, n)) { g_ub_inpl_mvw++; return 0; }
    if (!ubs_look(ubs_slot(g_ubs, UBS_N - 1, addr, n), &g_ubs_ops, addr, n, atomic_load(&g_presents), g_ubs_st)) return 0;
    VkDeviceSize r; if (!gm_inplace_al(addr, n, g_vk.props.limits.minUniformBufferOffsetAlignment, b, off, &r)) return 0;
    g_ip_binds--; g_ip_bytes -= n; g_ub_inpl++;   // (counted here, not as a storage buffer)
    if (ub_inpl_check()) ubk_note(addr, n);
    *range = r > g_vk.props.limits.maxUniformBufferRange ? n : (size_t)r;
    return 1;
}
static int gm_inplace(uint64_t addr, size_t n, VkBuffer *b, VkDeviceSize *off, VkDeviceSize *range) {
    return gm_inplace_al(addr, n, g_vk.props.limits.minStorageBufferOffsetAlignment, b, off, range);
}
static int gm_inplace_w(uint64_t addr, size_t n, int cs, VkBuffer *b, VkDeviceSize *off, VkDeviceSize *range) {
    if (!ip_w_on() || !gm_inplace(addr, n, b, off, range)) return 0;
    g_ip_binds--; g_ip_bytes -= n;   // (counted as written, not read)
    wb_t *w = wb_add(); if (!w) return 0;
    *w = (wb_t){0, (size_t)*off, n, 1, n, n, (uint8_t *)(uintptr_t)addr, NULL, cs}; w->ipb = *b; w->inpl = 1;
    if (cs) C->nfwd++; else C->nipw++;   // a draw's: read where it lies by a later dispatch (gfx_vk_draw.inc fwd_hit)
    C->ip_wr = 1; g_ip_wbinds++; g_ip_wbytes += n;
    return 1;
}
// A small buffer fill (nvnCommandBufferClearBuffer) over memory the GPU still writes in place (a storage buffer written in its placed pool, raw stores), recorded as a fill on
// the GPU in that pool, after a full barrier, instead of a fill on the CPU: the CPU's had to wait until the chunk holding the write completed (mem_view: the chunk submitted and
// waited for), which Ocarina of Time met once a frame in Kokiri Forest, about 10 ms of the replay thread's wall time a frame on a Galaxy Z Fold 8 with the GPU drained. Its
// entry is an in-place write-back as gm_inplace_w makes (CPU reads of the range wait for the chunk, later dispatches read it in the pool, and its pages count as written when the
// chunk completes). Only when every pending write over the range lands in place: one that lands from a copy afterwards (an arena write-back, a queued copy) would land over the
// GPU's fill, so the CPU waits for it and fills, as before. DM_VK_FILL_GPU=0 (env.txt): every small fill on the CPU, as before
static int fill_target(uintptr_t lo, uintptr_t hi, VkBuffer *b, VkDeviceSize *o);   // gfx_vk.c
static int fill_gpu_on(void) { static int v = -1; if (v < 0) { const char *e = getenv("DM_VK_FILL_GPU"); v = !(e && *e == '0'); if (!v) LOG("[vk] DM_VK_FILL_GPU=0: small buffer fills are made on the CPU"); } return v; }
static uint64_t g_fill_gpu, g_fill_arena, g_fill_rd;   // fills made on the GPU in place / in a write-back's arena copy / in place behind readers only (DM_VK_FILL_RD_GPU)
// DM_VK_FILL_RD_GPU=1 (env.txt, or a game's android_defaults.txt; off by default): a small fill over placed pages that only chunks still to run READ in place (bound by
// gm_inplace_al, or read through forwarding), with no write pending over them at all, is recorded on the GPU in the pool after a full barrier as the in-place case above is,
// instead of the CPU fill waiting for those readers (gm_ip_write: submit_wait / seq_wait). The barrier orders the fill after every command submitted earlier on the queue, so
// the readers still see the old bytes. Kirby Air Riders' City Trial on an AYN Thor (12-15, run rp2): about one such fill a frame waited for a chunk in flight, 5.0 s of the
// replay thread's 25 s (about 6 ms a frame, the game waiting in SyncWait and the GPU drained meanwhile)
static int fill_rd_on(void) { static int v = -1; if (v < 0) { const char *e = getenv("DM_VK_FILL_RD_GPU"); v = e && *e == '1'; if (v) LOG("[vk] DM_VK_FILL_RD_GPU=1: small fills over pages only read by chunks still to run are made on the GPU"); } return v; }
static int range_pending(uintptr_t lo, uintptr_t hi);   // gfx_vk.c
static int gm_rd_pending(uintptr_t lo, uintptr_t hi);   // below: a chunk still to run reads [lo, hi) in place
static int gm_fill_gpu(uint64_t dst, uint64_t n, uint32_t value) {
    if (!fill_gpu_on() || !n || ((dst | n) & 3) || vk_safe() || !cur()) return 0;
    VkBuffer b; VkDeviceSize off, rng;
    int k = fill_target((uintptr_t)dst, (uintptr_t)(dst + n), &b, &off), rdo = 0;
    if (!k && fill_rd_on() && !range_pending((uintptr_t)dst, (uintptr_t)(dst + n)) && gm_rd_pending((uintptr_t)dst, (uintptr_t)(dst + n))) k = 2, rdo = 1;   // readers only
    if (!k) return 0;   // nothing pending over it (the CPU fill waits for nothing), or a write the fill can't follow on the GPU
    if (k == 1) {   // in the write-back's arena copy, which lands it with the rest: the write-back already makes CPU reads of the range wait and later dispatches read the copy
        if (off & 3) return 0;
        VkCommandBuffer c = cb(); if (!c) return 0;   // (outside the pass; a run of dispatches closed)
        cb_barrier(); vkCmdFillBuffer(c, b, off, n, value); cb_barrier();
        g_fill_arena++; return 1; }
    if (!gm_on()) return 0;
    pthread_mutex_lock(&g_gm_mu); int placed = gm_seg_at((uintptr_t)dst) >= 0; pthread_mutex_unlock(&g_gm_mu);
    if (!placed) return 0;   // (a chunk's raw stores reach only placed memory: none is placed for the fill)
    if (!gm_inplace_al(dst, n, 4, &b, &off, &rng)) return 0;
    VkCommandBuffer c = cb(); if (!c) return 0;
    wb_t *w = wb_add(); if (!w) return 0;
    *w = (wb_t){0, (size_t)off, n, 1, n, n, (uint8_t *)(uintptr_t)dst, NULL, 1}; w->ipb = b; w->inpl = 1; C->nfwd++; C->ip_wr = 1;
    cb_barrier(); vkCmdFillBuffer(c, b, off, n, value); cb_barrier();
    if (rdo) { if (!(++g_fill_rd & 1023)) LOG("[vk] DM_VK_FILL_RD_GPU: %llu small fills made on the GPU behind chunks that read them", (unsigned long long)g_fill_rd); }
    else g_fill_gpu++;
    return 1;
}
// A large buffer fill (COP_MIN or more: queued for the completion thread, cop_add) into a placed pool, recorded on the GPU in the pool instead, as gm_fill_gpu records a small one
// there: an in-place write-back entry (CPU reads of the range wait for the chunk; later shaders read the pool, fwd_find). Queued, any read of the range by a later draw of the
// chunk being recorded submitted it and waited (ranges_view_): Kirby Air Riders on an AYN Thor clears a 4 MB buffer about once a race frame and draws read from it after,
// about 6,900 waits for the GPU in 7 minutes of races. Only when nothing pending over the range lands after the fill (an arena write-back or a queued copy would land over
// it): every pending write over it in place, or none. DM_VK_FILL_BIG_GPU=1 (env.txt, or a game's android_defaults.txt; off by default)
static int fill_big_on(void) { static int v = -1; if (v < 0) { const char *e = getenv("DM_VK_FILL_BIG_GPU"); v = e && *e == '1'; if (v) LOG("[vk] DM_VK_FILL_BIG_GPU=1: large buffer fills into placed pools are made on the GPU there"); } return v; }
static int range_pending(uintptr_t lo, uintptr_t hi);   // gfx_vk.c
static uint64_t g_fbig[3];   // made on the GPU; left to the completion thread: not placed whole, a pending write it cannot follow
static int gm_fill_big(uint64_t dst, uint64_t n, uint32_t value) {
    if (!fill_big_on() || !n || ((dst | n) & 3) || vk_safe() || !cur() || !gm_on()) return 0;
    VkBuffer b; VkDeviceSize off, rng;
    if (range_pending((uintptr_t)dst, (uintptr_t)(dst + n)) && fill_target((uintptr_t)dst, (uintptr_t)(dst + n), &b, &off) != 2) { g_fbig[2]++; return 0; }
    pthread_mutex_lock(&g_gm_mu); int i = gm_seg_at((uintptr_t)dst), whole = i >= 0 && dst + n <= g_gm[i].hi; pthread_mutex_unlock(&g_gm_mu);
    if (!whole || !gm_inplace_al(dst, n, 4, &b, &off, &rng)) { g_fbig[1]++; return 0; }
    g_ip_binds--; g_ip_bytes -= n;
    VkCommandBuffer c = cb(); if (!c) return 0;
    wb_t *w = wb_add(); if (!w) return 0;
    *w = (wb_t){0, (size_t)off, n, 1, n, n, (uint8_t *)(uintptr_t)dst, NULL, 1}; w->ipb = b; w->inpl = 1; C->nfwd++; C->ip_wr = 1;
    cb_barrier(); vkCmdFillBuffer(c, b, off, n, value); cb_barrier();
    if (!(++g_fbig[0] & 511)) LOG("[vk] large fills on the GPU in their placed pool (DM_VK_FILL_BIG_GPU): %llu; queued: not placed whole %llu, behind a pending write %llu", (unsigned long long)g_fbig[0], (unsigned long long)g_fbig[1], (unsigned long long)g_fbig[2]);
    return 1;
}
// A small write of the replay's (nvnCommandBufferUpdateUniformBuffer's inline bytes) over memory the GPU still writes, recorded on the GPU with vkCmdUpdateBuffer where
// gm_fill_gpu would put a fill (fill_target: in the current chunk's arena copy of the write, or in place in a placed pool), so the replay does not submit the chunk and wait for it
// before writing on the CPU. Kirby Air Riders on an AYN Thor: the replay thread spent about 45% of a race in such waits (12,298 updates and small copies waited for the current
// submission in 8 minutes), the GPU idling while it did, and a race frame took about 48 ms. DM_VK_UPDATE_GPU=1 (env.txt, or a game's android_defaults.txt; off by default)
// With DM_VK_RECORDER=1 its vkCmdUpdateBuffer goes through the recorder like the barriers around it, its bytes copied at the call (gfx_vk_rec.inc rec_vkCmdUpdateBuffer)
static int upd_gpu_on(void) { static int v = -1; if (v < 0) { const char *e = getenv("DM_VK_UPDATE_GPU"); v = e && *e == '1'; if (v) LOG("[vk] DM_VK_UPDATE_GPU=1: uniform buffer updates over memory the GPU still writes are made on the GPU"); } return v; }
static uint64_t g_upd_gpu, g_upd_arena, g_upd_cpu;
static int gm_update_gpu(uint64_t dst, const void *data, uint64_t n) {
    if (!upd_gpu_on() || !n || n > 65536 || ((dst | n) & 3) || vk_safe() || !cur()) return 0;
    VkBuffer b; VkDeviceSize off, rng;
    int k = fill_target((uintptr_t)dst, (uintptr_t)(dst + n), &b, &off);
    if (!k) { g_upd_cpu++; return 0; }
    if (k == 1) {
        if (off & 3) return 0;
        VkCommandBuffer c = cb(); if (!c) return 0;
        cb_barrier(); vkCmdUpdateBuffer(c, b, off, n, data); cb_barrier();
        g_upd_arena++; return 1; }
    if (!gm_on()) return 0;
    pthread_mutex_lock(&g_gm_mu); int placed = gm_seg_at((uintptr_t)dst) >= 0; pthread_mutex_unlock(&g_gm_mu);
    if (!placed) return 0;
    if (!gm_inplace_al(dst, n, 4, &b, &off, &rng)) return 0;
    VkCommandBuffer c = cb(); if (!c) return 0;
    wb_t *w = wb_add(); if (!w) return 0;
    *w = (wb_t){0, (size_t)off, n, 1, n, n, (uint8_t *)(uintptr_t)dst, NULL, 1}; w->ipb = b; w->inpl = 1; C->nfwd++; C->ip_wr = 1;
    cb_barrier(); vkCmdUpdateBuffer(c, b, off, n, data); cb_barrier();
    g_upd_gpu++;
    static int nl; if (!(++nl & 1023)) LOG("[vk] uniform buffer updates on the GPU: %llu in place, %llu in an arena copy, %llu on the CPU with nothing to follow (DM_VK_UPDATE_GPU)", (unsigned long long)g_upd_gpu, (unsigned long long)g_upd_arena, (unsigned long long)g_upd_cpu);
    return 1;
}
// A small buffer copy (nvnCommandBufferCopyBuffer under COP_MIN) whose source or destination the GPU still writes, recorded on the GPU with vkCmdCopyBuffer instead of made on
// the CPU, which first had to submit the chunk being recorded and wait for it (mem_view). The source is read where the pending write leaves it: in place in its placed pool
// (every pending write over it lands in place, fill_target 2; its pages then count as read by this chunk, so a later CPU write waits for it) or in the current chunk's arena copy
// of the write (fill_target 1); with nothing pending over it, in place. The destination is written as gm_fill_gpu writes: in place (an in-place write-back entry: CPU reads
// wait for the chunk, later dispatches read the pool) or into the arena copy that lands it. Kirby Air Riders on an AYN Thor: every one of 12,946 small copies in 9 minutes
// of races waited for the current submission (about one a race frame), the GPU idling meanwhile; a race frame took about 47 ms with the GPU busy about 33 ms of it.
// DM_VK_COPY_GPU=1 (env.txt, or a game's android_defaults.txt; off by default)
static int copy_gpu_on(void) { static int v = -1; if (v < 0) { const char *e = getenv("DM_VK_COPY_GPU"); v = e && *e == '1'; if (v) LOG("[vk] DM_VK_COPY_GPU=1: small copies over memory the GPU still writes are made on the GPU"); } return v; }
static int copy_fwd_on(void) { static int v = -1; if (v < 0) { const char *e = getenv("DM_VK_COPY_FWD"); v = !(e && *e == '0'); if (!v) LOG("[vk] DM_VK_COPY_FWD=0: a GPU copy's arena result is read by later shaders only once it landed"); } return v; }
static void pend_desc(const char *why, uintptr_t lo, uintptr_t hi);   // gfx_vk.c
static uint64_t g_cpg_n, g_cpg_no[6], g_cpg_calls, g_cpg_ar;   // g_cpg_ar: of those made, into the arena (the destination not placed)
static uint8_t *ar_alloc_at(VkDeviceSize n, VkBuffer *b, VkDeviceSize *off, int line);   // gfx_vk_draw.inc   // made on the GPU; not: source unplaced or behind a copy, destination behind a copy, destination unplaced, no command buffer, overlap
static int gm_copy_gpu(uint64_t src, uint64_t dst, uint64_t n, int sp, int dp) {
    if (!copy_gpu_on() || !n || vk_safe() || !cur() || !gm_on()) return 0;
    if (!(++g_cpg_calls & 1023)) LOG("[vk] small copies on the GPU (DM_VK_COPY_GPU): %llu of %llu made (%llu into the arena); on the CPU: source unplaced or behind a copy %llu, destination behind a copy %llu, unplaced %llu, no command buffer %llu, overlapping %llu",
        (unsigned long long)g_cpg_n, (unsigned long long)g_cpg_calls, (unsigned long long)g_cpg_ar, (unsigned long long)g_cpg_no[0], (unsigned long long)g_cpg_no[1], (unsigned long long)g_cpg_no[2], (unsigned long long)g_cpg_no[4], (unsigned long long)g_cpg_no[5]);
    if (src < dst + n && dst < src + n) { g_cpg_no[5]++; return 0; }
    VkBuffer sb, db; VkDeviceSize so, dof, rng;
    int ks = sp ? fill_target((uintptr_t)src, (uintptr_t)(src + n), &sb, &so) : 2;
    if (!ks) { g_cpg_no[0]++; pend_desc("its source's pending write can't be followed", (uintptr_t)src, (uintptr_t)(src + n)); return 0; }
    int kd = dp ? fill_target((uintptr_t)dst, (uintptr_t)(dst + n), &db, &dof) : 2;
    if (!kd) { g_cpg_no[1]++; pend_desc("its destination's pending write can't be followed", (uintptr_t)dst, (uintptr_t)(dst + n)); return 0; }
    int dar = 0;   // the destination in no placed pool and nothing pending over it: copied into the arena, landed in guest memory by a write-back when the chunk completes
    if (kd == 2) {
        pthread_mutex_lock(&g_gm_mu); int placed = gm_seg_at((uintptr_t)dst) >= 0; pthread_mutex_unlock(&g_gm_mu);
        if (!placed && !dp) dar = 1;
        else if (!placed || !gm_inplace_al(dst, n, 1, &db, &dof, &rng)) { g_cpg_no[2]++; pend_desc(placed ? "destination not bindable in place" : "destination in no placed pool", (uintptr_t)dst, (uintptr_t)(dst + n)); return 0; }
        else { g_ip_binds--; g_ip_bytes -= n; } }
    if (ks == 2) {
        pthread_mutex_lock(&g_gm_mu); int placed = gm_seg_at((uintptr_t)src) >= 0; pthread_mutex_unlock(&g_gm_mu);
        if (!placed || !gm_inplace_al(src, n, 1, &sb, &so, &rng)) { g_cpg_no[0]++; pend_desc(placed ? "source not bindable in place" : "source in no placed pool", (uintptr_t)src, (uintptr_t)(src + n)); return 0; } }   // (its pages marked read by this chunk)
    if (dar && !ar_alloc_at(n, &db, &dof, __LINE__)) { g_cpg_no[4]++; return 0; }   // (before cb: nothing after it closes the chunk)
    int blk = dar ? C->ar_last : 0;
    VkCommandBuffer c = cb(); if (!c) { g_cpg_no[4]++; return 0; }
    if (dar) { wb_t *w = wb_add(); if (!w) { g_cpg_no[4]++; return 0; }
        *w = (wb_t){-1 - blk, (size_t)dof, n, 1, n, n, (uint8_t *)(uintptr_t)dst, NULL}; g_cpg_ar++;
        if (copy_fwd_on()) { w->fwd = 1; C->nfwd++; } }   // behind a full barrier, as a dispatch's write: later shaders may read the arena copy on the GPU (fwd_find)
    else if (kd == 2) { wb_t *w = wb_add(); if (!w) { g_cpg_no[4]++; return 0; }
        *w = (wb_t){0, (size_t)dof, n, 1, n, n, (uint8_t *)(uintptr_t)dst, NULL, 1}; w->ipb = db; w->inpl = 1; C->nfwd++; C->ip_wr = 1; }
    VkBufferCopy r = {so, dof, n};
    cb_barrier(); vkCmdCopyBuffer(c, sb, db, 1, &r); cb_barrier();
    g_cpg_n++;
    return 1;
}
// The completion thread, for chunk c's write-back i written in place: its pages prepared, once per range in the chunk. Preparing costs a walk of every tracked range
// (nvn_dirty.c prep_write: thousands in Ocarina of Time, 98% of the completion thread on the Fold), and a buffer many draws write gets an entry for each
static _Atomic uint64_t g_ip_prep, g_ip_prep_dup;
static void gm_ip_done(const chunk *c, int i) {
    const wb_t *w = &c->wb[i];
    for (int k = 0; k < i; k++) if (c->wb[k].inpl && c->wb[k].dst == w->dst && c->wb[k].row_bytes >= w->row_bytes) { atomic_fetch_add(&g_ip_prep_dup, 1); return; }
    dm_guest_write_prepare(w->dst, w->row_bytes); atomic_fetch_add(&g_ip_prep, 1);
}
// DM_VK_RAW_GMEM_WSYNC=1 (env.txt; a diagnostic): a raw load may read any placed page, at the GPU's time, so the replay's write to a placed page waits for every chunk still to
// run that bound the raw pool table, not only for those that read its pages in place (the timing hazard the reference entry lists as open)
static int gm_wsync(void) { static int v = -1; if (v < 0) { const char *e = getenv("DM_VK_RAW_GMEM_WSYNC"); v = e && *e == '1'; if (v) LOG("[vk] DM_VK_RAW_GMEM_WSYNC=1: the replay's writes to placed pages wait for chunks that bound the raw pool table"); } return v; }
static uint64_t g_gm_wsyncs;   // writes that waited for a chunk that bound the table (g_gm_rd_seq: its last, gm_bind)
// ---- E1 probe, hypothesis 1a (Kirby Air Riders' City Trial GPU hangs, 2026-11-23): reads made through forwarding are not stamped ----
// A shader that reads a pending in-place write-back through forwarding (buf_fwd, stream_fwd: fwd_hit hands it w->ipb, the placed pool's own buffer) reads guest memory when the GPU
// runs, as one bound by gm_inplace_al does, but only gm_inplace_al stamps rd, so gm_ip_write does not make the replay's CPU write wait for that reader. The probe keeps a shadow
// stamp per page (frd, sized and freed as rd), set where such a binding is made and not written, and counts, without waiting for anything, the replay's CPU writes that land while
// a chunk that read their pages that way has still to run: gm_ip_write notes the write when frd is above both the stamp it waits for (need) and what has completed; mem_view_
// asks again once its own waits are made (gm_ip_wfwd_after: a wait for the writer's chunk covers a reader in that same chunk). Counted always (no switch: it changes nothing).
// The stamps are made once a chunk per range (memo, as gm_inplace_al's): draw_view looks a binding up and stage_set or bind_vbufs looks it up again to bind it, and many draws of a
// chunk bind one buffer (ctbc1: up to about 2,000 forwarded bindings and streams a second in City Trial), so a repeat takes no lock; g_ip_frd counts ranges stamped, once a chunk
// each, not bindings
static uint64_t g_ip_frd, g_ip_wfwd, g_ip_wfwd0, g_ip_wfwd_cov;   // ranges stamped; CPU writes over pages a forwarded reader had still to run on, after mem_view's waits / at gm_ip_write / covered by those waits
static struct { uint64_t fneed, lo, hi; int site; } g_ip_wf;   // gm_ip_write's note for gm_ip_wfwd_after (the replay thread: both run in one mem_view_); site: gfx_vk.c g_mv_now
static void gm_ip_fwd_read(uintptr_t lo, uintptr_t hi) {   // a binding forwarded from an in-place write-back and only read (gfx_vk_draw.inc buf_fwd, stream_fwd): its pages stamped with the reading chunk
    if (!C || hi <= lo) return;
    uint64_t sq = C->seq;
    static struct { uint64_t a, n, seq; } memo[512];   // the ranges this chunk has stamped already (the replay thread only)
    unsigned h = (unsigned)((lo >> 6) ^ (lo >> 17) ^ (hi - lo)) & 511;
    if (memo[h].a == lo && memo[h].n == hi - lo && memo[h].seq == sq) return;   // (a stamp made again changes nothing)
    memo[h].a = lo; memo[h].n = hi - lo; memo[h].seq = sq;
    pthread_mutex_lock(&g_gm_mu);
    int i = gm_seg_at(lo);
    if (i >= 0 && g_gm[i].frd) { const gm_seg *s = &g_gm[i]; uintptr_t y = hi < s->hi ? hi : s->hi; for (size_t p = (lo - s->lo) >> 12, e = (y - 1 - s->lo) >> 12; p <= e; p++) s->frd[p] = sq; }
    pthread_mutex_unlock(&g_gm_mu);
    g_ip_frd++;
}
static void gm_ip_wfwd_after(void) {   // mem_view_, after its waits: the write gm_ip_write noted still lands before its forwarded reader runs
    if (!g_ip_wf.fneed) return;
    uint64_t f = g_ip_wf.fneed; g_ip_wf.fneed = 0;
    pthread_mutex_lock(&g_cmu); uint64_t done = g_seq_done; pthread_mutex_unlock(&g_cmu);
    if (f <= done) { g_ip_wfwd_cov++; return; }
    uint64_t k = g_ip_wfwd++;
    if (k < 16) LOG("[RED] [vk] E1 probe 1a: the replay's CPU write at %#llx+%#llx (site %d: 1 copy, 2 fill, 3 uniform update, 0 other) lands while chunk %llu, which reads that memory in place through forwarding, has still to run (completed up to %llu, recording %llu; %llu such writes, %llu more covered by the write's own waits)",
                    (unsigned long long)g_ip_wf.lo, (unsigned long long)(g_ip_wf.hi - g_ip_wf.lo), g_ip_wf.site, (unsigned long long)f, (unsigned long long)done, (unsigned long long)(C ? C->seq : 0), (unsigned long long)(k + 1), (unsigned long long)g_ip_wfwd_cov);
    else if (!(k & (k + 1))) LOG("[vk] E1 probe 1a: %llu CPU writes landed before a forwarded in-place reader ran (%llu noted by gm_ip_write, %llu covered by the write's own waits, %llu forwarded read ranges stamped, once a chunk each)",
                                 (unsigned long long)(k + 1), (unsigned long long)g_ip_wfwd0, (unsigned long long)g_ip_wfwd_cov, (unsigned long long)g_ip_frd);
}
// DM_VK_FWD_READ_WAIT (on by default; =0 off): a chunk that reads the pages through forwarding (frd, above) is waited for too, as one bound by gm_inplace_al (rd) is. Kirby Air
// Riders' City Trial on an AYN Thor (2026-11-23, run ctq_2 with full compute barriers): the E1 probe caught 84 of the replay's CPU fills of one 74-147 KB range landing while the
// chunk two behind that read it this way had still to run, so that chunk read the cleared bytes. g_ip_fwait counts the writes that waited only for such a reader
static int fwd_wait_on(void) { static int v = -1; if (v < 0) { const char *e = getenv("DM_VK_FWD_READ_WAIT"); v = !(e && *e == '0'); if (!v) LOG("[vk] DM_VK_FWD_READ_WAIT=0: the replay's CPU writes do not wait for chunks that read their pages through forwarding"); } return v; }
static uint64_t g_ip_fwait;
// A chunk still to run reads [lo, hi) in place: a page's newest reader (rd, or frd with DM_VK_FWD_READ_WAIT) past the chunks done (DM_VK_FILL_RD_GPU's test; gm_ip_write's stamps)
static int gm_rd_pending(uintptr_t lo, uintptr_t hi) {
    if (!g_ip_any || hi <= lo) return 0;
    uint64_t need = 0;
    pthread_mutex_lock(&g_gm_mu);
    int a = 0, z = g_ngm; while (a < z) { int m = (a + z) / 2; if (g_gm[m].hi <= lo) a = m + 1; else z = m; }
    for (int i = a; i < g_ngm && g_gm[i].lo < hi; i++) {
        const gm_seg *s = &g_gm[i]; if (!s->rd) continue;
        uintptr_t x = lo > s->lo ? lo : s->lo, y = hi < s->hi ? hi : s->hi;
        for (size_t p = (x - s->lo) >> 12, e = (y - 1 - s->lo) >> 12; p <= e; p++) { if (s->rd[p] > need) need = s->rd[p]; if (s->frd && fwd_wait_on() && s->frd[p] > need) need = s->frd[p]; }
    }
    pthread_mutex_unlock(&g_gm_mu);
    if (!need) return 0;
    pthread_mutex_lock(&g_cmu); uint64_t done = g_seq_done; pthread_mutex_unlock(&g_cmu);
    return need > done;
}
// The replay is about to write guest memory [lo, hi) on the CPU (mem_view): a chunk still to run that reads those pages in place runs first
static void gm_ip_write(uintptr_t lo, uintptr_t hi) {
    int ws = gm_wsync() && g_gm_rd_seq;
    if ((!g_ip_any && !ws) || hi <= lo) return;
    uint64_t need = 0, fneed = 0;
    pthread_mutex_lock(&g_gm_mu);
    int a = 0, z = g_ngm; while (a < z) { int m = (a + z) / 2; if (g_gm[m].hi <= lo) a = m + 1; else z = m; }   // the first piece ending past lo
    if (ws && a < g_ngm && g_gm[a].lo < hi && g_gm_rd_seq > need) { need = g_gm_rd_seq; g_gm_wsyncs++; }
    for (int i = a; i < g_ngm && g_gm[i].lo < hi; i++) {
        const gm_seg *s = &g_gm[i]; if (!s->rd) continue;
        uintptr_t x = lo > s->lo ? lo : s->lo, y = hi < s->hi ? hi : s->hi;
        for (size_t p = (x - s->lo) >> 12, e = (y - 1 - s->lo) >> 12; p <= e; p++) { if (s->rd[p] > need) need = s->rd[p]; if (s->frd && s->frd[p] > fneed) fneed = s->frd[p]; }   // (frd: the E1 probe, above)
    }
    pthread_mutex_unlock(&g_gm_mu);
    uint64_t done = 0; if (need || fneed) { pthread_mutex_lock(&g_cmu); done = g_seq_done; pthread_mutex_unlock(&g_cmu); }   // (one read for the wait below and the E1 probe's note)
    if (fneed > need && fneed > done) {
        if (fwd_wait_on()) { need = fneed; g_ip_fwait++; }   // waited for below, as a reader bound in place is
        else { g_ip_wfwd0++; g_ip_wf.fneed = fneed; g_ip_wf.lo = lo; g_ip_wf.hi = hi; g_ip_wf.site = g_mv_now; }   // E1 probe 1a (the switch off): what follows waits for need at most,
    }                                                                                                                     // which a forwarded reader of these pages is past; counted, nothing waits for it
    if (!need) { g_ip_wnone++; return; }
    if (need <= done) { g_ip_wfree++; return; }
    if (C && need >= C->seq) { g_ip_wcur++; submit_wait(); }
    else { g_ip_wfly++; seq_wait(need); }
}
static void gm_ip_stat(void) {
    if (g_ip_frd) LOG("[vk] E1 probe 1a: %llu forwarded in-place read ranges stamped (once a chunk each, not bindings); the replay's CPU writes over their pages before the reader ran: %llu after the write's waits, %llu noted at gm_ip_write, %llu covered by the write's own waits (cumulative); %llu writes made to wait for such a reader (DM_VK_FWD_READ_WAIT)",
                      (unsigned long long)g_ip_frd, (unsigned long long)g_ip_wfwd, (unsigned long long)g_ip_wfwd0, (unsigned long long)g_ip_wfwd_cov, (unsigned long long)g_ip_fwait);
    if (!g_ip_binds && !g_ip_wbinds && !g_ip_span && !g_ip_unal && !g_gm_wsyncs && !g_fill_gpu && !g_fill_arena && !g_ub_inpl) return;
    LOG("[vk] storage buffers bound in their placed pools: %llu read-only bindings (%llu MB read in place), %llu written ones (%llu MB), not in place %llu crossing two pieces, %llu at an offset not a multiple of %llu; "
        "the replay's CPU writes over pages read in place: %llu waited for the chunk being recorded, %llu for one in flight, %llu after it had run, %llu over none; written ranges prepared %llu, "
        "again in their chunk (skipped) %llu; writes over placed pages after a table binding (DM_VK_RAW_GMEM_WSYNC) %llu; small fills made on the GPU after pending writes: in place %llu, in a write-back's arena copy %llu (DM_VK_FILL_GPU); uniform buffers bound in place %llu, copied as on a page the replay wrote lately %llu, as written by the game %llu times, still young %llu (%llu tracked) (DM_VK_UB_INPLACE); DM_VK_UB_INPLACE_CHECK: %llu compared at their chunk's end, %llu changed, %llu in no pool by then (cumulative; gfx_vk_gmem_inplace.inc)",
        (unsigned long long)g_ip_binds, (unsigned long long)(g_ip_bytes >> 20), (unsigned long long)g_ip_wbinds, (unsigned long long)(g_ip_wbytes >> 20), (unsigned long long)g_ip_span, (unsigned long long)g_ip_unal,
        (unsigned long long)g_vk.props.limits.minStorageBufferOffsetAlignment, (unsigned long long)g_ip_wcur, (unsigned long long)g_ip_wfly, (unsigned long long)g_ip_wfree, (unsigned long long)g_ip_wnone,
        (unsigned long long)atomic_load(&g_ip_prep), (unsigned long long)atomic_load(&g_ip_prep_dup), (unsigned long long)g_gm_wsyncs, (unsigned long long)g_fill_gpu, (unsigned long long)g_fill_arena, (unsigned long long)g_ub_inpl, (unsigned long long)g_ub_inpl_mvw, (unsigned long long)g_ubs_st[1], (unsigned long long)g_ubs_st[2], (unsigned long long)g_ubs_st[0],
        (unsigned long long)atomic_load(&g_ubk_n), (unsigned long long)atomic_load(&g_ubk_diff), (unsigned long long)atomic_load(&g_ubk_gone));
}
