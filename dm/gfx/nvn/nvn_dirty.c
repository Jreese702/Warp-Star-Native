// Write-protect dirty-page tracking for guest memory: pool pages of packaged textures (CPU writes, GPU reads) are set read-only after upload, and as soon as the game writes it faults -> mark dirty, unprotect;
// before use, check the write generation of the covered pages and re-upload if newer than at upload time. NVN semantics: a texture descriptor points to pool memory, and the GPU reads the current content every time
// (measured: the game writes streamed assets into texture storage that is still being sampled, without re-registering).
// Signal handler constraint: the page-fault path uses only atomic operations and mprotect, no allocation, no locks.
#include "nvn_dirty.h"
#include "range_index.h"
#include "../../host/dm.h"
#include <stdatomic.h>
#include <pthread.h>
#include <sys/mman.h>
#include <unistd.h>
#include <mach/mach_time.h>
#include <sched.h>
#if defined(__APPLE__)
#include <mach/mach.h>   // vm_region_64 (page_writable)
#else
#include <linux/futex.h>   // FUTEX_WAKE_OP (page_writable)
#include <sys/syscall.h>
#endif

// Order of page state and mprotect: the side changing protection first sets the state to BUSY and sets the final state only after mprotect has landed; other threads wait when they see BUSY.
//   set read-only: NONE -> BUSY -> mprotect(read-only) -> PROT; unprotect: PROT -> BUSY -> mprotect(writable) -> NONE.
// Invariant: a page whose state is NONE is always writable, one whose state is PROT is always read-only. Setting read-only used to be "record PROT, then mprotect"; in between, another thread's unprotect-before-write
// (the movie decoder thread writing a frame into texture storage, a disk read into a guest buffer) could set the state back to NONE, then the mprotect landed => the page read-only with state NONE: a game thread writing it got only
// "re-execute" from the fault handler and spun forever; a host system call reading into it saw NONE in prep_write, skipped, and failed with EFAULT (reproduced by t_dirty_race).
// BUSY lasts at most one mprotect (plus a few atomic writes when setting read-only). The wait is capped at BUSY_WAIT_MS and reports red beyond it: in the fault handler it then returns "not our page" so the crash handler reports truthfully
// OPEN (nvn_dirty_open): protected, made writable for a moment without counting as written; a host write takes it as it takes a protected page.
enum { PG_NONE = 0, PG_PROT = 1, PG_BUSY = 2, PG_OPEN = 3 };
enum { BUSY_WAIT_MS = 2000 };
// Android tags heap pointers in the top byte (TBI, 0xb4... from Scudo), while the kernel's si->si_addr in SIGSEGV strips the tag.
// Keep the original tagged pointer in range_t for memory accesses/mprotect, and untag for all address comparisons and page-index math.
static inline uintptr_t dirty_untag(uintptr_t a) {
#if defined(__ANDROID__)
    return a & 0x00ffffffffffffffULL;
#else
    return a;
#endif
}
// Tracked ranges = the memory pools (registered by MemoryPoolInitialize). After a pool is destroyed its live=0 slot is reused; the signal handler scans without locks.
// The table grows in blocks of 1,024 slots, up to 262,144; a block is never moved or freed, so the signal handler reads it without locks. A pool past the end goes untracked: its textures count
// as dirty and are re-uploaded at every use. The table was a fixed 256 slots (Zelda has about 300 pools at the title), then a fixed 4,096, and Breath of the Wild reaches 4,006 pools in its first
// shrine. The scans only cover slots in use, so the capacity itself costs nothing
enum { BLK_SHIFT = 10, BLK = 1 << BLK_SHIFT, NBLK = 256, MAX_RANGE = BLK * NBLK };
// Ranges are rounded to host pages (16 KB) but guest memory pools are only 4 KB aligned: adjacent pools share their first / last pages, so one address can fall in several registered ranges.
// So: "is this texture tracked" looks for a range that holds its whole span; a fault / host pre-write unprotects and stamps every range covering that page; pool destruction identifies its range by the pool's exact start mem.
// (Previously the first range containing the address was always taken: two SMBW ASTC 6x5 textures whose pool's first page is shared with a small preceding pool were judged untracked and re-uploaded on every use, about 6 MB per frame)
// born: the clock when the range was registered. A page's generation starts at 0 then, so a stamp taken before that (content checked in a pool this memory held before, or while
// it was in no pool) could not see a write made in between: the old pool's pages were made writable when it was destroyed, and the game wrote the next pool's data into them
// without a fault. A stamp older than born therefore counts as written (nvn_dirty_since_cached, nvn_dirty_since_except)
enum { AHEAD_MAX = 32 };   // write streams followed in a range at once, at most (DM_DIRTY_STREAMS)
typedef struct { uintptr_t base, end, mem; _Atomic uint8_t *state; _Atomic uint64_t *gen; _Atomic(_Atomic uint8_t *) sparse; size_t cap; _Atomic int live; uint64_t born; _Atomic uintptr_t ahead[AHEAD_MAX]; _Atomic uint32_t ahead_k; } range_t;   // sparse: per page, protected for a placement sparse tile (nvn_dirty_protect_sparse)
static _Atomic(range_t *) g_blk[NBLK];
static inline range_t *rg(int i) { return &atomic_load_explicit(&g_blk[i >> BLK_SHIFT], memory_order_acquire)[i & (BLK - 1)]; }
static _Atomic int g_nr;
static uintptr_t g_pg, g_shift;
static _Atomic uint64_t g_now = 1;
static _Atomic uint64_t g_faults, g_preps;
static _Atomic uint64_t g_adds_total;
static _Atomic int g_live, g_live_peak;   // number of registered pools and peak (for the memory readout line)
void nvn_dirty_stat(int *live, int *peak, int *cap) { *live = atomic_load(&g_live); *peak = atomic_load(&g_live_peak); *cap = MAX_RANGE; }
static _Atomic int g_overflow_logged;
static pthread_mutex_t g_slot_mu = PTHREAD_MUTEX_INITIALIZER;   // Pool creation, retirement and protection serialize descriptor lifetime; the page-fault path does not touch this mutex
static _Atomic uint64_t g_mp_calls, g_mp_pages, g_mp_ticks;   // This module's mprotect: call count, pages covered, time spent (mach timebase, safe in the page-fault path too)
static _Atomic uint64_t g_mp_begun, g_mp_done;   // this module's protection changes begun and finished: on_fault tells from them whether its scan saw the protection as it is
static void mp(uintptr_t a, size_t len, int prot) {
    atomic_fetch_add(&g_mp_begun, 1);
    uint64_t t = mach_absolute_time(); mprotect((void *)a, len, prot); atomic_fetch_add(&g_mp_done, 1);
    atomic_fetch_add(&g_mp_ticks, mach_absolute_time() - t); atomic_fetch_add(&g_mp_calls, 1); atomic_fetch_add(&g_mp_pages, len >> g_shift);
}

