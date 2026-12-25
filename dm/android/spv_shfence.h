// A compute shader's shared memory load fenced from the same invocation's earlier shared memory store where no barrier lies between them (DM_SPV_SHFENCE,
// gfx_vk_draw.inc spv_fit_shfence). nxnative's SharedMemoryFence (c409041e, Translation/Transforms/SharedMemoryFence.cs and its dmsh_tg_fence helper) for Vulkan.
// Why: Maxwell and Ampere code relies on a warp's 32 lanes running in lockstep and leaves the barrier out where a lane stores a word to shared memory and then loads
// a word another lane stored (a small scan or list step: STS, then LDS of the neighbour's slot). For one invocation that load and its own earlier store do not
// alias, so a compiler may move the load above the store, and on a GPU whose subgroup is not the warp nothing makes the other lane's store visible to it: the load
// reads the other lane's old value. Kirby Air Riders on an AYN Thor (Adreno 740, Turnip) hangs the GPU in City Trial in a family of about 7,865 compute shaders, 64
// invocations a workgroup, that build and walk lists of 320-byte nodes through storage buffers at c0 words 196, 220, 228 and 232 (gfx_vk_draw.inc lc_family), with
// warp ballots, shuffles and Workgroup atomics between their barriers (1927ff971edb3600: 3 loops, 4 barriers, 4 atomic ORs on shared memory, 128 shuffles). A walk
// that met a list a lane had not finished in its view loops until the driver's hang recovery cuts the submission, and a game thread then waits forever on a ready
// byte the cut work was to write. Capping the loops (spv_loopcap.h) made it worse; this orders the accesses the code assumed were ordered instead.
// How: the fence is an OpMemoryBarrier at Workgroup scope with AcquireRelease | WorkgroupMemory (0x108), placed before a load of Workgroup memory, an atomic on it,
// or a call of a function that may load it, wherever some path reaches that instruction from a store to Workgroup memory (or an atomic on it) by the same
// invocation with no ordering point in between: an OpControlBarrier or OpMemoryBarrier whose semantics take WorkgroupMemory at Workgroup scope or wider (the
// translator's barriers are OpControlBarrier Workgroup Workgroup 0x108), or a fence of this pass. A forward pass over each function's blocks carries "a store is
// pending" to a fixed point (a work list over the branches' targets, OpSwitch's taken conservatively), so a store at the bottom of a loop body reaches the load at
// its header over the back edge, and a store on one branch reaches a load after the merge. One fence orders every store before it, so a run of stores takes one
// fence, at the load that follows them, and stores at the end of the shader take none. A call goes through its callee's summary, worked out callees first:
// whether a load in it can follow a store made before the call (then the caller fences before the call), and whether it returns with a store pending, entered
// with none pending or with one; a call of a function the pass cannot follow (a cycle, a declaration) is taken as a load and a store. OpMemoryBarrier is not an
// execution barrier, so it is valid in divergent control flow; no OpControlBarrier is ever added. Memory is Workgroup by its pointer's type (an access chain, a
// parameter, a copy: every result of a Workgroup pointer type), so a function reading shared memory through a parameter counts as well. Compute modules only (every
// entry point GLCompute) with a Workgroup variable; one that needs no fence is left as it is. The scope and semantics are the module's own constants where it has
// them (the translator's barriers use the same two), else made before its first function. Self-contained (no libc) for dm/tools/tests/test_spv_shfence.py.
#pragma once
#include <stddef.h>
#include <stdint.h>

enum { SPV_SHFENCE_NONE = 0, SPV_SHFENCE_FNS = 1, SPV_SHFENCE_ROOM = 2, SPV_SHFENCE_FORM = 3 };   // why a module was left: no load to fence; too many functions; out too small; its layout
#define SPV_SHFENCE_FMAX 128   // functions taken at most (more: the module is left)
#define SPV_SHFENCE_SCRATCH(bound) (5 * (size_t)(bound))   // scratch words: per id its class and label tables, per block its words and the work list
#define SPV_SHFENCE_EXTRA(nf) (16 + 3 * (size_t)(nf))   // words a rewrite adds: an integer type and two constants at most, then 3 a fence

