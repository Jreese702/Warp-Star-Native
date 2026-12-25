// Every loop of a compute shader made to leave after SPV_LOOPCAP_N trips through its header (DM_SPV_LOOPCAP, gfx_vk_draw.inc spv_fit_loopcap).
// Why: Kirby Air Riders on an AYN Thor (Adreno 740, Turnip) hung the GPU at course loads and in races. GPU breadcrumbs (DM_VK_BC) named single-workgroup dispatches of
// one family of 64-invocation compute shaders (b54a3551d8c5749a, 13a53b3266029507: atomics, barriers, three loops) that take 28 us when they finish and ran past the
// driver's 2 s until its hang recovery cut the submission short; three such in a row lost the device and the picture froze for good while the game ran on. A loop of
// theirs never ends on what this replay gives them. With a cap the dispatch ends, its results that time are whatever the cut loop left, and the GPU goes on.
// How: each loop header (a block with OpLoopMerge) counts its trips in a Function variable of its own (initialized 0, never reset, so a nested loop's cap is over all
// of its trips in the invocation). Before the OpLoopMerge: load, add 1, store, compare with the cap (and for an OpBranchConditional, its new condition: the OpLoopMerge stays
// second to last). The header's branch then goes to the merge block once the cap is reached: OpBranch X becomes OpBranchConditional capped M X; OpBranchConditional c T M
// becomes (c && !capped) T M; c M F becomes (c || capped) M F (a branch's weights are dropped). A header that
// branches elsewhere (OpSwitch, or neither target the merge block) and a merge block with OpPhi are left as they are. Compute modules (a GLCompute entry point); with any (spv_loopcap_m), a graphics stage's too (DM_SPV_LOOPCAP_GFX).
// Self-contained (no libc) for dm/tools/tests/test_spv_loopcap.py.
#pragma once
#include <stddef.h>
#include <stdint.h>

#define SPV_LOOPCAP_N (1u << 16)        // header trips a loop may make in one invocation, by default
#define SPV_LOOPCAP_MAX 256             // loops capped in a module at most
#define SPV_LOOPCAP_EXTRA(nl) (32 + (size_t)(nl) * 32)   // words a rewrite adds at most: types and constants, then per loop a variable and up to 6 instructions (31 words for c ? T : M)

// Whether the module may have loops to cap: a GLCompute entry point (any: any entry point, a graphics stage's too) and an OpLoopMerge
static int spv_loopcap_wanted_m(const uint32_t *w, size_t n, int any) {
    if (n < 5 || w[0] != 0x07230203) return 0;
    int cs = 0;
    for (size_t i = 5; i < n; ) { uint32_t len = w[i] >> 16, op = w[i] & 0xffff; if (!len || i + len > n) return 0;
        if (op == 15 && len >= 3 && (any || w[i + 1] == 5)) cs = 1;
        if (op == 246) return cs;
        i += len; }
    return 0;
}

