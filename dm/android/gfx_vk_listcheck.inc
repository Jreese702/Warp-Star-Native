// ---- The E1 list checker (DM_VK_LIST_CHECK=1, a diagnostic; off by default, and nothing is read or kept when off) ----
// Kirby Air Riders' City Trial on an AYN Thor (2026-11-23): about one GPU hang every 5 minutes, the driver's hang recovery cutting the submission after 2 s, and a match that froze
// after it (a job thread spinning forever at main+0x58c3480). Every hung chunk ends in the family of compute shaders that build and walk lists of 320-byte blocks, the family that
// binds storage through c0 words 196, 220, 228 and 232 (the DM_VK_CS_ORDER family, gfx_vk_draw.inc cs_ord_match; vshader lcfam). After a hang the lists are cyclic (draws of
// 4095 instances, the walks' cap). Whether they are torn before the first hang (something in the replay changes the family's inputs between record time and GPU time) or only by
// the recovery is what this checker says: once a chunk that held a family dispatch has completed with no other chunk in flight (the GPU idle), and right after any submission
// the hang recovery cut short, it reads the lists from guest memory and checks them.
// The layout, from the breadcrumbs of a hung dispatch (DM_VK_BC, ctbc1) and the SPIR-V of 1927ff971edb3600 (binding 4 = c0+0x390, 5 = c0+0x3a0, 7 = c0+0x360, 8 = c0+0x350):
//   - c0+0x390, the list heads: 1536 cells of 8 words. Word 0 the first block, word 1 the last (the kernel appends to the block word 1 names and makes a new block's back link
//     word 1), -1 for none. Word 2 is copied into a new block's word 3; what it means is not known (3 with both links -1 in ctbc1), so it is not checked
//   - c0+0x3a0, the blocks: 4096 of 80 words. Word 0 the list (cell) it belongs to (a new block gets the cell index the kernel looked its head up with), word 1 its fill (entries
//     used of 64: the kernel takes a new block when it reads 64, and sets 64 for an empty list), word 4 the next block, word 5 the one before (a new block: next -1, back link
//     the old last block, whose next becomes the new one), words 16-79 the 64 entries
//   - c0+0x360, the counters: word 0 the cells (0x600), word 1 the blocks (0x1000), word 2 the entries (0x10000), words 6 / 7 blocks allocated / freed, 8 / 9 entries allocated /
//     freed (atomic adds: an allocation that would pass the capacity is taken back)
//   - c0+0x350, read by the kernel: 278,528 bytes = 65,536 + 4,096 words, the free entry and block indices it allocates from, by every sign; not checked (the ring positions
//     they are read at come from c0 constants this checker does not decode), only kept in the fill ring's ranges
// What it checks, per list: both links -1 or neither; every link below 4096 or -1; each block's back link the block before it (the first's -1); the last block reached the head's
// word 1; no block twice in the list (a cycle) or in two lists; fill at most 64; the block's owner word its list. The counters: words 1 and 2 0x1000 and 0x10000, blocks and
// entries allocated minus freed between 0 and the capacity. Walks are bounded (4096 steps a list at most; a cycle is a failure, never a hang). The blocks walked against blocks
// allocated minus freed is only counted (a block allocated and not yet linked may be a state between two dispatches).
// When: the words it needs are copied on the completion thread once the chunk's write-backs have landed and before its NVN fence is published, so the game has not seen the
// chunk complete (with DM_VK_DONE_EARLY=1 chunk_done has published it already). The copy is walked and its lines logged once the chunk's completion is out (its fence, the fifo,
// g_seq_done: lc_finish), so a check holds back the game's SyncWait and the replay's seq_wait on that chunk by the copy alone (about 5,000 cache lines: 16 counter words, 48 KB of
// heads, 24 bytes of each of the 4096 blocks). The walk (1536 lists, 4096 blocks at most, from the copy) can still hold back the next chunk's completion when that one has
// finished meanwhile (a later chunk in flight, DM_VK_LIST_CHECK=2). The count line gives the copies' and the walks' time in all and at most, to see whether the switch moves the
// timing it looks at.
// Raced: a check is counted as raced (not torn) when a submission came while it copied, or a replay write over the family's ranges was noted while it copied or was still landing
// as the copy began. A CPU write is noted before its bytes go in and counted again once they are in (lc_write, lc_write_end), so one under way across the start of the copy, or
// begun during it, is seen; a GPU one recorded meanwhile reaches the GPU only with a submission.
// Every address is checked before it is read: inside the guest block (dm_guest_as_contains), no page the game gave back (dm_guest_given_back), in a memory pool (mtl_addr); a range
// that fails is skipped and counted. The replay's last 32 writes over the family's ranges (fills, copies and uniform updates on the CPU, recorded on the GPU, or queued for the
// completion thread: mtl_sub_fill, mtl_sub_copy, OP_UPDATE_UB) are kept in a ring and printed with the first failure. The first failure is logged in full, later ones counted (a
// line every 30 s at most), and each check after a cut (the first 16) gets a line of its own.
// The replay usually runs chunks ahead, so the GPU may seldom be idle when a family chunk completes (the count line says how many were not checked for that). DM_VK_LIST_CHECK=2
// also checks when no chunk still in flight holds a family dispatch or a GPU write of the replay's own over the family's ranges (a fill, copy or uniform update recorded on the
// GPU: lc_write's g, G, k and U, marked on their chunk, lcw), counted apart ("family idle"). Queued fills and copies (q, Q) are made by the completion thread in their own chunk's
// chunk_done, after this check, so they cannot race it. Other GPU writers are not seen there (a shader outside the family storing into the ranges, a copy from a texture), so a
// torn list found only in that mode is weaker evidence than one found with the GPU idle.
// DM_VK_LIST_CHECK_GAP_MS=<n> (env.txt, with DM_VK_LIST_CHECK; 50 when not set, 0 makes every check): a check other than after a cut is made at most once every n ms, the ones
// skipped counted, so the copies do not hold back every family chunk's fence (50 to 100 ms keeps a torn list that stays torn in view; 0 when the count line's times show they don't)
static int g_lc_mode;   // 1: the GPU idle only; 2: also the family idle (lc_on)
static uint64_t g_lc_gap_ns;   // DM_VK_LIST_CHECK_GAP_MS in ns (lc_on; 50 ms when not set); 0: no gap
static int lc_on(void) { static int v = -1; if (v < 0) { const char *e = getenv("DM_VK_LIST_CHECK"); g_lc_mode = e && (*e == '1' || *e == '2') ? *e - '0' : 0; v = g_lc_mode != 0;
    if (v) { const char *gp = getenv("DM_VK_LIST_CHECK_GAP_MS"); int ms = gp && *gp ? atoi(gp) : 50; g_lc_gap_ns = ms > 0 ? (uint64_t)ms * 1000000ull : 0; char gs[160];
        if (ms > 0) snprintf(gs, sizeof gs, "at most one check every %d ms but after a cut (DM_VK_LIST_CHECK_GAP_MS%s)", ms, gp && *gp ? "" : " not set: the default; 0 makes every check");
        else snprintf(gs, sizeof gs, "every one made (DM_VK_LIST_CHECK_GAP_MS=%d set)", ms);
        LOG("[vk] DM_VK_LIST_CHECK=%d: the list kernel family's lists are checked after a chunk that held one of its dispatches, when %s, and after a cut submission; %s", g_lc_mode,
            g_lc_mode == 2 ? "the GPU is idle or no chunk in flight holds a family dispatch or a GPU write of the replay's over its ranges" : "the GPU is idle", gs); } } return v; }