static mach_timebase_info_data_t g_tb;   // obtained when the first pool is registered (the fault path only multiplies and divides)
static _Atomic int g_busy_red;
// Wait for this page to leave BUSY. Returns 1 = it has left; 0 = waited past the limit (reported red once). Usable in a signal handler: only atomic reads, mach_absolute_time and sched_yield
static int busy_wait(range_t *r, uintptr_t p) {
    uint64_t t0 = 0;
    for (unsigned n = 1; atomic_load(&r->state[p]) == PG_BUSY; n++) {
        if (n & 0x3ff) continue;
        uint64_t now = mach_absolute_time(); if (!t0) t0 = now;
        if ((now - t0) * g_tb.numer / g_tb.denom > (uint64_t)BUSY_WAIT_MS * 1000000ull) {
            if (!atomic_exchange(&g_busy_red, 1)) LOG("[RED] dirty-page tracking: page %p stuck 'busy' for over %d ms (the thread changing its protection has not finished), no longer waiting", (void *)(r->base + (p << g_shift)), BUSY_WAIT_MS);
            return 0; }
        sched_yield();
    }
    return 1;
}
static int live_at(int i) { return atomic_load_explicit(&rg(i)->live, memory_order_acquire); }
static _Atomic uint64_t g_rgen;   // registrations and retirements (below, with prep_write)
// The live ranges sorted by base (range_index.h), kept per thread and made again when g_rgen has moved: a host write the remembered sets miss (prep_write) and a span the one-range
// memo misses (find_span) look their ranges up there instead of walking every one. Ocarina of Time registers about 4,500 ranges; on a Galaxy Z Fold 8 in Kokiri Forest the walks
// for its completion thread's counter reports and write-backs were about 8 ms of that thread's 10-11 ms a frame. Never made from the fault handler (it allocates): on_fault walks
static __thread ri_t t_ri;
static int ri_build(ri_t *x, uint64_t gen) {   // 0: no memory (the caller walks every range)
    int n = atomic_load(&g_nr);
    if (!ri_reserve(x, n)) return 0;
    for (int i = 0; i < n; i++) if (live_at(i)) { range_t *r = rg(i); ri_add(x, dirty_untag(r->base), dirty_untag(r->end), i); }
    ri_sort(x); x->gen = gen; return 1;
}
static ri_t *ri_now(void) { uint64_t gen = atomic_load_explicit(&g_rgen, memory_order_acquire); ri_t *x = &t_ri; return x->gen == gen || ri_build(x, gen) ? x : NULL; }
// The registered range that holds all of [a, a+len) (used for a texture's tracking / protection / dirty check)
static _Atomic int g_span_last;   // the last range found: looks come in runs over one pool, and a scan of Mario Kart World's 5,000 pools per look took a quarter of its submit thread's time
static range_t *find_span(uintptr_t a, size_t len) {
    a = dirty_untag(a);
    int n = atomic_load(&g_nr), k = atomic_load_explicit(&g_span_last, memory_order_relaxed);
    if (k < n) { range_t *r = rg(k); if (live_at(k) && a >= dirty_untag(r->base) && a + len <= dirty_untag(r->end)) return r; }
    const ri_t *x = ri_now();
    if (x) {   // (a range registered since the index was made holds nothing protected or stamped yet: not finding it reads as untracked, as before its registration)
        for (int j = ri_first(x, a); j < x->n && x->e[j].lo <= a; j++) { int i = x->e[j].idx; range_t *r = rg(i);
            if (live_at(i) && a >= dirty_untag(r->base) && a + len <= dirty_untag(r->end)) { atomic_store_explicit(&g_span_last, i, memory_order_relaxed); return r; } }
        return NULL;
    }
    for (int i = 0; i < n; i++) { range_t *r = rg(i); if (live_at(i) && a >= dirty_untag(r->base) && a + len <= dirty_untag(r->end)) { atomic_store_explicit(&g_span_last, i, memory_order_relaxed); return r; } }
    return NULL;
}
static void stamp_page(range_t *r, uintptr_t p) {
    atomic_store(&r->gen[p], atomic_fetch_add(&g_now, 1) + 1);
    // Publish completion after the generation: a checker may have cached "clean" using the incremented clock before the generation store. Both fault and host-write paths
    // must invalidate that cached clock, as the page stays writable until the next upload protects it again.
    atomic_fetch_add(&g_now, 1);
}
static _Atomic uint64_t g_sparse_writes;   // writes to pages protected for a placement sparse tile (nvn_dirty_sparse_writes)
static void sparse_note(range_t *r, uintptr_t p) { _Atomic uint8_t *sp = atomic_load(&r->sparse); if (sp && atomic_exchange(&sp[p], 0)) atomic_fetch_add(&g_sparse_writes, 1); }
static void unprotect_page(range_t *r, uintptr_t p) {   // The caller has already changed the state from PROT to BUSY
    mp(r->base + (p << g_shift), g_pg, PROT_READ | PROT_WRITE);
    stamp_page(r, p); sparse_note(r, p);
    atomic_store(&r->state[p], PG_NONE);
}
// Take a protected or open page for unprotecting (-> BUSY): 1 = taken; 0 = not, with the state found in *st
static int take_page(range_t *r, uintptr_t p, uint8_t *st) {
    *st = PG_PROT;
    if (atomic_compare_exchange_strong(&r->state[p], st, PG_BUSY)) return 1;
    return *st == PG_OPEN && atomic_compare_exchange_strong(&r->state[p], st, PG_BUSY);
}
// Unprotect one page of a range: if protected, unprotect and stamp it; if another thread is changing its protection, wait for it to finish and look again -- if the other side was setting read-only, the page is PROT after the wait and still has to be unprotected
// (an unprotect-before-write never reaches the fault handler, so it must be done here). Returns 1 = this page was protected by this module and is writable now; 0 = it was already NONE (on_fault asks the
// kernel whether it is writable: page_writable); -1 = the wait on BUSY timed out
// A NONE page with a generation used to count as ours (1: "another thread just unprotected it, re-execute"), unasked: a page something else had made read-only since was then claimed at every fault, and
// the store re-faulted for as long as that protection stayed, without reaching the next hook or the crash handler: for one that never goes, a silent freeze of the thread. DM_ALIAS_UNMAP_HOLD_MS makes
// such pages (hle_svc.c guest_release: an alias page the game gives back stays read-only for the hold, Kirby Air Riders' 2 s, then goes inaccessible), as do the freeze windows of raw global memory and
// the pool file (their hooks, after this one, wait those out). nxnative a3d58526 (seedds/nxnative, refs #3097 and #3180) made the same change
static int release_page(range_t *r, uintptr_t p, _Atomic uint64_t *count) {
    for (;;) {
        uint8_t st;
        if (take_page(r, p, &st)) { unprotect_page(r, p); if (count) atomic_fetch_add(count, 1); return 1; }
        if (st != PG_BUSY) return 0;   // already NONE: another thread just unprotected it (on_fault asks page_writable), or a read-only protection that is not this module's (claimed, it re-faults forever)
        if (!busy_wait(r, p)) return -1;
    }
}
// The kernel's word on the host page at a: would a write land there now (writable, and on the Mac not executable)? Made only for a fault no range claimed
#if defined(__APPLE__)
static int page_writable(uintptr_t a) {   // one vm_region call (nxnative's)
    vm_address_t pg = a & ~(g_pg - 1), va = pg; vm_size_t vs = 0; vm_region_basic_info_data_64_t bi; mach_msg_type_number_t cnt = VM_REGION_BASIC_INFO_COUNT_64; mach_port_t obj = MACH_PORT_NULL;
    if (vm_region_64(mach_task_self(), &va, &vs, VM_REGION_BASIC_INFO_64, (vm_region_info_t)&bi, &cnt, &obj) != KERN_SUCCESS || va > pg) return 0;
    return (bi.protection & (VM_PROT_WRITE | VM_PROT_EXECUTE)) == VM_PROT_WRITE;
}
#else
// Linux has no call that reads a page's protection, and /proc/self/maps is thousands of lines to parse in a signal handler. A futex wake-op instead: the kernel adds 0 to
// the page's first word atomically, as a write of its own that never reaches this handler: -EFAULT when no write can land (read-only, inaccessible, past a file's end;
// it faults the page in when it can), else the word stays as it was, and a store another thread makes to it meanwhile is not lost (an atomic add). One system call
static int page_writable(uintptr_t a) {
    static uint32_t none;   // the wake-op's first word: no thread waits on it, and none is woken (0 and 0)
    int e = errno;   // (a signal handler: the interrupted code's errno is left as it was)
    long r = syscall(SYS_futex, &none, FUTEX_WAKE_OP | FUTEX_PRIVATE_FLAG, 0, 0UL, (uint32_t *)(a & ~(g_pg - 1)), FUTEX_OP(FUTEX_OP_ADD, 0, FUTEX_OP_CMP_EQ, 0));
    errno = e;
    return r >= 0;
}
#endif
// The fault handler's index: the same sorted ranges, in one of two buffers made under g_slot_mu by protect_in (fi_refresh, which the handler can't do: it allocates and sorts)
// and published by pointer. A buffer is made again only while it is not the published one; its seq is odd while it is being made, and a handler that read it across a change
// (seq moved) walks every range instead, as it does when the index is older than g_rgen. Arrays outgrown are not freed, since a handler may still be reading them (as the page
// tables above): one block per size, grown by half. Made again only after a fault had to walk (g_fi_walks), so registrations in a burst, as at a load, don't make one each.
// A guest write to a protected page walked about 4,500 ranges in Ocarina of Time: 24 us a fault on a Galaxy Z Fold 8 in Kokiri Forest, where the uniform buffers' stamps
// (gfx_vk_draw.inc ucopy) protect pages the game writes every frame
typedef struct { int cap; ri_e *e; uintptr_t *mx; } fi_arr;
typedef struct { _Atomic uint64_t seq; uint64_t gen; _Atomic int n; _Atomic(fi_arr *) arr; } fi_t;
static fi_t g_fib[2]; static _Atomic(fi_t *) g_fi; static _Atomic uint64_t g_fi_walks;
static void fi_refresh(void) {   // g_slot_mu held
    uint64_t gen = atomic_load_explicit(&g_rgen, memory_order_acquire); fi_t *p = atomic_load_explicit(&g_fi, memory_order_acquire);
    if ((p && p->gen == gen) || !atomic_load_explicit(&g_fi_walks, memory_order_relaxed)) return;
    fi_t *q = p == &g_fib[0] ? &g_fib[1] : &g_fib[0]; fi_arr *ar = atomic_load_explicit(&q->arr, memory_order_relaxed); int n = atomic_load(&g_nr);
    atomic_fetch_add_explicit(&q->seq, 1, memory_order_relaxed); atomic_thread_fence(memory_order_release);   // odd: a handler reading q looks again
    if (!ar || ar->cap < n) {
        int c = n + n / 2 + 64; fi_arr *na = malloc(sizeof *na + (size_t)c * (sizeof *na->e + sizeof *na->mx));
        if (!na) { atomic_thread_fence(memory_order_release); atomic_fetch_add_explicit(&q->seq, 1, memory_order_relaxed); return; }   // (unchanged, still stale: not published)
        na->cap = c; na->e = (ri_e *)(na + 1); na->mx = (uintptr_t *)(na->e + c); ar = na; atomic_store_explicit(&q->arr, na, memory_order_relaxed);
    }
    ri_t t = {gen, 0, ar->cap, ar->e, ar->mx};
    for (int i = 0; i < n; i++) if (live_at(i)) { range_t *r = rg(i); ri_add(&t, dirty_untag(r->base), dirty_untag(r->end), i); }
    ri_sort(&t); q->gen = gen; atomic_store_explicit(&q->n, t.n, memory_order_relaxed);
    atomic_thread_fence(memory_order_release); atomic_fetch_add_explicit(&q->seq, 1, memory_order_relaxed);
    atomic_store_explicit(&g_fi, q, memory_order_release); atomic_store_explicit(&g_fi_walks, 0, memory_order_relaxed);
}
static int fi_find(uintptr_t a, int *idx, int max) {   // the fault handler: the ranges holding a into idx, how many; -1: walk them all
    fi_t *p = atomic_load_explicit(&g_fi, memory_order_acquire); if (!p) return -1;
    uint64_t s = atomic_load_explicit(&p->seq, memory_order_acquire);
    if ((s & 1) || p->gen != atomic_load_explicit(&g_rgen, memory_order_acquire)) return -1;
    fi_arr *ar = atomic_load_explicit(&p->arr, memory_order_relaxed); int n = atomic_load_explicit(&p->n, memory_order_relaxed), cnt = 0;
    if (!ar || n > ar->cap) return -1;   // (read across a change: the arrays read are whole either way, never freed)
    ri_t t = {0, n, ar->cap, ar->e, ar->mx};
    for (int k = ri_first(&t, a); k < n && ar->e[k].lo <= a; k++) if (ar->e[k].end > a) { if (cnt == max) return -1; idx[cnt++] = ar->e[k].idx; }
    atomic_thread_fence(memory_order_acquire);
    return atomic_load_explicit(&p->seq, memory_order_relaxed) == s ? cnt : -1;
}
// DM_DIRTY_AHEAD=<pages> (12-15; default 31, 0 off): a write fault on the page right after the last page a fault in the same range released (the game streaming data into a
// pool, a page at a time) releases the next <pages> protected pages of the range too, with one mprotect, as a host write over them would (release_pages). Kirby Air Riders
// fills its City Trial field's texture pools so as the race starts: 3,000 to 8,500 faults a frame, each an mprotect taking the process's memory map lock for writing, which
// the six asset threads and five job workers then queued on (0.45 to 2.5 s of mprotect in one frame, frames of 100 to 515 ms). On the AYN Thor, the race's first 5 s: faults
// 26,000-54,000 -> 3,600-6,600, mprotect 2-6 s -> 0.45-1.4 s, the worst such frame 137-515 ms -> 87-159 ms. Pages released ahead are stamped as
// written: a texture over them that is not written after all is uploaded once more, never kept stale. Each range follows 8 streams at once (Kirby's six asset threads write into one pool together)
static void release_pages(range_t *r, uintptr_t p, uintptr_t q, _Atomic uint64_t *count);
// DM_DIRTY_STREAMS=<1..32> (12-24): how many streams a range follows. Kirby Air Riders' Road Trip loads its next area with eleven loaders and five job workers while the car drives:
// more streams than eight, which then push each other out, and every page of them faults again. DM_DIRTY_FIRST=<pages> (0 off): a fault that goes on no stream releases the
// rest of its aligned block of <pages> (a power of two) too
static int g_streams = 8; static uintptr_t g_first;
static uintptr_t g_ahead = 31;   // read once, at the first registration (the fault handler reads no environment)
static _Atomic uint64_t g_ahead_runs, g_ahead_pages;
static void fault_one(range_t *r, uintptr_t a, int *ours, int *stuck) {   // (checked again against its range: a slot reused since is not ours)
    uintptr_t ub = dirty_untag(r->base), ue = dirty_untag(r->end);
    if (a < ub || a >= ue) return;
    uintptr_t p = (a - ub) >> g_shift;
    int x = release_page(r, p, &g_faults); if (x > 0) *ours = 1; else if (x < 0) *stuck = 1;
    if (x <= 0 || !g_ahead) return;
    uintptr_t np = (ue - ub) >> g_shift; int k = 0;
    while (k < g_streams && atomic_load_explicit(&r->ahead[k], memory_order_relaxed) + 1 != p) k++;
    if (k == g_streams || p + 1 >= np) {   // no stream ends at the page before: this fault may start one (a slot round robin; several threads fill one pool at once)
        atomic_store_explicit(&r->ahead[atomic_fetch_add_explicit(&r->ahead_k, 1, memory_order_relaxed) % (uint32_t)g_streams], p, memory_order_relaxed);
        if (g_first > 1 && p + 1 < np) {   // (the stream then ends at the block's end)
            uintptr_t e = p | (g_first - 1); if (e >= np) e = np - 1;
            if (e > p) { for (int j = 0; j < g_streams; j++) { uintptr_t was = p; if (atomic_compare_exchange_strong(&r->ahead[j], &was, e)) break; }
                release_pages(r, p + 1, e, &g_ahead_pages); atomic_fetch_add_explicit(&g_ahead_runs, 1, memory_order_relaxed); } }
        return; }
    uintptr_t q = p + g_ahead < np ? p + g_ahead : np - 1;
    atomic_store_explicit(&r->ahead[k], q, memory_order_relaxed);   // the stream's next fault past the run (at q + 1) goes on
    release_pages(r, p + 1, q, &g_ahead_pages); atomic_fetch_add_explicit(&g_ahead_runs, 1, memory_order_relaxed);
}
static int fault_scan(uintptr_t a, int *stuck) {   // every range holding a released: 1 one of them was protected here and is writable now
    int ours = 0, n = atomic_load(&g_nr), idx[16], nf = fi_find(a, idx, 16);
    if (nf >= 0) { for (int k = 0; k < nf; k++) if (live_at(idx[k])) fault_one(rg(idx[k]), a, &ours, stuck); return ours; }
    atomic_fetch_add_explicit(&g_fi_walks, 1, memory_order_relaxed);
    for (int i = 0; i < n; i++)   // Every range sharing the page must be released: releasing only one leaves the other range's state at "protected", and later writes no longer fault and are missed
        if (live_at(i)) fault_one(rg(i), a, &ours, stuck);
    return ours;
}
// The safety net under on_fault: a store it claims again and again with nothing of its own changed (the page writable by the kernel's word, yet the store faults: a fault
// that is no protection fault, or a protection page_writable cannot see) re-faults forever, as the NONE pages above did, a silent freeze of that thread. So the claims in
// a row at one address are counted per thread, and past REFAULT_MAX (a fraction of a second of re-faults) the fault is said once ("[RED] [dirty] store at ... re-faulted")
// and handed on as not ours: to the next hook, or to the crash handler, whose report names the store. A claim that unprotected a page itself starts the count again: a page
// the replay protects again every frame (a uniform buffer's stamp, gfx_vk_draw.inc ucopy) faults at one address once a frame, and would reach the cap in half an hour.
// Per thread without thread-local storage (a dynamic TLS block may be made at its first use, which a signal handler must not do): a slot by pthread_self, which another
// thread can take over (two threads that share a slot and re-fault in turn are not counted)
enum { REFAULT_MAX = 100000, RF_SLOTS = 256 };
typedef struct { _Atomic uintptr_t th, at; _Atomic uint32_t n; } refault_t;
static refault_t g_rf[RF_SLOTS]; static _Atomic int g_rf_red;
static int refault_note(uintptr_t a, int same) {   // same: claimed with nothing of this module's changed. 1: claimed; 0: handed on
    uintptr_t th = (uintptr_t)pthread_self(); refault_t *r = &g_rf[(uint64_t)th * 0x9E3779B97F4A7C15ull >> 56];
    if (!same) { if (atomic_load_explicit(&r->th, memory_order_relaxed) == th) atomic_store_explicit(&r->n, 0, memory_order_relaxed); return 1; }
    if (atomic_load_explicit(&r->th, memory_order_relaxed) != th || atomic_load_explicit(&r->at, memory_order_relaxed) != a) {
        atomic_store_explicit(&r->th, th, memory_order_relaxed); atomic_store_explicit(&r->at, a, memory_order_relaxed); atomic_store_explicit(&r->n, 1, memory_order_relaxed); return 1; }
    uint32_t n = atomic_fetch_add_explicit(&r->n, 1, memory_order_relaxed) + 1;
    if (n <= REFAULT_MAX) return 1;
    atomic_store_explicit(&r->n, 0, memory_order_relaxed);
    if (!atomic_exchange(&g_rf_red, 1)) LOG("[RED] [dirty] store at %p re-faulted %u times: handing it to the crash handler (said once)", (void *)a, n);
    return 0;
}
// A write fault: claimed (1: re-executed) when a range here had the page protected and has unprotected it. One no range claims (a NONE page, or one in no range) is
// claimed when the page is writable by now (page_writable: another thread unprotected it after the fault, or a pool over it was retired, nvn_dirty_remove_range making its
// pages writable before it dropped the range); when it is not, but a protection change of this module ran during the scan (a pool registered over the page and protected
// it, say), the scan runs again. Only a scan and a look with no change of this module during them hands the fault on as not ours: to the next hook (raw global memory's and
// the pool file's freeze windows wait theirs out), or to the crash handler. A BUSY page whose wait timed out is not ours, as before (the crash handler reports truthfully).
// As nxnative's on_fault at a3d58526, with page_writable made for Linux and the safety net above
static int on_fault(void *addr, int is_write, void *uc) {
    (void)uc;
    if (!is_write) return 0;
    uintptr_t a = dirty_untag((uintptr_t)addr);
    for (int tries = 0; tries < 1000; tries++) {
        uint64_t done = atomic_load(&g_mp_done); int stuck = 0;
        if (fault_scan(a, &stuck)) return refault_note(a, 0);
        if (stuck) return 0;
        if (page_writable(a)) return refault_note(a, 1);
        if (atomic_load(&g_mp_begun) == done) return 0;   // none begun since the scan began, none in flight then: the page's protection is not this module's
    }
    return 0;
}
// Unprotect pages p..q of a range with one mprotect per run of protected pages (a host write over a whole texture, e.g. WriteTexels, used to make one system call per 16 KB page:
// Link's Awakening, about 275 a frame). Pages another thread is changing are handled one by one after the run so far is finished, so no BUSY page is held while waiting
static void release_pages(range_t *r, uintptr_t p, uintptr_t q, _Atomic uint64_t *count) {
    uintptr_t run = 0; int open = 0;
    for (uintptr_t i = p; i <= q + 1; i++) {
        uint8_t st = PG_NONE; int took = i <= q && take_page(r, i, &st);
        if (took) { if (!open) { run = i; open = 1; } continue; }
        if (open) {
            mp(r->base + (run << g_shift), (i - run) << g_shift, PROT_READ | PROT_WRITE);
            for (uintptr_t k = run; k < i; k++) { stamp_page(r, k); sparse_note(r, k); atomic_store(&r->state[k], PG_NONE); }
            if (count) atomic_fetch_add(count, i - run);
            open = 0;
        }
        if (i <= q && st == PG_BUSY) release_page(r, i, count);   // another thread is changing it: wait, then unprotect it if it ended up protected
    }
}
// The ranges covering the pages of a host write, remembered per thread for the next write to the same pages while no pool was registered or retired since (g_rgen): a scan of
// every registered range for each write cost 14.8 us on a Galaxy Z Fold 8 in Ocarina of Time's Kokiri Forest, where the completion thread writes about 2,200 counter reports a frame,
// 16 bytes each at the next address of one pool (about 30 ms a frame on that thread, which then retired chunks slower than the GPU finished them, and the GPU went idle between them).
// A page's ranges change only at a registration or a retirement, and a range registered since has no protected page yet, so a set remembered before it is still right to release
static _Atomic uint64_t g_rgen = 1;   // registrations and retirements so far, + 1 (nvn_dirty_add_range, nvn_dirty_remove_range)
enum { PW_MAX = 4, PW_N = 32 };   // ranges a page can be in (adjacent pools share their rounded boundary pages; more are not remembered); page spans remembered, by their first page
typedef struct { uint64_t gen; uintptr_t lo, hi; int n, idx[PW_MAX]; } pw_t;
static __thread pw_t t_pw[PW_N];
static void prep_write(void *addr, size_t len) {
    uintptr_t a = dirty_untag((uintptr_t)addr), e = a + len;
    if (!len) return;
    uintptr_t lo = a & ~(g_pg - 1), hi = (e + g_pg - 1) & ~(g_pg - 1); uint64_t gen = atomic_load_explicit(&g_rgen, memory_order_acquire);
    pw_t *c = &t_pw[(lo >> g_shift) % PW_N];
    int n = atomic_load(&g_nr), cached = c->gen == gen && lo >= c->lo && hi <= c->hi;
    if (!cached) { c->gen = gen; c->lo = lo; c->hi = hi; c->n = 0; }
    ri_t *x = cached ? NULL : ri_now(); int ix = x != NULL;   // the walk goes through the index, from its first entry that can reach lo
    for (int k = cached ? 0 : ix ? ri_first(x, lo) : 0; k < (cached ? c->n : ix ? x->n : n); k++) {
        if (ix && x->e[k].lo >= hi) break;   // (sorted by base: no later entry reaches the write)
        int i = cached ? c->idx[k] : ix ? x->e[k].idx : k; range_t *r = rg(i);
        if (!live_at(i)) continue;
        uintptr_t ub = dirty_untag(r->base), ue = dirty_untag(r->end);
        if (hi <= ub || lo >= ue) continue;   // (base and end are page-aligned: the pages overlap when the bytes do)
        if (!cached) { if (c->n < PW_MAX) c->idx[c->n++] = i; else c->gen = 0; }
        uintptr_t l = a > ub ? a : ub, h = e < ue ? e : ue;
        release_pages(r, (l - ub) >> g_shift, (h - 1 - ub) >> g_shift, &g_preps);
    }
}

