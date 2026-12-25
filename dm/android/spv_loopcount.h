// Every loop of a compute shader made to count its trips, without changing when it leaves (DM_SPV_LOOPCOUNT, gfx_vk_loopcount.inc spv_fit_loopcount). A diagnostic.
// Why: Kirby Air Riders' City Trial on an AYN Thor (Adreno 740, Turnip) hangs the GPU about once every 5 minutes (kgsl "gpu timeout", our "hang recovery cut it short") in a
// family of about 7,865 compute shaders that build and walk lists of 320-byte nodes (DM_VK_BC named 1927ff971edb3600: 3 loops, 4 barriers, atomics, ballots), and after the
// cut submission a game thread spins forever on a byte the GPU was to write: the match freezes. Which loop runs away is not known. Capping the loops (spv_loopcap.h) made the
// hangs worse (12 in 5 minutes): their loops hold barriers, and a per-invocation cap makes the exit divergent. This pass only counts: it names the loop and leaves its exit be.
// How: each loop header (a block with OpLoopMerge) counts the trips of the loop in a Function variable of its own (initialized 0): before the OpLoopMerge, load, add 1, store,
// then OpFunctionCall of one function the pass adds, which writes the count into word <site> of the counters' buffer at each power of two and each multiple of
// SPV_LOOPCOUNT_EVERY: ((count & (count - 1)) == 0 || (count & (EVERY - 1)) == 0) ? (an atomic load of the word; below the count ? an atomic max of the count into it), in
// OpSelectionMerge-guarded blocks of that function, with no barrier in them. So a counter holds the most trips of an entry of its loop, rounded down to a power of two below
// EVERY and to a multiple of EVERY past it. The powers of two are the positive control: a loop that ran at all writes 1 at its first trip, so a healthy run shows its counters
// live (a list walk of a few trips shows too), and a report after a hang that names nothing can be told from counters that never worked. The load first keeps the atomics
// few: a counter that already holds its loop's usual most takes none (about log2(trips) loads an entry, and an atomic only when a count passes what it holds).
// The loop's merge block stores 0 into the variable at its start (after its OpPhi), so a count is the trips of one entry of the loop: an inner loop's trips are not summed
// over its outer loop's (with the count kept over the whole invocation, as spv_loopcap's, a nested loop of 10 trips under a runaway outer one would show 10 times the outer's
// count and be named instead).
// The loop's own branches and merge instructions are left as they are; the call is a plain instruction of the header block, so its control flow (the loop's CFG) is
// unchanged: the only new control flow is the guarded blocks inside the added function, which the driver inlines. Every OpLoopMerge of the module counts (up to
// SPV_LOOPCOUNT_MAX; *left the rest), whatever its header's branch or its merge block's OpPhi. Sites are numbered in the order of the OpLoopMerge in the module; *site gives
// each one's function and header label. Compute modules only (a GLCompute entry point). The buffer: a storage buffer variable at (set, binding), a runtime array of uint
// (StorageBuffer and Block from SPIR-V 1.4, listed in every entry point's interface; Uniform and BufferBlock before, as the translator writes them); atomics at Device scope
// (QueueFamily with the Vulkan memory model). Self-contained (no libc) for dm/tools/tests/test_spv_loopcount.py.
#pragma once
#include <stddef.h>
#include <stdint.h>

#define SPV_LOOPCOUNT_MAX 256            // loops counted in a module at most: the counters' descriptor covers this many words from the module's base
#define SPV_LOOPCOUNT_EVERY 4096u        // a power of two: a count is written into the buffer at every power of two up to it and every multiple of it past it
#define SPV_LOOPCOUNT_EXTRA(nl) (256 + (size_t)(nl) * 32)   // words a rewrite adds at most: decorations, types, constants and the function, then per loop a constant, a variable and 6 instructions

typedef struct { uint32_t fn, hdr; } spv_lcnt_site;   // a counted loop: its function's id and its header's label

// Whether the module may have loops to count: a GLCompute entry point and an OpLoopMerge
static int spv_loopcount_wanted(const uint32_t *w, size_t n) {
    if (n < 5 || w[0] != 0x07230203) return 0;
    int cs = 0;
    for (size_t i = 5; i < n; ) { uint32_t len = w[i] >> 16, op = w[i] & 0xffff; if (!len || i + len > n) return 0;
        if (op == 15 && len >= 3 && w[i + 1] == 5) cs = 1;
        if (op == 246) return cs;
        i += len; }
    return 0;
}