enum { LC_HEADS = 1536, LC_BLOCKS = 4096, LC_BLK_BYTES = 320, LC_FILL_MAX = 64, LC_RING = 32, LC_NIL = -1 };
enum { LC_FREE, LC_CNT, LC_HEAD, LC_NODE };   // the family's four ranges: c0+0x350, 0x360, 0x390, 0x3a0 (compute's storage buffer table at 0x310: D.ssbo[5][4, 5, 8, 9])
static const char *const LC_RN[4] = {"free indices c0+0x350", "counters c0+0x360", "heads c0+0x390", "blocks c0+0x3a0"};
enum { LK_HEAD, LK_RANGE, LK_PREV, LK_TAIL, LK_CYCLE, LK_TWO, LK_FILL, LK_OWNER, LK_CAP, LK_BLK, LK_ENT, LK_N };
static const char *const LC_KS[LK_N] = {"head", "range", "prev", "tail", "cycle", "two", "fill", "owner", "cap", "blocks", "entries"};
static const char *const LC_KN[LK_N] = {"a head with one link -1 and the other not", "a link past the 4096 blocks", "a block whose back link (word 5) is not the block before it",
    "a list whose last block is not its head's word 1", "a block met twice in one list (a cycle)", "a block in two lists", "a block filled past 64 (word 1)",
    "a block whose owner (word 0) is not its list", "counter capacities (words 1, 2) not 0x1000 and 0x10000", "blocks allocated minus freed (counter words 6 - 7) outside 0 to the capacity",
    "entries allocated minus freed (counter words 8 - 9) outside 0 to the capacity"};