void nvn_dirty_add_range(const void *mem, size_t size) {
    static int inited;
    if (!inited) { inited = 1; { const char *e = getenv("DM_DIRTY_AHEAD"); if (e && *e) g_ahead = (uintptr_t)strtoul(e, NULL, 10); if (g_ahead > 256) g_ahead = 256;
        if ((e = getenv("DM_DIRTY_STREAMS")) && *e) { g_streams = atoi(e); if (g_streams < 1) g_streams = 1; if (g_streams > AHEAD_MAX) g_streams = AHEAD_MAX; }
        if ((e = getenv("DM_DIRTY_FIRST")) && *e) { unsigned long v = strtoul(e, NULL, 10); g_first = v <= 256 && !(v & (v - 1)) ? v : 0; } } g_pg = (uintptr_t)getpagesize(); g_shift = __builtin_ctzl(g_pg); mach_timebase_info(&g_tb); dm_fault_hook_register(on_fault); dm_guest_write_prep_register(prep_write); }
    atomic_fetch_add(&g_adds_total, 1);
    pthread_mutex_lock(&g_slot_mu);
    int n = atomic_load(&g_nr);
    int slot = -1;
    for (int i = 0; i < n; i++) if (!live_at(i)) { slot = i; break; }
    if (slot < 0) {
        if (n >= MAX_RANGE) {
            int expected = 0;
            if (atomic_compare_exchange_strong(&g_overflow_logged, &expected, 1)) LOG("[RED] dirty-page tracking ranges are full (%d), pool %p not tracked", MAX_RANGE, mem);
            pthread_mutex_unlock(&g_slot_mu); return;
        }
        slot = n;
        if (!atomic_load_explicit(&g_blk[n >> BLK_SHIFT], memory_order_acquire)) {   // published before g_nr counts the slot (the scans read g_nr first)
            range_t *b = calloc(BLK, sizeof *b); if (!b) die("dirty-page tracking range table allocation failed (block %d)", n >> BLK_SHIFT);
            atomic_store_explicit(&g_blk[n >> BLK_SHIFT], b, memory_order_release);
        }
    }
    { int lv = atomic_fetch_add(&g_live, 1) + 1, pk = atomic_load(&g_live_peak); while (lv > pk && !atomic_compare_exchange_weak(&g_live_peak, &pk, lv)) {} }
    range_t *r = rg(slot);
    uintptr_t base = (uintptr_t)mem & ~(g_pg - 1), end = ((uintptr_t)mem + size + g_pg - 1) & ~(g_pg - 1);
    size_t np = (end - base) >> g_shift;
    _Atomic uint8_t *state = r->state;
    _Atomic uint64_t *gen = r->gen;
    if (r->cap < np) {
        state = calloc(np, 1); gen = calloc(np, sizeof *gen);
        if (!state || !gen) die("dirty-page table allocation failed (%zu pages)", np);
        // The old array is not freed: the signal handler may still have a very brief stale reader; leak = 9 bytes per page.
        atomic_store(&r->sparse, NULL);   // sized for the old cap, not freed for the same reason
        r->cap = np;
    } else {
        memset((void *)state, 0, np); memset((void *)gen, 0, np * sizeof *gen);
        _Atomic uint8_t *sp = atomic_load(&r->sparse); if (sp) memset((void *)sp, 0, np);
    }
    r->base = base; r->end = end; r->mem = (uintptr_t)mem; r->state = state; r->gen = gen;
    for (int k = 0; k < AHEAD_MAX; k++) atomic_store_explicit(&r->ahead[k], (uintptr_t)-2, memory_order_relaxed);   // (fault_one: no fault seen in it yet)
    r->born = atomic_fetch_add(&g_now, 1) + 1; atomic_fetch_add(&g_now, 1);   // published by the release store of live below; stamps taken from now on are past it
    if (slot == n) atomic_store(&g_nr, n + 1);
    atomic_store_explicit(&r->live, 1, memory_order_release);
    atomic_fetch_add_explicit(&g_rgen, 1, memory_order_release);   // (prep_write's remembered ranges)
    pthread_mutex_unlock(&g_slot_mu);
}
// Pool destruction: first restore still-protected pages to writable (the pool memory may be reused for something else once returned to the game), then mark invalid
void nvn_dirty_remove_range(const void *mem) {
    pthread_mutex_lock(&g_slot_mu);
    range_t *r = NULL; int n = atomic_load(&g_nr);
    uintptr_t umem = dirty_untag((uintptr_t)mem);
    for (int i = 0; i < n && !r; i++) if (live_at(i) && dirty_untag(rg(i)->mem) == umem) r = rg(i);   // Match by the pool's exact start: an adjacent pool sharing a page may have the same rounded base
    if (r) { prep_write((void *)r->base, r->end - r->base); atomic_store_explicit(&r->live, 0, memory_order_release); atomic_fetch_sub(&g_live, 1); atomic_fetch_add_explicit(&g_rgen, 1, memory_order_release); }
    pthread_mutex_unlock(&g_slot_mu);
}
// A zero-copy Metal buffer made while any of its pages is read-only drops every GPU write through it, with no error, even to pages never protected and even once its pages are writable again;
// one made over writable pages keeps working when they are protected later (M4 Pro probe; LEGO Star Wars: The Skywalker Saga's font copies inside its 1.4 GB pool, issue #1591). So the protected
// pages of [addr, addr + len) are opened for the buffer: nvn_dirty_open makes them writable without counting them as written, the buffer is made, and nvn_dirty_close protects them again and
// counts as written only the pages whose bytes changed meanwhile (a write to an open page does not fault, so their hash before and after is what sees it). Counting every opened page as written
// (2d544e0d) read every packaged texture there again, though nothing wrote it: 34 on Ocarina of Time's village walk, 4,038 in its first load on a contributor's build that makes chunks there,
// and storage the GPU drew into lost its content (LEGO's 3D picture went black). A host write to an open page takes it as a protected one (stamped, left writable, not protected again). No protection starts between open and close:
// protection and pool retirement wait meanwhile (g_slot_mu, under which a page cannot become protected); the page-fault path takes no lock and is not held up
typedef struct { range_t *r; uintptr_t p; uint64_t h; } open_pg;
static open_pg *g_open; static size_t g_nopen, g_copen;   // the pages nvn_dirty_open opened, by range and then page; g_slot_mu held
static _Atomic uint64_t g_opened, g_open_changed;
static uint64_t page_hash(const void *page) {   // xxHash64's rounds over a page's four lanes: a change to any word changes it, and changes to several cancel only by chance (2^-64)
    const uint64_t P1 = 0x9E3779B185EBCA87ull, P2 = 0xC2B2AE3D27D4EB4Full, *w = page;
    uint64_t a = P1 + P2, b = P2, c = 0, d = -P1;
    for (size_t i = 0, n = g_pg / 8; i < n; i += 4) {
        a = __builtin_rotateleft64(a + w[i] * P2, 31) * P1; b = __builtin_rotateleft64(b + w[i + 1] * P2, 31) * P1;
        c = __builtin_rotateleft64(c + w[i + 2] * P2, 31) * P1; d = __builtin_rotateleft64(d + w[i + 3] * P2, 31) * P1;
    }
    uint64_t h = __builtin_rotateleft64(a, 1) + __builtin_rotateleft64(b, 7) + __builtin_rotateleft64(c, 12) + __builtin_rotateleft64(d, 18);
    h ^= h >> 33; h *= P2; h ^= h >> 29; h *= P1; return h ^ (h >> 32);
}
static void open_add(range_t *r, uintptr_t p, uint64_t h) {
    if (g_nopen == g_copen) {
        size_t cap = g_copen ? 2 * g_copen : 1024; open_pg *grown = realloc(g_open, cap * sizeof *g_open);
        if (!grown) die("dirty-page tracking: out of memory for %zu open pages", cap);
        g_open = grown; g_copen = cap;
    }
    g_open[g_nopen++] = (open_pg){r, p, h};
}
void nvn_dirty_open(const void *addr, size_t len) {
    pthread_mutex_lock(&g_slot_mu);
    g_nopen = 0;
    uintptr_t a = dirty_untag((uintptr_t)addr), e = a + len; int n = atomic_load(&g_nr);
    for (int k = 0; len && k < n; k++) {
        range_t *r = rg(k);
        if (!live_at(k)) continue;
        uintptr_t ub = dirty_untag(r->base), ue = dirty_untag(r->end);
        if (e <= ub || a >= ue) continue;
        uintptr_t lo = a > ub ? a : ub, hi = e < ue ? e : ue, p = (lo - ub) >> g_shift, q = (hi - 1 - ub) >> g_shift, run = 0; int open = 0;
        for (uintptr_t i = p; i <= q + 1; i++) {
            // A protected page is read-only and, with g_slot_mu held, stays protected until someone unprotects it: hashed first, then taken; one unprotected meanwhile is not ours
            uint8_t st = i <= q ? atomic_load(&r->state[i]) : PG_NONE; int took = 0;
            if (st == PG_PROT) {
                uint64_t h = page_hash((const void *)(r->base + (i << g_shift)));
                if ((took = atomic_compare_exchange_strong(&r->state[i], &st, PG_BUSY))) open_add(r, i, h);
            }
            if (took) { if (!open) { run = i; open = 1; } continue; }
            if (open) {
                mp(r->base + (run << g_shift), (i - run) << g_shift, PROT_READ | PROT_WRITE);
                for (uintptr_t j = run; j < i; j++) atomic_store(&r->state[j], PG_OPEN);
                open = 0;
            }
            if (st == PG_BUSY) busy_wait(r, i);   // being unprotected: writable once it is done (with g_slot_mu held nothing protects it), and the buffer must not be made before
        }
    }
    atomic_fetch_add(&g_opened, g_nopen);
}
void nvn_dirty_close(void) {
    size_t changed = 0;
    for (size_t j = 0; j < g_nopen; ) {
        // A run: one range's consecutive pages still open. A page a host write took meanwhile (stamped, left writable) ends the run and is left as it is
        range_t *r = g_open[j].r; size_t s = j;
        for (uint8_t st = PG_OPEN; j < g_nopen && g_open[j].r == r && g_open[j].p == g_open[s].p + (j - s) && atomic_compare_exchange_strong(&r->state[g_open[j].p], &st, PG_BUSY); st = PG_OPEN) j++;
        if (j == s) { j++; continue; }
        mp(r->base + (g_open[s].p << g_shift), (j - s) << g_shift, PROT_READ);   // protected again first: a write from here on faults as usual, and the bytes stay as hashed below
        for (size_t k = s; k < j; k++) atomic_store(&r->state[g_open[k].p], PG_PROT);
        for (size_t k = s; k < j; k++)
            if (page_hash((const void *)(r->base + (g_open[k].p << g_shift))) != g_open[k].h) { stamp_page(r, g_open[k].p); sparse_note(r, g_open[k].p); changed++; }
    }
    atomic_fetch_add(&g_open_changed, changed);
    g_nopen = 0;
    pthread_mutex_unlock(&g_slot_mu);
}
void nvn_dirty_open_stats(uint64_t *opened, uint64_t *changed) { *opened = atomic_load(&g_opened); *changed = atomic_load(&g_open_changed); }
int nvn_dirty_tracked(const void *addr, size_t len) {
    return find_span((uintptr_t)addr, len) != NULL;
}
// The tracked range holding [addr, addr+len), as a handle a caller keeps (packaged textures: the scan over every range ran twice per texture lookup). NULL = untracked
const void *nvn_dirty_span(const void *addr, size_t len) { return len ? find_span((uintptr_t)addr, len) : NULL; }
// Set read-only: mark the pages BUSY first and mark them PROT only after mprotect has landed (for the order and the invariant see the state notes at the top of the file)
static void protect_in(const void *span, const void *addr, size_t len) {
    // Keep this descriptor live through the last mprotect. Retirement restores
    // RW under this same mutex; it must not finish between lookup and PG_BUSY.
    pthread_mutex_lock(&g_slot_mu);
    fi_refresh();   // (the pages about to be protected fault next)
    range_t *r = (range_t *)span; uintptr_t ua = dirty_untag((uintptr_t)addr);
    if (!len) r = NULL;
    else if (!r || !atomic_load_explicit(&r->live, memory_order_acquire) || ua < dirty_untag(r->base) || ua + len > dirty_untag(r->end)) r = find_span((uintptr_t)addr, len);
    if (!r) { pthread_mutex_unlock(&g_slot_mu); return; }
    uintptr_t a = dirty_untag((uintptr_t)addr), ub = dirty_untag(r->base), p = (a - ub) >> g_shift, q = (a + len - 1 - ub) >> g_shift;
    // Consecutive pages are merged into one mprotect (per-page calls reach thousands per frame on the first upload of large textures; character select page startup frame 5: 4888 calls).
    // Pages already PROT / BUSY break the consecutive run: do not protect again, and do not touch pages another thread is changing.
    // A BUSY page is waited out (the run so far is protected first, so none of ours is BUSY meanwhile) and looked at again: an unprotect in progress leaves the page writable
    // with a generation the caller's stamp may cover, so skipped, its later writes never faulted and the texture stayed stale (MacNativeGames a166602)
    uintptr_t run = 0; int open = 0;
    for (uintptr_t i = p; i <= q + 1; i++) {
        uint8_t st = PG_NONE;
        int took = i <= q && atomic_compare_exchange_strong(&r->state[i], &st, PG_BUSY);
        if (took && !open) { run = i; open = 1; }
        if (!took && open) { mp(r->base + (run << g_shift), (i - run) << g_shift, PROT_READ); for (uintptr_t k = run; k < i; k++) atomic_store(&r->state[k], PG_PROT); open = 0; }
        if (!took && i <= q && st == PG_BUSY && busy_wait(r, i)) i--;   // this page again
    }
    pthread_mutex_unlock(&g_slot_mu);
}
void nvn_dirty_protect(const void *addr, size_t len) { protect_in(NULL, addr, len); }
// A caller that keeps its range (nvn_dirty_span) skips the lookup: a uniform buffer stamped again at each rebind after a write (gfx_vk_draw.inc ucopy) looked its pool up among
// about 4,500 ranges each time, past find_span's one-range memo whenever the buffers bound in turn lie in different pools
void nvn_dirty_protect_span(const void *span, const void *addr, size_t len) { protect_in(span, addr, len); }
// As nvn_dirty_protect, for the pages behind a placement sparse tile: a write to one of them moves nvn_dirty_sparse_writes, which nothing else moves, so its textures need no look at their tiles
// until one is written (the page table's walk per look is what this replaces; nvn_mtl.m sparse_look)
void nvn_dirty_protect_sparse(const void *addr, size_t len) {
    nvn_dirty_protect(addr, len);
    pthread_mutex_lock(&g_slot_mu);
    range_t *r = len ? find_span((uintptr_t)addr, len) : NULL;
    if (r) {
        _Atomic uint8_t *sp = atomic_load(&r->sparse);
        if (!sp) { sp = calloc(r->cap, 1); atomic_store(&r->sparse, sp); }
        if (sp) { uintptr_t a = dirty_untag((uintptr_t)addr), ub = dirty_untag(r->base); for (uintptr_t i = (a - ub) >> g_shift, q = (a + len - 1 - ub) >> g_shift; i <= q; i++) atomic_store(&sp[i], 1); }
    }
    pthread_mutex_unlock(&g_slot_mu);
}
uint64_t nvn_dirty_sparse_writes(void) { return atomic_load(&g_sparse_writes); }
uint64_t nvn_dirty_now(void) { return atomic_load(&g_now); }
// As nvn_dirty_since, with the caller's last range kept in *span (rechecked, scanned again only if it no longer holds the span; a slot reused by another pool over the same memory
// holds it too, and a stamp older than that pool's registration then counts as written: born): a packaged texture keeps its handle (the scan over every range ran twice per texture lookup), and a sparse texture's page-table walk (hle_nvn.c vpt_walk) asks once per run of
// physical pages, which mostly lie in one pool, where find_span scans every registered range (about 4,300 in a Mario Kart World race)
int nvn_dirty_since_cached(const void **span, const void *addr, size_t len, uint64_t stamp) {
    if (!len) return 0;
    range_t *r = (range_t *)*span; uintptr_t a = dirty_untag((uintptr_t)addr);
    if (!r || !atomic_load_explicit(&r->live, memory_order_acquire) || a < dirty_untag(r->base) || a + len > dirty_untag(r->end)) { r = find_span(a, len); *span = r; }
    if (!r) return 1;   // When untracked, conservatively treat as dirty: better to upload more than to show stale content
    if (stamp < r->born) return 1;   // checked before this pool was registered over the memory: what was written there in between left no generation (born)
    uintptr_t ub = dirty_untag(r->base), p = (a - ub) >> g_shift, q = (a + len - 1 - ub) >> g_shift;
    for (uintptr_t i = p; i <= q; i++) if (atomic_load(&r->gen[i]) > stamp) return 1;   // The generation of the last write before upload is <= the stamp; any later write must be > the stamp
    return 0;
}
int nvn_dirty_since_span(const void *span, const void *addr, size_t len, uint64_t stamp) { return nvn_dirty_since_cached(&span, addr, len, stamp); }
int nvn_dirty_since(const void *addr, size_t len, uint64_t stamp) { return nvn_dirty_since_span(NULL, addr, len, stamp); }
// A page counts unless it holds a byte of an excepted range: the host wrote those pages itself (a GPU copy's bytes written into the storage, nvn_mtl.m pkg_copy_absorb), and the caller
// judges any other write into them (none can be told from the host's own by the page's generation)
size_t nvn_dirty_since_except(const void *span, const void *addr, size_t len, uint64_t stamp, const uintptr_t (*ex)[2], int nex, uintptr_t *first) {
    if (!len) return 0;
    range_t *r = (range_t *)span; uintptr_t a = dirty_untag((uintptr_t)addr);
    if (!r || !atomic_load_explicit(&r->live, memory_order_acquire) || a < dirty_untag(r->base) || a + len > dirty_untag(r->end)) r = find_span(a, len);
    if (!r) return SIZE_MAX;
    uintptr_t ub = dirty_untag(r->base), p = (a - ub) >> g_shift, q = (a + len - 1 - ub) >> g_shift; size_t n = 0; int before = stamp < r->born;   // every page counts (born)
    for (uintptr_t i = p; i <= q; i++) {
        if (!before && atomic_load(&r->gen[i]) <= stamp) continue;
        uintptr_t lo = ub + (i << g_shift), hi = lo + g_pg; int mine = 0;
        for (int k = 0; k < nex && !mine; k++) mine = dirty_untag(ex[k][0]) < hi && dirty_untag(ex[k][1]) > lo;
        if (mine) continue;
        if (!n++ && first) *first = lo < a ? a : lo;
    }
    return n;
}
void nvn_dirty_slot_stats(int *live, int *used_slots, uint64_t *adds_total) {
    int n = atomic_load(&g_nr), active = 0;
    for (int i = 0; i < n; i++) active += live_at(i) != 0;
    *live = active; *used_slots = n; *adds_total = atomic_load(&g_adds_total);
}
void nvn_dirty_stats(uint64_t *faults, uint64_t *preps) { *faults = atomic_load(&g_faults); *preps = atomic_load(&g_preps); }
void nvn_dirty_mp_stats(uint64_t *calls, uint64_t *pages, uint64_t *ns) {
    static mach_timebase_info_data_t tb; if (!tb.denom) mach_timebase_info(&tb);
    *calls = atomic_load(&g_mp_calls); *pages = atomic_load(&g_mp_pages); *ns = atomic_load(&g_mp_ticks) * tb.numer / tb.denom;
}
void nvn_dirty_ahead_stats(uint64_t *runs, uint64_t *pages) { *runs = atomic_load(&g_ahead_runs); *pages = atomic_load(&g_ahead_pages); }
// DM_NVN_SYNC_GUARD (gfx_vk_guard.inc) makes placed pool pages read-only for a moment and writable again whole; these keep this module's own protection true through that.
// nvn_dirty_holds: a range covering a has the page protected or changing here (not NONE). Signal-handler safe: atomics only
int nvn_dirty_holds(uintptr_t a) {
    a = dirty_untag(a); if (!g_shift) return 0;
    int n = atomic_load(&g_nr);
    for (int i = 0; i < n; i++) { if (!live_at(i)) continue; range_t *r = rg(i); uintptr_t ub = dirty_untag(r->base), ue = dirty_untag(r->end);
        if (a >= ub && a < ue && atomic_load(&r->state[(a - ub) >> g_shift]) != PG_NONE) return 1; }
    return 0;
}
// nvn_dirty_reprotect: [lo, hi) was just made writable whole by the caller: every page of it this module holds protected (PROT) is made read-only again, one mprotect a run.
// A page another thread is changing (BUSY) is waited out first, so a protection it set before the caller's mprotect landed is put back too. Not for the signal handler (the index)
uint64_t nvn_dirty_reprotect(uintptr_t lo, uintptr_t hi) {
    lo = dirty_untag(lo); hi = dirty_untag(hi); if (!g_shift || hi <= lo) return 0;
    uint64_t calls = 0; const ri_t *x = ri_now(); int n = atomic_load(&g_nr);
    for (int k = x ? ri_first(x, lo) : 0; k < (x ? x->n : n); k++) {
        if (x && x->e[k].lo >= hi) break;
        int i = x ? x->e[k].idx : k; if (!live_at(i)) continue; range_t *r = rg(i);
        uintptr_t ub = dirty_untag(r->base), ue = dirty_untag(r->end); if (hi <= ub || lo >= ue) continue;
        uintptr_t p = ((lo > ub ? lo : ub) - ub) >> g_shift, q = ((hi < ue ? hi : ue) - 1 - ub) >> g_shift, run = 0; int open = 0;
        for (uintptr_t j = p; j <= q + 1; j++) {
            int prot = 0;
            if (j <= q) { if (atomic_load(&r->state[j]) == PG_BUSY) busy_wait(r, j); prot = atomic_load(&r->state[j]) == PG_PROT; }
            if (prot) { if (!open) { run = j; open = 1; } continue; }
            if (open) { mp(r->base + (run << g_shift), (j - run) << g_shift, PROT_READ); calls++; open = 0; }
        }
    }
    return calls;
}