// Whether the module may need fences: every entry point GLCompute, and a Workgroup variable
static int spv_shfence_wanted(const uint32_t *w, size_t n) {
    if (n < 5 || w[0] != 0x07230203) return 0;
    int cs = 0, wg = 0;
    for (size_t i = 5; i < n; ) { uint32_t len = w[i] >> 16, op = w[i] & 0xffff; if (!len || i + len > n) return 0;
        if (op == 15 && len >= 3) { if (w[i + 1] != 5) return 0; cs = 1; }
        if (op == 59 && len >= 4 && w[i + 3] == 4) wg = 1;
        if (op == 54) break;
        i += len; }
    return cs && wg;
}

// pc[id]: the class of a pointer value (storage class + 1 in the low byte, 0xff for one past 254), SPV_SHF_T on a pointer type's own, SPV_SHF_I on a 32-bit integer
// type (SPV_SHF_S too when signed), SPV_SHF_K on a 32-bit integer constant under 0x10000 with its value in the high half. bk[id]: a label's block + 1, a function's index | SPV_SHF_FN
#define SPV_SHF_T 0x100u
#define SPV_SHF_I 0x200u
#define SPV_SHF_K 0x400u
#define SPV_SHF_S 0x800u
#define SPV_SHF_FN 0x80000000u
#define SPV_SHF_PEND 0x80000000u   // bt[b]: a store is pending where block b starts
enum { SPV_SHF_DONE = 1, SPV_SHF_READ = 2, SPV_SHF_CLEAN = 4, SPV_SHF_PENDING = 8, SPV_SHF_UNKNOWN = 14 };   // a function's summary: worked out; a load in it can follow a
                                                                                                         // store before the call; a store pending at its return entered clean / pending
typedef struct { uint32_t b0, b1, sum, called; } spv_shf_fn;
typedef struct { const uint32_t *w; uint32_t bound, nw, *pc, *bk, *bs, *bt, *wl; spv_shf_fn *F; } spv_shf;