static pthread_mutex_t g_lc_mu = PTHREAD_MUTEX_INITIALIZER;   // the ranges, the ring and the CPU write counts below: written by the replay thread, read by the completion thread
static uint64_t g_lc_a[4], g_lc_n[4], g_lc_sets, g_lc_disp;   // the last family dispatch's ranges; times they changed; family dispatches recorded
static struct { uint64_t seq, dst, n, t; uint32_t value; char kind; int r; } g_lc_ring[LC_RING]; static uint64_t g_lc_nring;   // the replay's writes over the ranges (g_lc_nring: all, the ring the last 32)
static uint64_t g_lc_wbeg, g_lc_wend;   // the replay's CPU writes over the ranges begun and ended: begun and not ended, one is landing its bytes
// what the checks found (the completion thread)
static uint64_t g_lc_checks, g_lc_idle, g_lc_famidle, g_lc_cuts, g_lc_torn, g_lc_raced, g_lc_raced_torn, g_lc_busy, g_lc_noaddr, g_lc_live_diff, g_lc_skip[4], g_lc_kind[LK_N], g_lc_last_log;
static uint64_t g_lc_gapped, g_lc_t_last, g_lc_calls, g_lc_hold_ns, g_lc_hold_max, g_lc_walk_ns, g_lc_walk_max;   // skipped by the gap; the last copy's time; lc_take's calls and time (in all, at most); the walks'
static int g_lc_full, g_lc_clean_logged, g_lc_cut_lines;
// A family dispatch of shader key recorded in chunk c (vk_dispatch, the replay thread): a[k], n[k] its four ranges
static void lc_dispatch(chunk *c, const char *key, const uint64_t a[4], const uint64_t n[4]) {
    c->lc++; memcpy(c->lc_a, a, sizeof c->lc_a); memcpy(c->lc_n, n, sizeof c->lc_n);
    pthread_mutex_lock(&g_lc_mu);
    if (memcmp(g_lc_a, a, sizeof g_lc_a) || memcmp(g_lc_n, n, sizeof g_lc_n)) {
        if (!g_lc_a[LC_HEAD] || g_lc_sets++ < 4) LOG("[vk] list check: the family's %s (%s, chunk %llu): heads %#llx+%#llx, blocks %#llx+%#llx, counters %#llx+%#llx, free indices %#llx+%#llx", g_lc_a[LC_HEAD] ? "ranges changed" : "first dispatch",
            key, (unsigned long long)c->seq, (unsigned long long)a[LC_HEAD], (unsigned long long)n[LC_HEAD], (unsigned long long)a[LC_NODE], (unsigned long long)n[LC_NODE], (unsigned long long)a[LC_CNT], (unsigned long long)n[LC_CNT], (unsigned long long)a[LC_FREE], (unsigned long long)n[LC_FREE]);
        memcpy(g_lc_a, a, sizeof g_lc_a); memcpy(g_lc_n, n, sizeof g_lc_n); }
    g_lc_disp++;
    pthread_mutex_unlock(&g_lc_mu);
}
// A write of the replay's over [dst, dst + n) (the replay thread), by kind. On the CPU: 'f' a fill, 'c' a small copy, 'u' a uniform buffer update; their bytes go in after this
// call, so 1 is returned when the write is over the ranges, and the caller calls lc_write_end once they are in. Recorded on the GPU, in the chunk being recorded: 'g' a small fill
// (gm_fill_gpu), 'G' a large one (gm_fill_big), 'k' a small copy (gm_update_gpu or gm_copy_gpu), 'U' a uniform buffer update (gm_update_gpu); the chunk is marked (lcw) for
// DM_VK_LIST_CHECK=2. Queued for the completion thread (cop_add, made in the chunk's chunk_done): 'q' a large fill, 'Q' a large copy
static int lc_write(char kind, uint64_t dst, uint64_t n, uint32_t value) {
    if (!lc_on() || !n) return 0;
    const int cpu = kind == 'f' || kind == 'c' || kind == 'u', gpu = kind == 'g' || kind == 'G' || kind == 'k' || kind == 'U'; int hit = 0;
    pthread_mutex_lock(&g_lc_mu);
    for (int r = 0; r < 4 && !hit; r++) if (g_lc_a[r] && dst < g_lc_a[r] + g_lc_n[r] && g_lc_a[r] < dst + n) {
        int i = (int)(g_lc_nring++ % LC_RING); g_lc_ring[i].seq = C ? C->seq : 0; g_lc_ring[i].dst = dst; g_lc_ring[i].n = n; g_lc_ring[i].t = clock_gettime_nsec_np(CLOCK_MONOTONIC);
        g_lc_ring[i].value = value; g_lc_ring[i].kind = kind; g_lc_ring[i].r = r; hit = 1; if (cpu) g_lc_wbeg++; }
    pthread_mutex_unlock(&g_lc_mu);
    if (hit && gpu && C) C->lcw = 1;
    return hit && cpu;
}
static void lc_write_end(void) { pthread_mutex_lock(&g_lc_mu); g_lc_wend++; pthread_mutex_unlock(&g_lc_mu); }   // a CPU write lc_write answered 1 for has its bytes in
static void lc_ring_print(uint64_t now) {   // the ring, oldest first (g_lc_mu taken here)
    pthread_mutex_lock(&g_lc_mu);
    uint64_t n = g_lc_nring, k = n < LC_RING ? n : LC_RING;
    LOG("[vk] list check: the replay's last %llu writes over the family's ranges (of %llu), oldest first (on the CPU: f fill, c copy, u uniform update; on the GPU: g small fill, G large fill, k copy, U uniform update; queued: q fill, Q copy):", (unsigned long long)k, (unsigned long long)n);
    for (uint64_t j = n - k; j < n; j++) { const int i = (int)(j % LC_RING);
        LOG("[vk]   %c %s %#llx+%#llx value %#x, recorded with chunk %llu open, %.1f ms before the check", g_lc_ring[i].kind, LC_RN[g_lc_ring[i].r], (unsigned long long)g_lc_ring[i].dst,
            (unsigned long long)g_lc_ring[i].n, g_lc_ring[i].value, (unsigned long long)g_lc_ring[i].seq, now > g_lc_ring[i].t ? (now - g_lc_ring[i].t) / 1e6 : 0.0); }
    pthread_mutex_unlock(&g_lc_mu);
}
static int lc_readable(int r, uint64_t a, uint64_t n) {   // 1: [a, a + n) may be read (counted when not)
    int dm_guest_given_back(uint64_t a, uint64_t n); int dm_guest_as_contains(uintptr_t a);   // hle_svc.c
    int why = !a ? 0 : !dm_guest_as_contains((uintptr_t)a) || !dm_guest_as_contains((uintptr_t)(a + n - 1)) ? 1 : dm_guest_given_back(a, n) ? 2 : !mtl_addr(a, n, NULL, NULL) ? 3 : -1;
    if (why < 0) return 1;
    static const char *const wn[4] = {"no address", "outside the guest block", "on pages the game gave back", "in no memory pool"};
    uint64_t k = g_lc_skip[why]++;
    if (k < 4) LOG("[vk] list check: the %s range %#llx+%#llx is %s: not read (%llu so far)", LC_RN[r], (unsigned long long)a, (unsigned long long)n, wn[why], (unsigned long long)(k + 1));
    return 0;
}
// the copy a check reads (the completion thread only)
static uint32_t g_lc_h[LC_HEADS * 8], g_lc_b[LC_BLOCKS][6], g_lc_k[16], g_lc_gen_of[LC_BLOCKS], g_lc_gen; static uint16_t g_lc_list_of[LC_BLOCKS];
// what lc_take kept of the check it copied, for lc_finish: the chunk itself may be recorded again once its completion is out
static struct { int on, cut, idle, famidle, raced; uint64_t seq, nlc, a[4], n[4]; } g_lc_p;
typedef struct { int kind, list; uint32_t blk, got, want; } lc_fail;
typedef struct { unsigned kinds; int nf; lc_fail f; uint32_t live; uint64_t fills; } lc_res;
static void lc_fail_note(lc_res *r, int kind, int list, uint32_t blk, uint32_t got, uint32_t want) {
    if (!(r->kinds >> kind & 1)) g_lc_kind[kind]++;
    r->kinds |= 1u << kind; if (!r->nf++) r->f = (lc_fail){kind, list, blk, got, want};
}
static void lc_walk(lc_res *r, int h) {   // list h of the copy: at most LC_BLOCKS steps
    const uint32_t first = g_lc_h[8 * h], tail = g_lc_h[8 * h + 1], nil = (uint32_t)LC_NIL;
    if (first == nil && tail == nil) return;
    if ((first == nil) != (tail == nil)) { lc_fail_note(r, LK_HEAD, h, nil, first, tail); if (first == nil) return; }
    uint32_t prev = nil, cur = first; int steps = 0;
    while (cur != nil) {
        if (cur >= LC_BLOCKS) { lc_fail_note(r, LK_RANGE, h, prev, cur, nil); return; }
        if (g_lc_gen_of[cur] == g_lc_gen) { lc_fail_note(r, g_lc_list_of[cur] == h ? LK_CYCLE : LK_TWO, h, cur, g_lc_list_of[cur], (uint32_t)h); return; }
        g_lc_gen_of[cur] = g_lc_gen; g_lc_list_of[cur] = (uint16_t)h;
        const uint32_t *b = g_lc_b[cur];
        if (b[5] != prev) lc_fail_note(r, LK_PREV, h, cur, b[5], prev);
        if (b[1] > LC_FILL_MAX) lc_fail_note(r, LK_FILL, h, cur, b[1], LC_FILL_MAX);
        if (b[0] != (uint32_t)h) lc_fail_note(r, LK_OWNER, h, cur, b[0], (uint32_t)h);
        r->live++; r->fills += b[1] <= LC_FILL_MAX ? b[1] : 0;
        prev = cur; cur = b[4];
        if (++steps >= LC_BLOCKS && cur != nil) { lc_fail_note(r, LK_CYCLE, h, cur, (uint32_t)steps, LC_BLOCKS); return; }   // (the seen stamps end a cycle first; the bound stays)
    }
    if (prev != tail) lc_fail_note(r, LK_TAIL, h, prev, prev, tail);
}
static void lc_list_print(int h) {   // list h of the copy, its first 24 blocks
    char s[900]; int q = snprintf(s, sizeof s, "[vk] list check: list %d: head [", h);
    for (int i = 0; i < 8; i++) q += snprintf(s + q, sizeof s - q, "%s%x", i ? " " : "", g_lc_h[8 * h + i]);
    q += snprintf(s + q, sizeof s - q, "]; its blocks (owner fill next back):");
    uint32_t cur = g_lc_h[8 * h]; for (int k = 0; k < 24 && cur < LC_BLOCKS && q < (int)sizeof s - 60; k++) { const uint32_t *b = g_lc_b[cur];
        q += snprintf(s + q, sizeof s - q, " %u(%x %u %x %x)", cur, b[0], b[1], b[4], b[5]); cur = b[4]; }
    if (cur != (uint32_t)LC_NIL && q < (int)sizeof s - 20) snprintf(s + q, sizeof s - q, " ... %x", cur);
    LOG("%s", s);
}
static void lc_counts(char *s, size_t n) { int q = 0; s[0] = 0; for (int k = 0; k < LK_N && q < (int)n - 24; k++) if (g_lc_kind[k]) q += snprintf(s + q, n - q, "%s%s %llu", q ? ", " : "", LC_KS[k], (unsigned long long)g_lc_kind[k]); if (!q) snprintf(s, n, "none"); }
static void lc_periodic(uint64_t now) {   // the count line, every 30 s at most
    if (now - g_lc_last_log <= 30000000000ull) return;
    g_lc_last_log = now; char cs[300]; lc_counts(cs, sizeof cs);
    pthread_mutex_lock(&g_lc_mu); uint64_t nd = g_lc_disp, nw = g_lc_nring, ns = g_lc_sets; pthread_mutex_unlock(&g_lc_mu);
    LOG("[vk] list check: %llu checks (%llu with the GPU idle, %llu with only the family idle, %llu after a cut), %llu torn (%s), %llu raced (%llu of them with a failure, not counted), %llu not made with a family chunk in flight, %llu skipped by DM_VK_LIST_CHECK_GAP_MS, %llu with no ranges known, "
        "ranges not read: %llu too small or no address, %llu outside the guest block, %llu given back, %llu in no pool; blocks in lists unlike allocated minus freed in %llu whole checks; %llu family dispatches, %llu writes over their ranges, the ranges changed %llu times; "
        "time: %.2f ms in %llu calls before a chunk's completion (copies; at most %.3f ms), %.2f ms walking after it (at most %.3f ms)",
        (unsigned long long)g_lc_checks, (unsigned long long)g_lc_idle, (unsigned long long)g_lc_famidle, (unsigned long long)g_lc_cuts, (unsigned long long)g_lc_torn, cs, (unsigned long long)g_lc_raced, (unsigned long long)g_lc_raced_torn,
        (unsigned long long)g_lc_busy, (unsigned long long)g_lc_gapped, (unsigned long long)g_lc_noaddr, (unsigned long long)g_lc_skip[0], (unsigned long long)g_lc_skip[1], (unsigned long long)g_lc_skip[2], (unsigned long long)g_lc_skip[3],
        (unsigned long long)g_lc_live_diff, (unsigned long long)nd, (unsigned long long)nw, (unsigned long long)ns,
        g_lc_hold_ns / 1e6, (unsigned long long)g_lc_calls, g_lc_hold_max / 1e6, g_lc_walk_ns / 1e6, g_lc_walk_max / 1e6);
}
static int lc_family_flying(const chunk *c) {   // DM_VK_LIST_CHECK=2: a chunk in flight after c holds a family dispatch or a GPU write of the replay's over the family's ranges (lcw)
    int fly = 0; pthread_mutex_lock(&g_cmu); for (int f = 0; f < g_fifo_n && !fly; f++) fly = g_fifo[f] != c && (g_fifo[f]->lc || g_fifo[f]->lcw); pthread_mutex_unlock(&g_cmu);
    return fly;
}
// Chunk c has completed and its write-backs have landed (chunk_thread, before its NVN fence is published): the words of its family dispatches' lists copied, when no other chunk
// is in flight; cut: the hang recovery cut c short (copied whatever else is in flight, with the ranges of the last family dispatch recorded when c held none). t0: now
static void lc_take_(chunk *c, int cut, uint64_t t0) {
    uint64_t a[4], n[4];
    if (c->lc) { memcpy(a, c->lc_a, sizeof a); memcpy(n, c->lc_n, sizeof n); }
    else { pthread_mutex_lock(&g_lc_mu); memcpy(a, g_lc_a, sizeof a); memcpy(n, g_lc_n, sizeof n); pthread_mutex_unlock(&g_lc_mu); }
    pthread_mutex_lock(&g_cmu); int f0 = g_fifo_n; pthread_mutex_unlock(&g_cmu);
    int famidle = 0;   // other chunks in flight, none of them writing the lists (DM_VK_LIST_CHECK=2)
    if (!cut && f0 != 1) { if (g_lc_mode != 2 || lc_family_flying(c)) { g_lc_busy++; return; } famidle = 1; }   // the GPU may be writing the lists
    if (!cut && g_lc_gap_ns && g_lc_t_last && t0 - g_lc_t_last < g_lc_gap_ns) { g_lc_gapped++; return; }   // DM_VK_LIST_CHECK_GAP_MS
    if (!a[LC_HEAD] || !a[LC_NODE] || !a[LC_CNT]) { g_lc_noaddr++; return; }
    if (n[LC_HEAD] < (uint64_t)LC_HEADS * 32 || n[LC_NODE] < (uint64_t)LC_BLOCKS * LC_BLK_BYTES || n[LC_CNT] < 64) {
        uint64_t k = g_lc_skip[0]++;
        if (k < 4) LOG("[vk] list check: the family's ranges are smaller than the layout it checks (heads %llu bytes, blocks %llu, counters %llu): not read (%llu so far)", (unsigned long long)n[LC_HEAD], (unsigned long long)n[LC_NODE], (unsigned long long)n[LC_CNT], (unsigned long long)(k + 1));
        return; }
    if (!lc_readable(LC_CNT, a[LC_CNT], 64) || !lc_readable(LC_HEAD, a[LC_HEAD], (uint64_t)LC_HEADS * 32) || !lc_readable(LC_NODE, a[LC_NODE], (uint64_t)LC_BLOCKS * LC_BLK_BYTES)) return;
    pthread_mutex_lock(&g_lc_mu); uint64_t w0 = g_lc_nring, b0 = g_lc_wbeg, e0 = g_lc_wend; pthread_mutex_unlock(&g_lc_mu);
    memcpy(g_lc_k, (const void *)(uintptr_t)a[LC_CNT], sizeof g_lc_k); memcpy(g_lc_h, (const void *)(uintptr_t)a[LC_HEAD], sizeof g_lc_h);
    for (int i = 0; i < LC_BLOCKS; i++) memcpy(g_lc_b[i], (const uint8_t *)(uintptr_t)a[LC_NODE] + (size_t)i * LC_BLK_BYTES, sizeof g_lc_b[i]);
    pthread_mutex_lock(&g_cmu); int f1 = g_fifo_n; pthread_mutex_unlock(&g_cmu);
    pthread_mutex_lock(&g_lc_mu); uint64_t w1 = g_lc_nring; pthread_mutex_unlock(&g_lc_mu);
    g_lc_t_last = t0;
    // raced: a submission came while the copy was made (the GPU may have run it meanwhile), a replay write over the ranges was noted meanwhile (a CPU write is noted before its
    // bytes go in), or a CPU write noted before the copy had not put its bytes in yet as it began (begun, not ended)
    g_lc_p.on = 1; g_lc_p.cut = cut; g_lc_p.idle = f0 == 1; g_lc_p.famidle = famidle; g_lc_p.raced = f1 != f0 || w1 != w0 || b0 != e0;
    g_lc_p.seq = c->seq; g_lc_p.nlc = c->lc; memcpy(g_lc_p.a, a, sizeof a); memcpy(g_lc_p.n, n, sizeof n);
}
// The copy lc_take made, walked and its lines logged (chunk_thread, once the chunk's completion is out)
static void lc_check_copy(void) {
    const uint64_t *a = g_lc_p.a, *n = g_lc_p.n; const unsigned long long seq = (unsigned long long)g_lc_p.seq; const int cut = g_lc_p.cut, raced = g_lc_p.raced;
    g_lc_checks++; if (g_lc_p.idle) g_lc_idle++; if (g_lc_p.famidle) g_lc_famidle++; if (cut) g_lc_cuts++;
    lc_res r = {0}; if (!++g_lc_gen) { memset(g_lc_gen_of, 0, sizeof g_lc_gen_of); g_lc_gen = 1; }
    uint64_t saved[LK_N]; memcpy(saved, g_lc_kind, sizeof saved);   // (kinds counted only for a check that is not raced)
    for (int h = 0; h < LC_HEADS; h++) lc_walk(&r, h);
    const int32_t blk = (int32_t)(g_lc_k[6] - g_lc_k[7]), ent = (int32_t)(g_lc_k[8] - g_lc_k[9]);
    if (g_lc_k[1] != LC_BLOCKS || g_lc_k[2] != 0x10000) lc_fail_note(&r, LK_CAP, -1, (uint32_t)LC_NIL, g_lc_k[1], g_lc_k[2]);
    if (blk < 0 || (uint32_t)blk > g_lc_k[1]) lc_fail_note(&r, LK_BLK, -1, (uint32_t)LC_NIL, (uint32_t)blk, g_lc_k[1]);
    if (ent < 0 || (uint32_t)ent > g_lc_k[2]) lc_fail_note(&r, LK_ENT, -1, (uint32_t)LC_NIL, (uint32_t)ent, g_lc_k[2]);
    if (!r.kinds && r.live != (uint32_t)blk) g_lc_live_diff++;
    uint64_t now = clock_gettime_nsec_np(CLOCK_MONOTONIC);
    const char *gpu = g_lc_p.idle ? "the GPU idle" : g_lc_p.famidle ? "only the family idle: later chunks in flight hold none of its dispatches" : "later chunks in flight";
    if (r.kinds && raced) {   // not counted as torn: the copy may have caught a write half done
        memcpy(g_lc_kind, saved, sizeof saved);
        uint64_t k = g_lc_raced_torn++;
        if (k < 4) LOG("[vk] list check: submission %llu (%s): %s in list %d at block %u, but a submission or a replay write came while the lists were read (not counted as torn; %llu so far)",
                       seq, gpu, LC_KN[r.f.kind], r.f.list, r.f.blk, (unsigned long long)(k + 1));
    } else if (r.kinds) {
        g_lc_torn++;
        if (!g_lc_full++) {   // the first failure in full
            char cs[300]; lc_counts(cs, sizeof cs);
            LOG("[RED] [vk] list check (DM_VK_LIST_CHECK): the family's lists are torn after submission %llu (%s%s, %llu family dispatches in it): %s in list %d at block %u (read %#x, expected %#x); %d failures in this check, kinds so far: %s",
                seq, gpu, cut ? ", the hang recovery cut it short" : "", (unsigned long long)g_lc_p.nlc, LC_KN[r.f.kind], r.f.list, r.f.blk, r.f.got, r.f.want, r.nf, cs);
            char ks[200]; int q = 0; for (int i = 0; i < 16; i++) q += snprintf(ks + q, sizeof ks - q, "%s%x", i ? " " : "", g_lc_k[i]);
            LOG("[vk] list check: heads %#llx (%llu bytes), blocks %#llx (%llu bytes), counters %#llx [%s], free indices %#llx (%llu bytes); %u blocks in lists, blocks allocated minus freed %d, entries %d, the lists' fill %llu; checks before it %llu",
                (unsigned long long)a[LC_HEAD], (unsigned long long)n[LC_HEAD], (unsigned long long)a[LC_NODE], (unsigned long long)n[LC_NODE], (unsigned long long)a[LC_CNT], ks, (unsigned long long)a[LC_FREE], (unsigned long long)n[LC_FREE],
                r.live, blk, ent, (unsigned long long)r.fills, (unsigned long long)(g_lc_checks - 1));
            if (r.f.list >= 0) lc_list_print(r.f.list);
            if (r.f.kind == LK_TWO && r.f.got < LC_HEADS && (int)r.f.got != r.f.list) lc_list_print((int)r.f.got);
            lc_ring_print(now); g_lc_last_log = now; }
    } else if (!g_lc_clean_logged) { g_lc_clean_logged = 1;
        LOG("[vk] list check: the first check found the lists whole (submission %llu, %s%s): %u blocks in lists (allocated minus freed %d), entries allocated minus freed %d, heads %#llx, blocks %#llx, counters %#llx",
            seq, gpu, raced ? ", raced" : "", r.live, blk, ent, (unsigned long long)a[LC_HEAD], (unsigned long long)a[LC_NODE], (unsigned long long)a[LC_CNT]); }
    if (raced) g_lc_raced++;
    if (cut && g_lc_cut_lines < 16) { g_lc_cut_lines++;
        if (r.kinds) LOG("[vk] list check after the cut submission %llu (%s%s): torn, %s in list %d at block %u (read %#x, expected %#x), %d failures; %llu torn checks so far",
                         seq, gpu, raced ? ", raced" : "", LC_KN[r.f.kind], r.f.list, r.f.blk, r.f.got, r.f.want, r.nf, (unsigned long long)g_lc_torn);
        else LOG("[vk] list check after the cut submission %llu (%s%s): whole, %u blocks in lists (allocated minus freed %d); %llu torn checks so far", seq, gpu, raced ? ", raced" : "", r.live, blk, (unsigned long long)g_lc_torn); }
}
// chunk_thread: lc_take before chunk c's NVN fence is published (the copy, timed: what the check holds the completion back by), lc_finish once its completion is out (the walk,
// its lines and the count line, timed apart)
static void lc_take(chunk *c, int cut) {
    uint64_t t0 = clock_gettime_nsec_np(CLOCK_MONOTONIC); g_lc_p.on = 0; lc_take_(c, cut, t0);
    uint64_t d = clock_gettime_nsec_np(CLOCK_MONOTONIC) - t0; g_lc_calls++; g_lc_hold_ns += d; if (d > g_lc_hold_max) g_lc_hold_max = d;
}
static void lc_finish(void) {
    uint64_t now = clock_gettime_nsec_np(CLOCK_MONOTONIC);
    if (g_lc_p.on) { const uint64_t t0 = now; g_lc_p.on = 0; lc_check_copy(); now = clock_gettime_nsec_np(CLOCK_MONOTONIC); uint64_t d = now - t0; g_lc_walk_ns += d; if (d > g_lc_walk_max) g_lc_walk_max = d; }
    lc_periodic(now);
}