// Whether op is an instruction of the module's preamble before its types: capabilities, extensions, imports, the memory model, entry points and modes, debug and annotations
static int spv_lcnt_pre(uint32_t op) {
    return op == 17 || op == 10 || op == 11 || op == 14 || op == 15 || op == 16 || op == 331 || (op >= 2 && op <= 7) || op == 330 ||
           (op >= 71 && op <= 75) || op == 332 || op == 5632 || op == 5633;
}

// The rewrite into o (cap words) → its length, 0 when nothing was counted or o was too small. s: scratch of 2 * bound words. (set, binding): the counters' buffer.
// site[SPV_LOOPCOUNT_MAX]: each counted loop's function and header, by site; *nl: loops counted; *left: loops past SPV_LOOPCOUNT_MAX, not counted
static size_t spv_loopcount(const uint32_t *w, size_t n, uint32_t set, uint32_t binding, uint32_t *s, uint32_t *o, size_t cap, spv_lcnt_site *site, int *nl, int *left) {
    *nl = 0; *left = 0;
    if (!spv_loopcount_wanted(w, n)) return 0;
    const uint32_t bound = w[3], ver = w[1];
    uint32_t *hv = s, *mv = s + bound;   // hv[label]: a counted header's variable; mv[label]: the variable a counted loop's merge block sets back to 0
    for (uint32_t i = 0; i < 2 * bound; i++) s[i] = 0;
    uint32_t t_uint = 0, t_bool = 0, t_void = 0, t_fptr = 0, t_fn = 0, vk_mm = 0; size_t first_fn = 0, ann_end = 5;
    for (size_t i = 5; i < n; ) { uint32_t len = w[i] >> 16, op = w[i] & 0xffff; if (!len || i + len > n) return 0;
        if (op == 54) { first_fn = i; break; }
        if (op == 21 && len == 4 && w[i + 2] == 32 && w[i + 3] == 0 && !t_uint) t_uint = w[i + 1];
        if (op == 20 && len == 2 && !t_bool) t_bool = w[i + 1];
        if (op == 19 && len == 2 && !t_void) t_void = w[i + 1];
        if (op == 14 && len >= 3) vk_mm = w[i + 2] == 3;   // OpMemoryModel _ Vulkan
        if (spv_lcnt_pre(op)) ann_end = i + len;
        i += len; }
    if (!first_fn) return 0;
    for (size_t i = 5; i < first_fn; ) { uint32_t len = w[i] >> 16, op = w[i] & 0xffff;   // what the types above already give
        if (op == 32 && len == 4 && w[i + 2] == 7 && t_uint && w[i + 3] == t_uint && !t_fptr) t_fptr = w[i + 1];
        if (op == 33 && len == 5 && t_void && t_uint && w[i + 2] == t_void && w[i + 3] == t_uint && w[i + 4] == t_uint && !t_fn) t_fn = w[i + 1];
        i += len; }
    // the loops: every OpLoopMerge, by site, its header the block it ends (the last label before it)
    uint32_t next = bound, var[SPV_LOOPCOUNT_MAX];
    { uint32_t cur = 0, fn = 0;
      for (size_t i = first_fn; i < n; ) { uint32_t len = w[i] >> 16, op = w[i] & 0xffff; if (!len || i + len > n) return 0;
          if (op == 54 && len >= 3) fn = w[i + 2];
          if (op == 248 && len >= 2) cur = w[i + 1];
          if (op == 246 && len >= 3) {
              uint32_t m = w[i + 1];
              if (*nl >= SPV_LOOPCOUNT_MAX) (*left)++;
              else if (cur && cur < bound && m < bound && !hv[cur] && !mv[m]) { var[*nl] = next++; hv[cur] = mv[m] = var[*nl]; site[*nl].fn = fn; site[*nl].hdr = cur; (*nl)++; }
              else (*left)++; }
          i += len; } }
    if (!*nl) return 0;
    const int sites = *nl;
    size_t k = 0;
#define PUT(x) do { if (k >= cap) { *nl = 0; return 0; } o[k++] = (x); } while (0)
    uint32_t t_ra = next++, t_blk = next++, t_pblk = next++, t_pu = next++, buf = next++;
    const uint32_t sc = ver >= 0x10400 ? 12u : 2u;   // StorageBuffer (SPIR-V 1.4 on: Block, in the interface), else Uniform with BufferBlock
    for (int q = 0; q < 5; q++) PUT(w[q]);
    for (size_t i = 5; i < first_fn; ) { uint32_t len = w[i] >> 16, op = w[i] & 0xffff;
        if (op == 15 && ver >= 0x10400) { PUT(((len + 1) << 16) | 15); for (uint32_t q = 1; q < len; q++) PUT(w[i + q]); PUT(buf); }   // the buffer in the entry point's interface
        else for (uint32_t q = 0; q < len; q++) PUT(w[i + q]);
        i += len;
        if (i == ann_end) {   // the buffer's decorations, after the module's own
            PUT((4u << 16) | 71); PUT(t_ra); PUT(6); PUT(4);   // ArrayStride 4
            PUT((5u << 16) | 72); PUT(t_blk); PUT(0); PUT(35); PUT(0);   // member 0 Offset 0
            PUT((3u << 16) | 71); PUT(t_blk); PUT(sc == 12 ? 2u : 3u);   // Block / BufferBlock
            PUT((4u << 16) | 71); PUT(buf); PUT(34); PUT(set);   // DescriptorSet
            PUT((4u << 16) | 71); PUT(buf); PUT(33); PUT(binding); }   // Binding
    }
    // the types, constants and the buffer this needs, at the end of the globals
    if (!t_void) { t_void = next++; PUT((2u << 16) | 19); PUT(t_void); }
    if (!t_bool) { t_bool = next++; PUT((2u << 16) | 20); PUT(t_bool); }
    if (!t_uint) { t_uint = next++; PUT((4u << 16) | 21); PUT(t_uint); PUT(32); PUT(0); }
    if (!t_fptr) { t_fptr = next++; PUT((4u << 16) | 32); PUT(t_fptr); PUT(7); PUT(t_uint); }
    if (!t_fn) { t_fn = next++; PUT((5u << 16) | 33); PUT(t_fn); PUT(t_void); PUT(t_uint); PUT(t_uint); }
    PUT((3u << 16) | 29); PUT(t_ra); PUT(t_uint);   // OpTypeRuntimeArray
    PUT((3u << 16) | 30); PUT(t_blk); PUT(t_ra);   // OpTypeStruct
    PUT((4u << 16) | 32); PUT(t_pblk); PUT(sc); PUT(t_blk);
    PUT((4u << 16) | 32); PUT(t_pu); PUT(sc); PUT(t_uint);
    PUT((4u << 16) | 59); PUT(t_pblk); PUT(buf); PUT(sc);   // OpVariable
    uint32_t c0 = next++, c1 = next++, cm = next++, cs = vk_mm ? next++ : c1;   // 0 (Relaxed, member 0, site 0), 1 (site 1, Device scope), the mask; QueueFamily under the Vulkan memory model
    PUT((4u << 16) | 43); PUT(t_uint); PUT(c0); PUT(0);
    PUT((4u << 16) | 43); PUT(t_uint); PUT(c1); PUT(1);
    PUT((4u << 16) | 43); PUT(t_uint); PUT(cm); PUT(SPV_LOOPCOUNT_EVERY - 1);
    if (vk_mm) { PUT((4u << 16) | 43); PUT(t_uint); PUT(cs); PUT(5); }
    uint32_t cst[SPV_LOOPCOUNT_MAX];   // each site's index
    for (int q = 0; q < sites; q++) { if (q < 2) { cst[q] = q ? c1 : c0; continue; } cst[q] = next++; PUT((4u << 16) | 43); PUT(t_uint); PUT(cst[q]); PUT((uint32_t)q); }
    const uint32_t fnc = next++;   // the function that writes a count (below)
    // the functions: the variables after each one's first label, the count before each counted OpLoopMerge, the reset at each counted merge block
    int done = 0;   // the sites met
    for (size_t i = first_fn; i < n; ) {
        size_t f0 = i, fe = i;   // the function [f0, fe)
        while (fe < n && (w[fe] & 0xffff) != 56) fe += w[fe] >> 16;
        if (fe < n) fe += w[fe] >> 16;
        uint32_t fid = (w[f0] >> 16) >= 3 ? w[f0 + 2] : 0, cur = 0, reset = 0; int first = 1;
        for (size_t j = f0; j < fe; ) { uint32_t len = w[j] >> 16, op = w[j] & 0xffff;
            if (reset && op != 245 && op != 8 && op != 317 && op != 12) { PUT((3u << 16) | 62); PUT(reset); PUT(c0); reset = 0; }   // after the merge block's OpPhi (and OpLine, non-semantic OpExtInst)
            if (op == 246 && cur && cur < bound && hv[cur]) {   // a counted header: its site from its variable (the scan took bound + site for it)
                uint32_t q = hv[cur] - bound, v = hv[cur], a = next++, b = next++, r = next++;
                PUT((4u << 16) | 61); PUT(t_uint); PUT(a); PUT(v);
                PUT((5u << 16) | 128); PUT(t_uint); PUT(b); PUT(a); PUT(c1);
                PUT((3u << 16) | 62); PUT(v); PUT(b);
                PUT((6u << 16) | 57); PUT(t_void); PUT(r); PUT(fnc); PUT(b); PUT(cst[q]);   // OpFunctionCall fnc(count, site)
                done++; }
            for (uint32_t q = 0; q < len; q++) PUT(w[j + q]);
            if (op == 248 && len >= 2) { cur = w[j + 1];
                if (first) { first = 0; for (int q = 0; q < sites; q++) if (site[q].fn == fid) { PUT((5u << 16) | 59); PUT(t_fptr); PUT(var[q]); PUT(7); PUT(c0); } }   // ahead of the block's own OpVariables
                else if (cur < bound && mv[cur]) reset = mv[cur]; }
            j += len; }
        i = fe;
    }
    if (done != sites) { *nl = 0; return 0; }   // (a header met twice or not at all: never in a module the scan took)
    // fnc(count, site): count a power of two or a multiple of EVERY ? (buf[site] < count ? atomic max of count into buf[site])
    { uint32_t pc = next++, ps = next++, e = next++, m1 = next++, a2 = next++, p2 = next++, z0 = next++, z = next++, wn = next++, t = next++, j = next++,
               p = next++, old = next++, lt = next++, u = next++, j2 = next++, r = next++;
      PUT((5u << 16) | 54); PUT(t_void); PUT(fnc); PUT(0); PUT(t_fn);
      PUT((3u << 16) | 55); PUT(t_uint); PUT(pc);
      PUT((3u << 16) | 55); PUT(t_uint); PUT(ps);
      PUT((2u << 16) | 248); PUT(e);
      PUT((5u << 16) | 130); PUT(t_uint); PUT(m1); PUT(pc); PUT(c1);   // OpISub: count - 1
      PUT((5u << 16) | 199); PUT(t_uint); PUT(a2); PUT(pc); PUT(m1);   // OpBitwiseAnd: 0 at a power of two
      PUT((5u << 16) | 170); PUT(t_bool); PUT(p2); PUT(a2); PUT(c0);   // OpIEqual
      PUT((5u << 16) | 199); PUT(t_uint); PUT(z0); PUT(pc); PUT(cm);   // OpBitwiseAnd: 0 at a multiple of EVERY
      PUT((5u << 16) | 170); PUT(t_bool); PUT(z); PUT(z0); PUT(c0);   // OpIEqual
      PUT((5u << 16) | 166); PUT(t_bool); PUT(wn); PUT(p2); PUT(z);   // OpLogicalOr
      PUT((3u << 16) | 247); PUT(j); PUT(0);   // OpSelectionMerge j None
      PUT((4u << 16) | 250); PUT(wn); PUT(t); PUT(j);
      PUT((2u << 16) | 248); PUT(t);
      PUT((6u << 16) | 65); PUT(t_pu); PUT(p); PUT(buf); PUT(c0); PUT(ps);   // OpAccessChain buf.0[site]
      PUT((6u << 16) | 227); PUT(t_uint); PUT(old); PUT(p); PUT(cs); PUT(c0);   // OpAtomicLoad, Relaxed
      PUT((5u << 16) | 176); PUT(t_bool); PUT(lt); PUT(old); PUT(pc);   // OpULessThan: the counter below the count
      PUT((3u << 16) | 247); PUT(j2); PUT(0);   // OpSelectionMerge j2 None
      PUT((4u << 16) | 250); PUT(lt); PUT(u); PUT(j2);
      PUT((2u << 16) | 248); PUT(u);
      PUT((7u << 16) | 239); PUT(t_uint); PUT(r); PUT(p); PUT(cs); PUT(c0); PUT(pc);   // OpAtomicUMax, Relaxed
      PUT((2u << 16) | 249); PUT(j2);
      PUT((2u << 16) | 248); PUT(j2);
      PUT((2u << 16) | 249); PUT(j);
      PUT((2u << 16) | 248); PUT(j);
      PUT((1u << 16) | 253);   // OpReturn
      PUT((1u << 16) | 56); }   // OpFunctionEnd
#undef PUT
    o[3] = next;
    return k;
}