static int spv_shf_wg(const spv_shf *t, uint32_t id) { return id < t->bound && (t->pc[id] & (0xffu | SPV_SHF_T)) == 4 + 1; }   // a pointer into Workgroup memory
// whether a barrier of memory scope sc and semantics se orders this invocation's Workgroup memory accesses on both sides
static int spv_shf_orders(const spv_shf *t, uint32_t sc, uint32_t se) {
    if (sc >= t->bound || se >= t->bound || !(t->pc[sc] & SPV_SHF_K) || !(t->pc[se] & SPV_SHF_K)) return 0;
    return (t->pc[sc] >> 16) <= 2 && ((t->pc[se] >> 16) & 0x100);   // CrossDevice, Device or Workgroup; WorkgroupMemory
}
static uint32_t spv_shf_sum(const spv_shf *t, uint32_t fn) {   // a callee's summary
    if (fn >= t->bound || !(t->bk[fn] & SPV_SHF_FN)) return SPV_SHF_UNKNOWN;
    uint32_t s = t->F[t->bk[fn] & ~SPV_SHF_FN].sum;
    return s & SPV_SHF_DONE ? s : SPV_SHF_UNKNOWN;
}
// Instruction x with *p (a store pending) before it → 1 when it needs a fence before it; *p after it
static int spv_shf_step(const spv_shf *t, const uint32_t *x, int *p) {
    uint32_t op = x[0] & 0xffff, len = x[0] >> 16; int f = 0;
    if (op == 224) { if (len == 4 && spv_shf_orders(t, x[2], x[3])) *p = 0; }   // OpControlBarrier execution memory semantics
    else if (op == 225) { if (len == 3 && spv_shf_orders(t, x[1], x[2])) *p = 0; }   // OpMemoryBarrier memory semantics
    else if (op == 57) { if (len >= 4) { uint32_t s = spv_shf_sum(t, x[3]);   // OpFunctionCall
            if (*p && (s & SPV_SHF_READ)) { f = 1; *p = 0; }
            *p = *p ? !!(s & SPV_SHF_PENDING) : !!(s & SPV_SHF_CLEAN); } }
    else if (op == 61) { if (len >= 4 && spv_shf_wg(t, x[3])) { f = *p; *p = 0; } }   // OpLoad
    else if (op == 62) { if (len >= 3 && spv_shf_wg(t, x[1])) *p = 1; }   // OpStore
    else if (op == 63 || op == 64) { if (len >= 3) { if (spv_shf_wg(t, x[2])) { f = *p; *p = 0; } if (spv_shf_wg(t, x[1])) *p = 1; } }   // OpCopyMemory(Sized) target source
    else if (op == 12) { for (uint32_t j = 5; j < len; j++) if (spv_shf_wg(t, x[j])) { f = *p; *p = 1; break; } }   // OpExtInst with a Workgroup pointer (Modf, Frexp): a load and a store
    else if ((op >= 227 && op <= 242) || op == 318 || op == 319 || op == 5614 || op == 5615 || op == 6035) {   // the atomics (OpAtomicStore and OpAtomicFlagClear: the pointer first)
        uint32_t q = op == 228 || op == 319 ? 1 : 3;
        if (len > q && spv_shf_wg(t, x[q])) { f = *p; *p = op != 227; } }   // reads (a fence before it) and, but for OpAtomicLoad, stores
    else if (op == 4457) { if (len >= 4 && spv_shf_wg(t, x[3])) { f = *p; *p = 0; } }   // OpCooperativeMatrixLoadKHR
    else if (op == 4458) { if (len >= 3 && spv_shf_wg(t, x[1])) *p = 1; }   // OpCooperativeMatrixStoreKHR
    return f;
}
// Block b entered with p → a store pending at its end; *nf (when given) += the fences it needs
static int spv_shf_block(const spv_shf *t, uint32_t b, int p, uint32_t *nf) {
    size_t i = t->bs[b], e = t->bt[b] & ~SPV_SHF_PEND;
    for (i += t->w[i] >> 16; i <= e; i += t->w[i] >> 16) if (spv_shf_step(t, t->w + i, &p) && nf) (*nf)++;
    return p;
}
// Block b's successors in [b0, b1) (its function's) marked pending, those newly so onto the work list. OpSwitch: every operand that is a label of the function, so a
// literal that is also a label's id adds an edge, which only makes the pass fence more
static void spv_shf_push(spv_shf *t, uint32_t b, uint32_t b0, uint32_t b1) {
    const uint32_t *x = t->w + (t->bt[b] & ~SPV_SHF_PEND); uint32_t op = x[0] & 0xffff, len = x[0] >> 16, j0, j1;
    if (op == 249) { j0 = 1; j1 = 2; } else if (op == 250) { j0 = 2; j1 = 4; } else if (op == 251) { j0 = 2; j1 = len; } else return;
    for (uint32_t j = j0; j < j1 && j < len; j++) {
        uint32_t l = x[j]; if (l >= t->bound || !t->bk[l] || (t->bk[l] & SPV_SHF_FN)) continue;
        uint32_t s = t->bk[l] - 1; if (s < b0 || s >= b1 || (t->bt[s] & SPV_SHF_PEND)) continue;
        t->bt[s] |= SPV_SHF_PEND; t->wl[t->nw++] = s; }
}
// Function f entered with e (a store pending) → a store pending at one of its returns; *nf += the fences it needs. Leaves each of its blocks' state in bt
static int spv_shf_fn_run(spv_shf *t, uint32_t f, int e, uint32_t *nf) {
    uint32_t b0 = t->F[f].b0, b1 = t->F[f].b1; int x = 0;
    for (uint32_t b = b0; b < b1; b++) t->bt[b] &= ~SPV_SHF_PEND;
    t->nw = 0;
    if (e && b0 < b1) { t->bt[b0] |= SPV_SHF_PEND; t->wl[t->nw++] = b0; }
    for (uint32_t b = b0; b < b1; b++) if (!(t->bt[b] & SPV_SHF_PEND) && spv_shf_block(t, b, 0, NULL)) spv_shf_push(t, b, b0, b1);   // what each block stores itself
    while (t->nw) { uint32_t b = t->wl[--t->nw]; if (spv_shf_block(t, b, 1, NULL)) spv_shf_push(t, b, b0, b1); }   // then on to a fixed point (each block once)
    for (uint32_t b = b0; b < b1; b++) {
        int p = spv_shf_block(t, b, !!(t->bt[b] & SPV_SHF_PEND), nf);
        uint32_t op = t->w[t->bt[b] & ~SPV_SHF_PEND] & 0xffff;
        if (op == 253 || op == 254) x |= p;   // OpReturn, OpReturnValue (OpKill and OpUnreachable return nothing)
    }
    return x;
}