// The rewrite into o (cap words) → its length, 0 when nothing was capped or out was too small. s: scratch of 2 * bound words; lim: the trips (0: SPV_LOOPCAP_N). *nl: loops capped
// any: a graphics stage's module too (DM_SPV_LOOPCAP_GFX): a trip counter is a Function variable, as in a compute shader
static size_t spv_loopcap_m(const uint32_t *w, size_t n, uint32_t *s, uint32_t *o, size_t cap, uint32_t lim, int *nl, int any) {
    *nl = 0;
    if (!spv_loopcap_wanted_m(w, n, any)) return 0;
    uint32_t bound = w[3], *phi = s;   // phi[label]: the block begins with OpPhi; s[bound + label]: a capped header's variable
    for (uint32_t i = 0; i < 2 * bound; i++) s[i] = 0;
    uint32_t t_uint = 0, t_bool = 0, t_ptr = 0; size_t first_fn = 0;
    uint32_t cur = 0; int at_start = 0;
    for (size_t i = 5; i < n; ) { uint32_t len = w[i] >> 16, op = w[i] & 0xffff; if (!len || i + len > n) return 0;
        if (op == 21 && len == 4 && w[i + 2] == 32 && w[i + 3] == 0 && !t_uint) t_uint = w[i + 1];
        if (op == 20 && len == 2 && !t_bool) t_bool = w[i + 1];
        if (op == 54 && !first_fn) first_fn = i;
        if (op == 248) { cur = w[i + 1]; at_start = 1; }
        else if (op == 245 && at_start && cur < bound) phi[cur] = 1;
        else if (op != 8 && op != 317) at_start = 0;   // (OpLine, OpNoLine)
        i += len; }
    if (!first_fn) return 0;
    if (t_uint) for (size_t i = 5; i < first_fn; ) { uint32_t len = w[i] >> 16, op = w[i] & 0xffff;
        if (op == 32 && len == 4 && w[i + 2] == 7 && w[i + 3] == t_uint) { t_ptr = w[i + 1]; break; }
        i += len; }
    uint32_t next = bound, c0, c1, cn;
    size_t k = 0;
#define PUT(x) do { if (k >= cap) return 0; o[k++] = (x); } while (0)
    for (int q = 0; q < 5; q++) PUT(w[q]);
    // globals up to the first function, then the types and constants this needs
    for (size_t i = 5; i < first_fn; i++) PUT(w[i]);
    if (!t_uint) { t_uint = next++; PUT((4u << 16) | 21); PUT(t_uint); PUT(32); PUT(0); }
    if (!t_bool) { t_bool = next++; PUT((2u << 16) | 20); PUT(t_bool); }
    if (!t_ptr) { t_ptr = next++; PUT((4u << 16) | 32); PUT(t_ptr); PUT(7); PUT(t_uint); }
    c0 = next++; PUT((4u << 16) | 43); PUT(t_uint); PUT(c0); PUT(0);
    c1 = next++; PUT((4u << 16) | 43); PUT(t_uint); PUT(c1); PUT(1);
    cn = next++; PUT((4u << 16) | 43); PUT(t_uint); PUT(cn); PUT(lim ? lim : SPV_LOOPCAP_N);
    // the functions: per function, its loop headers' variables at the end of its first block's OpVariables
    size_t i = first_fn;
    while (i < n) {
        size_t f0 = i, fe = i;   // the function [f0, fe)
        while (fe < n && (w[fe] & 0xffff) != 56) fe += w[fe] >> 16;
        if (fe < n) fe += w[fe] >> 16;
        // the loops this function caps: header label → its variable (in s's second half, by label: lab[label] = var)
        uint32_t loops[SPV_LOOPCAP_MAX]; int nlf = 0;
        for (size_t j = f0; j < fe; ) { uint32_t len = w[j] >> 16, op = w[j] & 0xffff;
            if (op == 246 && len >= 4 && nlf < SPV_LOOPCAP_MAX && *nl + nlf < SPV_LOOPCAP_MAX) {
                uint32_t m = w[j + 1]; size_t t = j + len; uint32_t top = w[t] & 0xffff, tlen = w[t] >> 16;
                int ok = m < bound && !phi[m] && (top == 249 || (top == 250 && tlen >= 4 && (w[t + 2] == m || w[t + 3] == m) && w[t + 2] != w[t + 3]));
                if (ok) { uint32_t h = 0; for (size_t b = f0; b < j; ) { if ((w[b] & 0xffff) == 248) h = w[b + 1]; b += w[b] >> 16; }   // the header: the last label before it
                          if (h && h < bound) { loops[nlf++] = h; s[bound + h] = next++; } }
            }
            j += len; }
        int in_first = 0, vars_done = 0, labels = 0;
        for (size_t j = f0; j < fe; ) { uint32_t len = w[j] >> 16, op = w[j] & 0xffff;
            if (op == 248) { labels++; in_first = labels == 1; }
            if (in_first && !vars_done && labels == 1 && op != 248 && op != 59 && op != 8 && op != 317) {   // after the first block's OpVariables
                for (int q = 0; q < nlf; q++) { PUT((5u << 16) | 59); PUT(t_ptr); PUT(s[bound + loops[q]]); PUT(7); PUT(c0); }
                vars_done = 1; }
            if (op == 246) {   // a header: the count before its OpLoopMerge, its branch after
                uint32_t h = 0; for (size_t b = f0; b < j; ) { if ((w[b] & 0xffff) == 248) h = w[b + 1]; b += w[b] >> 16; }
                uint32_t var = h && h < bound ? s[bound + h] : 0;
                if (var) {
                    uint32_t a = next++, b2 = next++, cp = next++;
                    PUT((4u << 16) | 61); PUT(t_uint); PUT(a); PUT(var);
                    PUT((5u << 16) | 128); PUT(t_uint); PUT(b2); PUT(a); PUT(c1);
                    PUT((3u << 16) | 62); PUT(var); PUT(b2);
                    PUT((5u << 16) | 174); PUT(t_bool); PUT(cp); PUT(b2); PUT(cn);
                    uint32_t m = w[j + 1]; size_t t = j + len; uint32_t top = w[t] & 0xffff, tlen = w[t] >> 16, c2 = cp;
                    // a header's OpBranchConditional: its new condition here too, before the OpLoopMerge, which has to stay second to last in the block (it went after it before
                    // 11-23, which spirv-val refuses; Kirby Air Riders' capped runs were not affected: every header of its family ends in OpBranch)
                    if (top == 250 && w[t + 3] == m) { uint32_t nc = next++; c2 = next++;   // c ? T : M → (c && !capped) ? T : M
                        PUT((4u << 16) | 168); PUT(t_bool); PUT(nc); PUT(cp);
                        PUT((5u << 16) | 167); PUT(t_bool); PUT(c2); PUT(w[t + 1]); PUT(nc); }
                    else if (top == 250) { c2 = next++;   // c ? M : F → (c || capped) ? M : F
                        PUT((5u << 16) | 166); PUT(t_bool); PUT(c2); PUT(w[t + 1]); PUT(cp); }
                    for (uint32_t q = 0; q < len; q++) PUT(w[j + q]);   // the OpLoopMerge
                    if (top == 249) { PUT((4u << 16) | 250); PUT(cp); PUT(m); PUT(w[t + 1]); }
                    else if (w[t + 3] == m) { PUT((4u << 16) | 250); PUT(c2); PUT(w[t + 2]); PUT(m); }
                    else { PUT((4u << 16) | 250); PUT(c2); PUT(m); PUT(w[t + 3]); }
                    (*nl)++;
                    j = t + tlen; continue;
                }
            }
            for (uint32_t q = 0; q < len; q++) PUT(w[j + q]);
            j += len; }
        i = fe;
    }
#undef PUT
    if (!*nl) return 0;
    o[3] = next;
    return k;
}
static size_t spv_loopcap(const uint32_t *w, size_t n, uint32_t *s, uint32_t *o, size_t cap, uint32_t lim, int *nl) { return spv_loopcap_m(w, n, s, o, cap, lim, nl, 0); }