// The module with its fences into o (cap words) → its length; 0 when nothing is done (*why says why: SPV_SHFENCE_*; ROOM with *nf the fences needed, so the caller
// can retry with SPV_SHFENCE_EXTRA(*nf) more words than n). *nf: the fences added. sc: SPV_SHFENCE_SCRATCH(bound) words
static size_t spv_shfence(const uint32_t *w, size_t n, uint32_t *sc, uint32_t *o, size_t cap, int *nf, int *why) {
    *nf = 0; *why = SPV_SHFENCE_FORM;
    if (!spv_shfence_wanted(w, n) || n >= SPV_SHF_PEND) { *why = SPV_SHFENCE_NONE; return 0; }
    spv_shf_fn F[SPV_SHFENCE_FMAX];
    spv_shf T; spv_shf *t = &T;
    uint32_t bound = w[3];
    t->w = w; t->bound = bound; t->nw = 0; t->F = F;
    t->pc = sc; t->bk = sc + bound; t->bs = sc + 2 * (size_t)bound; t->bt = sc + 3 * (size_t)bound; t->wl = sc + 4 * (size_t)bound;
    for (size_t i = 0; i < 2 * (size_t)bound; i++) sc[i] = 0;
    // the ids' classes, the blocks and the functions
    uint32_t nb = 0, nfn = 0, ity = 0, k2 = 0, k264 = 0; int cur = -1, k2u = 0, k264u = 0; size_t first_fn = 0;
    for (size_t i = 5; i < n; ) { uint32_t len = w[i] >> 16, op = w[i] & 0xffff; const uint32_t *x = w + i; if (!len || i + len > n) return 0;
        if (op == 32 && len == 4) { if (x[1] < bound) t->pc[x[1]] = (x[2] < 254 ? x[2] + 1 : 0xff) | SPV_SHF_T; }   // OpTypePointer
        else if (op == 4417 && len == 3) { if (x[1] < bound) t->pc[x[1]] = (x[2] < 254 ? x[2] + 1 : 0xff) | SPV_SHF_T; }   // OpTypeUntypedPointerKHR
        else if (op == 21 && len == 4) { if (x[1] < bound && x[2] == 32) { t->pc[x[1]] = SPV_SHF_I | (x[3] ? SPV_SHF_S : 0); if (!ity || !x[3]) ity = x[1]; } }   // OpTypeInt 32 (unsigned first)
        else if (op == 43 && len == 4) { if (x[1] < bound && x[2] < bound && (t->pc[x[1]] & SPV_SHF_I) && x[3] < 0x10000) { t->pc[x[2]] = SPV_SHF_K | x[3] << 16;   // OpConstant
                int u = !(t->pc[x[1]] & SPV_SHF_S);   // the module's barriers' own constants are unsigned: those first
                if (x[3] == 2 && (!k2 || (u && !k2u))) { k2 = x[2]; k2u = u; } if (x[3] == 0x108 && (!k264 || (u && !k264u))) { k264 = x[2]; k264u = u; } } }
        else if (len >= 3 && x[1] < bound && x[2] < bound && (t->pc[x[1]] & SPV_SHF_T)) t->pc[x[2]] = t->pc[x[1]] & 0xff;   // a result of a pointer type (its type the first operand)
        if (op == 54) {   // OpFunction
            if (nfn == SPV_SHFENCE_FMAX) { *why = SPV_SHFENCE_FNS; return 0; }
            if (len < 5 || x[2] >= bound) return 0;
            if (!first_fn) first_fn = i;
            F[nfn].b0 = F[nfn].b1 = nb; F[nfn].sum = 0; F[nfn].called = 0; t->bk[x[2]] = SPV_SHF_FN | nfn; nfn++; cur = -1; }
        else if (op == 248) { if (!nfn || len < 2 || x[1] >= bound || nb >= bound) return 0; t->bk[x[1]] = nb + 1; t->bs[nb] = t->bt[nb] = (uint32_t)i; cur = (int)nb++; }   // OpLabel
        else if (op == 56) { if (!nfn) return 0; F[nfn - 1].b1 = nb; cur = -1; }   // OpFunctionEnd
        else if (cur >= 0 && op != 8 && op != 317) t->bt[cur] = (uint32_t)i;   // the block's last instruction so far but OpLine / OpNoLine: at its end, its terminator
        i += len; }
    if (!first_fn) return 0;
    // the callees' summaries, callees first (a function whose callees are not all worked out waits for the next round; a cycle is left unknown)
    for (uint32_t b = 0; b < nb; b++) for (size_t i = t->bs[b]; i <= (t->bt[b] & ~SPV_SHF_PEND); i += w[i] >> 16)
        if ((w[i] & 0xffff) == 57 && (w[i] >> 16) >= 4 && w[i + 3] < bound && (t->bk[w[i + 3]] & SPV_SHF_FN)) F[t->bk[w[i + 3]] & ~SPV_SHF_FN].called = 1;
    for (uint32_t round = 0, progress = 1; progress && round <= nfn; round++) {
        progress = 0;
        for (uint32_t f = 0; f < nfn; f++) {
            if (!F[f].called || (F[f].sum & SPV_SHF_DONE)) continue;
            if (F[f].b0 >= F[f].b1) { F[f].sum = SPV_SHF_DONE | SPV_SHF_UNKNOWN; progress = 1; continue; }   // a declaration
            int ready = 1;
            for (uint32_t b = F[f].b0; b < F[f].b1 && ready; b++) for (size_t i = t->bs[b]; i <= (t->bt[b] & ~SPV_SHF_PEND) && ready; i += w[i] >> 16)
                if ((w[i] & 0xffff) == 57 && (w[i] >> 16) >= 4 && w[i + 3] < bound && (t->bk[w[i + 3]] & SPV_SHF_FN) && !(F[t->bk[w[i + 3]] & ~SPV_SHF_FN].sum & SPV_SHF_DONE)) ready = 0;
            if (!ready) continue;
            uint32_t c0 = 0, c1 = 0; int x0 = spv_shf_fn_run(t, f, 0, &c0), x1 = spv_shf_fn_run(t, f, 1, &c1);
            F[f].sum = SPV_SHF_DONE | (c1 > c0 ? SPV_SHF_READ : 0) | (x0 ? SPV_SHF_CLEAN : 0) | (x1 ? SPV_SHF_PENDING : 0); progress = 1;
        }
    }
    for (uint32_t f = 0; f < nfn; f++) if (F[f].called && !(F[f].sum & SPV_SHF_DONE)) F[f].sum = SPV_SHF_DONE | SPV_SHF_UNKNOWN;
    // every function's own fences, entered with nothing pending (its callers fence before a call that needs it): each block's state left in bt for the copy
    uint32_t total = 0;
    for (uint32_t f = 0; f < nfn; f++) spv_shf_fn_run(t, f, 0, &total);
    if (!total) { *why = SPV_SHFENCE_NONE; return 0; }
    uint32_t nbound = bound, mk = 0;
    if (!k2 || !k264) { if (!ity) { ity = nbound++; mk |= 1; } if (!k2) { k2 = nbound++; mk |= 2; } if (!k264) { k264 = nbound++; mk |= 4; } }
    if (cap < n + SPV_SHFENCE_EXTRA(total)) { *nf = (int)total; *why = SPV_SHFENCE_ROOM; return 0; }
    // the copy: the type and constants before the first function, a fence before each instruction that needs one
    size_t k = 0; uint32_t made = 0; int p = 0, in = 0;
    for (int q = 0; q < 5; q++) o[k++] = w[q];
    for (size_t i = 5; i < n; ) { uint32_t len = w[i] >> 16, op = w[i] & 0xffff;
        if (i == first_fn) {
            if (mk & 1) { o[k++] = 4u << 16 | 21; o[k++] = ity; o[k++] = 32; o[k++] = 0; }   // OpTypeInt 32 0
            if (mk & 2) { o[k++] = 4u << 16 | 43; o[k++] = ity; o[k++] = k2; o[k++] = 2; }   // Workgroup
            if (mk & 4) { o[k++] = 4u << 16 | 43; o[k++] = ity; o[k++] = k264; o[k++] = 0x108; }   // AcquireRelease | WorkgroupMemory
        }
        if (op == 248) { in = 1; p = !!(t->bt[t->bk[w[i + 1]] - 1] & SPV_SHF_PEND); }
        else if (op == 54 || op == 56) in = 0;
        else if (in && spv_shf_step(t, w + i, &p)) { o[k++] = 3u << 16 | 225; o[k++] = k2; o[k++] = k264; made++; }   // OpMemoryBarrier Workgroup 0x108
        for (uint32_t j = 0; j < len; j++) o[k++] = w[i + j];
        i += len; }
    if (made != total) return 0;   // (the copy walks the blocks as the pass did: never)
    o[3] = nbound; *nf = (int)made; *why = SPV_SHFENCE_NONE;
    return k;
}
