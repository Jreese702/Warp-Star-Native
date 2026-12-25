// The translator's 16-bit stores to a storage buffer made one 16-bit store, on a GPU with 16-bit storage access. NVN's STG.U16 / STG.S16 to a buffer the translator
// tracked becomes StorageKind.GlobalMemoryU16 / S16, and Ryujinx's GlobalToStorage (GenerateAtomicCasLoop) writes it as a compare-and-swap loop on the 32-bit word that
// holds the half: load the word, OpBitFieldInsert the value at (address & 3) * 8 with count 16, OpAtomicCompareExchange, again while another invocation changed the
// word in between. Invocations that write the two halves of a word, or neighbouring words of one cache line, retry each other's compare-and-swaps. Kirby Air Riders'
// full-screen tile pass d8d294963dce6750 (16x16 workgroups, 120x68 of them) makes 48 such stores an invocation through one helper (DebugMode locals): 74-93 ms of a
// 105 ms GPU frame on an AYN Thor (Adreno 740, Turnip), and the scene at 60 fps with a GPU time of about 3.7 ms with the dispatch skipped. Here each loop of exactly that
// form gets, in place of its compare-and-swap, an OpStore of OpUConvert(value) to the 16-bit uint at index word * 2 + (offset >> 4) of a 16-bit view of the same buffer
// (a variable of the same storage class, Block / BufferBlock and descriptor set and binding, both decorated Aliased), and the compare-and-swap's result becomes its
// comparator (OpCopyObject), so the loop's test (the result against the word it loaded) fails and it runs once: the write a first compare-and-swap that succeeds makes,
// the other half of the word untouched. The loop's own load and insert are left for the driver to drop. A loop is taken only when its compare-and-swap's value comes
// from that insert (through bitcasts and once-stored Function locals), the insert's count is the constant 16, its base and the comparator are one load of the same
// word (a chain on the same variable with the same indices, as roots), and the loop's back edge is taken on that test alone; anything else is left as translated.
// The write's half is offset >> 4: a 16-bit store's address is even (NVN faults on a misaligned one), so the offset is 0 or 16. The view's capability is
// StorageBuffer16BitAccess (4433, the same enum as StorageUniformBufferBlock16: it covers a BufferBlock in the Uniform class, as the translator declares these buffers in
// SPIR-V 1.3, and a Block in StorageBuffer), which Vulkan's storageBuffer16BitAccess allows; OpUConvert to 16 bits takes Int16 (shaderInt16). 8-bit stores (count 8)
// are left: 8-bit storage has no capability for the Uniform class (StorageBuffer8BitAccess is the StorageBuffer class's alone). Self-contained (no libc) for
// dm/tools/tests/test_spv_u16.py.
#pragma once
#include <stddef.h>
#include <stdint.h>

enum { SPV_U16_FORM = 1, SPV_U16_ROOM = 2 };   // why a module was left: none of its compare-and-swap loops in the form; out too small
#define SPV_U16_MAX 64   // stores rewritten at most in one module (S below stays under the 4 KB a frame may take without a stack probe)
#define SPV_U16_VARS 8    // buffers given a 16-bit view at most
#define SPV_U16_EXTRA(ns, nv) (64 + (size_t)(nv) * 24 + (size_t)(ns) * 24)   // words a rewrite adds at most: capabilities, the extension, the view's types, decorations and
                                                                            // constants, each view's variable and decorations (and entry point slot), each store's 23

// Whether the module may have such loops: a compare-and-swap, a bit-field insert and a loop
static int spv_u16_wanted(const uint32_t *w, size_t n) {
    if (n < 5 || w[0] != 0x07230203) return 0;
    int cas = 0, bfi = 0, loop = 0;
    for (size_t i = 5; i < n; ) { uint32_t len = w[i] >> 16, op = w[i] & 0xffff; if (!len || i + len > n) return 0;
        if (op == 230) cas = 1; if (op == 201) bfi = 1; if (op == 246) loop = 1; i += len; }
    return cas && bfi && loop;
}

// The module rewritten into o (cap words) → its length; 0 when nothing is done (*why says why: 0 no compare-and-swap, else SPV_U16_*). *ns: the stores rewritten.
// sc: 3 * bound words of scratch
static size_t spv_u16(const uint32_t *w, size_t n, uint32_t *sc, uint32_t *o, size_t cap, int *ns, int *why) {
    *why = 0; *ns = 0;
    if (n < 5 || w[0] != 0x07230203 || w[1] < 0x10000) return 0;
    uint32_t bound = w[3], *def = sc, *stv = sc + bound, *cls = sc + 2 * (size_t)bound;   // def: each result's word; stv: a Function variable's one store's value (~0: more);
    for (size_t i = 0; i < 3 * (size_t)bound; i++) sc[i] = 0;                               // cls: a variable's storage class + 1
    size_t i_fn = 0, i_cap = 0, i_ext = 0, i_ann = 0, i_ty = 0;
    uint32_t uty = 0, u16 = 0; int has16 = 0, hasi16 = 0, hasext = 0;
    for (size_t i = 5; i < n; ) { uint32_t len = w[i] >> 16, op = w[i] & 0xffff; const uint32_t *x = w + i; if (!len || i + len > n) return 0;
        if (op == 17 && len == 2) { if (!i_cap) i_cap = i; if (x[1] == 4433) has16 = 1; if (x[1] == 22) hasi16 = 1; }
        if (op != 17 && !i_ext) i_ext = i;   // the extensions come right after the capabilities
        if (op == 10 && len == 7 && x[1] == 0x5f565053 && x[2] == 0x5f52484b && x[3] == 0x69623631 && x[4] == 0x74735f74 && x[5] == 0x6761726f && x[6] == 0x65) hasext = 1;   // "SPV_KHR_16bit_storage"
        if ((op == 71 || op == 72 || op == 73 || op == 74 || op == 75 || op == 332) && !i_ann) i_ann = i;
        if (op >= 19 && op <= 39 && !i_ty) i_ty = i;
        if (op == 54 && !i_fn) i_fn = i;
        if (op == 21 && len == 4 && x[2] == 32 && x[3] == 0 && !uty) uty = x[1];
        if (op == 21 && len == 4 && x[2] == 16 && x[3] == 0 && !u16) u16 = x[1];
        if (op >= 19 && op <= 39 && len >= 2 && x[1] < bound) def[x[1]] = (uint32_t)i;
        else if (len >= 3 && x[2] < bound && ((op >= 41 && op <= 46) || op == 54 || op == 55 || op == 57 || op == 59 || op == 61 || op == 65 || op == 66 || (op >= 77 && op <= 83) ||
                 (op >= 109 && op <= 202) || (op >= 227 && op <= 242) || op == 245 || (op >= 333 && op <= 366))) def[x[2]] = (uint32_t)i;   // the instructions with a result type and id
        if (op == 59 && len >= 4 && x[2] < bound) cls[x[2]] = x[3] + 1;
        if (op == 62 && len >= 3 && x[1] < bound) stv[x[1]] = stv[x[1]] ? ~0u : x[2];
        i += len; }
    if (!i_fn || !uty || !i_cap || !i_ty) return 0;
    if (!i_ann) i_ann = i_ty;
    #define U16_OP(id) ((id) < bound && def[id] ? w[def[id]] & 0xffff : 0)
    #define U16_ROOT(v0, out) do { uint32_t v_ = (v0); for (int k_ = 0; k_ < 16 && v_ < bound; k_++) { uint32_t o_ = U16_OP(v_); \
        if (o_ == 124 || o_ == 83) { v_ = w[def[v_] + 3]; continue; } \
        if (o_ == 61 && w[def[v_] + 3] < bound && cls[w[def[v_] + 3]] == 7 + 1 && stv[w[def[v_] + 3]] && stv[w[def[v_] + 3]] != ~0u) { v_ = stv[w[def[v_] + 3]]; continue; } break; } (out) = v_; } while (0)
    // a 32-bit integer type; a constant's value (~0u: not a 32-bit integer constant)
    #define U16_I32(t) ((t) < bound && U16_OP(t) == 21 && w[def[t] + 2] == 32)
    #define U16_CV(id) (U16_OP(id) == 43 && (w[def[id]] >> 16) == 4 && U16_I32(w[def[id] + 1]) ? w[def[id] + 3] : ~0u)
    // a decoration of id: its word (0: none)
    #define U16_DEC(id, d, out) do { (out) = 0; for (size_t j_ = i_ann; j_ < i_fn && !(out); j_ += w[j_] >> 16) if ((w[j_] & 0xffff) == 71 && (w[j_] >> 16) >= 3 && w[j_ + 1] == (id) && w[j_ + 2] == (d)) (out) = j_; } while (0)
    struct { uint32_t cas, v, idx, i0, ins, off, a, b, h, pc; } S[SPV_U16_MAX];   // cas: the compare-and-swap's word; v: the view's slot; idx, i0: the word's chain indices; ins, off: the insert's value and offset; a, b, h, pc: the new ids of word << 1, offset >> 4, the half and its chain
    struct { uint32_t var, cls, blk, view; } V[SPV_U16_VARS];   // a buffer: its variable, storage class, Block (2) or BufferBlock (3), its view's variable
    int nsx = 0, nv = 0, seen = 0;
    for (size_t i = i_fn; i < n; i += w[i] >> 16) {
        if ((w[i] & 0xffff) != 230 || (w[i] >> 16) != 9) continue;   // OpAtomicCompareExchange type result pointer scope eq neq value comparator
        seen = 1;
        if (nsx == SPV_U16_MAX) break;
        const uint32_t *x = w + i;
        if (!U16_I32(x[1])) continue;
        // the word: a chain var[i0][idx] on a buffer whose block is one runtime array of 32-bit words (stride 4) in the Uniform (BufferBlock) or StorageBuffer (Block) class
        uint32_t p = x[3]; if ((U16_OP(p) != 65 && U16_OP(p) != 66) || (w[def[p]] >> 16) != 6) continue;
        const uint32_t *ac = w + def[p]; uint32_t var = ac[3], i0 = ac[4], idx = ac[5];
        if (var >= bound || U16_OP(var) != 59 || def[var] > i_fn || (cls[var] != 2 + 1 && cls[var] != 12 + 1) || U16_CV(i0) != 0) continue;
        uint32_t pt = w[def[var] + 1]; if (U16_OP(pt) != 32) continue;
        uint32_t st = w[def[pt] + 3]; if (U16_OP(st) != 30 || (w[def[st]] >> 16) != 3) continue;
        uint32_t ra = w[def[st] + 2]; if (U16_OP(ra) != 29 || !U16_I32(w[def[ra] + 2])) continue;
        size_t dj; U16_DEC(ra, 6, dj); if (!dj || w[dj + 3] != 4) continue;
        uint32_t blk = 0; { size_t d2, d3; U16_DEC(st, 2, d2); U16_DEC(st, 3, d3); blk = d3 ? 3 : d2 ? 2 : 0; }
        if (!blk || (cls[var] == 2 + 1) != (blk == 3)) continue;   // a Uniform Block is a constant buffer
        { size_t d; U16_DEC(var, 24, d); if (d) continue; }   // NonWritable
        if (U16_OP(idx) == 0 || !U16_I32(w[def[idx] + 1])) continue;
        // the new value: an insert of 16 bits into the word as loaded; the comparator that same load
        uint32_t nv0, cmp; U16_ROOT(x[7], nv0); U16_ROOT(x[8], cmp);
        if (U16_OP(nv0) != 201 || (w[def[nv0]] >> 16) != 7) continue;
        const uint32_t *bf = w + def[nv0]; uint32_t base, cnt; U16_ROOT(bf[3], base); U16_ROOT(bf[6], cnt);
        if (U16_CV(cnt) != 16 || base != cmp || U16_OP(cmp) != 61) continue;
        if (!U16_I32(bf[1]) || U16_OP(bf[4]) == 0 || !U16_I32(w[def[bf[4]] + 1]) || U16_OP(bf[5]) == 0 || !U16_I32(w[def[bf[5]] + 1])) continue;
        { int lab = 0; for (size_t j = def[nv0]; j < i; j += w[j] >> 16) if ((w[j] & 0xffff) == 248) lab = 1; if (lab || def[nv0] > i) continue; }   // the insert in the compare-and-swap's block
        uint32_t lp = w[def[cmp] + 3]; if ((U16_OP(lp) != 65 && U16_OP(lp) != 66) || (w[def[lp]] >> 16) != 6) continue;
        { const uint32_t *lc = w + def[lp]; uint32_t r1, r2, r3, r4; U16_ROOT(lc[4], r1); U16_ROOT(i0, r2); U16_ROOT(lc[5], r3); U16_ROOT(idx, r4);
          if (lc[3] != var || r1 != r2 || r3 != r4) continue; }
        // the loop: the nearest OpLoopMerge before it in this function, its merge after it with no other loop between, the word's load in it
        size_t lm = 0; for (size_t j = i_fn; j < i; j += w[j] >> 16) { uint32_t op = w[j] & 0xffff; if (op == 54) lm = 0; if (op == 246) lm = j; }
        if (!lm || (w[lm - 2] & 0xffff) != 248 || def[cmp] < lm) continue;
        uint32_t hd = w[lm - 1], m = w[lm + 1];
        size_t mlab = 0; for (size_t j = i; j < n && !mlab; j += w[j] >> 16) { uint32_t op = w[j] & 0xffff; if (op == 246 || op == 56) break; if (op == 248 && w[j + 1] == m) mlab = j; }
        if (!mlab) continue;
        // its back edge: the one branch to the header, conditional on the compare-and-swap's result against the comparator (INotEqual → header, or IEqual → merge)
        int nbe = 0, okbe = 0, other = 0;
        for (size_t j = lm; j < mlab; j += w[j] >> 16) { uint32_t op = w[j] & 0xffff;
            if (op == 230 && j != i) other = 1;
            if (op == 249 && w[j + 1] == hd) nbe++;
            if (op == 250 && (w[j + 2] == hd || w[j + 3] == hd)) { nbe++;
                uint32_t c; U16_ROOT(w[j + 1], c); uint32_t cop = U16_OP(c);
                int ne = cop == 171 && w[j + 2] == hd && w[j + 3] == m, eq = cop == 170 && w[j + 2] == m && w[j + 3] == hd;
                if (ne || eq) { uint32_t r1, r2; U16_ROOT(w[def[c] + 3], r1); U16_ROOT(w[def[c] + 4], r2);
                    if ((r1 == x[2] && r2 == cmp) || (r2 == x[2] && r1 == cmp)) okbe = 1; } } }
        if (nbe != 1 || !okbe || other) continue;
        int v = 0; while (v < nv && V[v].var != var) v++;
        if (v == nv) { if (nv == SPV_U16_VARS || (nv && (V[0].cls != cls[var] - 1 || V[0].blk != blk))) continue;   // one view type: every buffer of the first one's class
            V[nv].var = var; V[nv].cls = cls[var] - 1; V[nv].blk = blk; nv++; }
        S[nsx].cas = (uint32_t)i; S[nsx].v = (uint32_t)v; S[nsx].idx = idx; S[nsx].i0 = i0; S[nsx].ins = bf[4]; S[nsx].off = bf[5]; nsx++;
    }
    if (!nsx) { *why = seen ? SPV_U16_FORM : 0; return 0; }
    if (cap < n + SPV_U16_EXTRA(nsx, nv)) { *why = SPV_U16_ROOM; return 0; }
    // the new ids: the 16-bit type (the module's, else new), its runtime array, the view's block and its pointers, the shift constants, each view, each store's values
    uint32_t nb_ = bound, sc_ = V[0].cls;
    int new16 = !u16; if (new16) u16 = nb_++;
    uint32_t ra16 = nb_++, st16 = nb_++, pst = nb_++, pu = 0, c1 = 0, c4 = 0;
    if (!new16) for (size_t i = i_ty; i < i_fn && !pu; i += w[i] >> 16) if ((w[i] & 0xffff) == 32 && (w[i] >> 16) == 4 && w[i + 2] == sc_ && w[i + 3] == u16) pu = w[i + 1];
    if (!pu) pu = nb_++;
    for (size_t i = i_ty; i < i_fn; i += w[i] >> 16) if ((w[i] & 0xffff) == 43 && (w[i] >> 16) == 4 && w[i + 1] == uty) { if (w[i + 3] == 1 && !c1) c1 = w[i + 2]; if (w[i + 3] == 4 && !c4) c4 = w[i + 2]; }
    int nc1 = !c1, nc4 = !c4; if (nc1) c1 = nb_++; if (nc4) c4 = nb_++;
    for (int q = 0; q < nv; q++) V[q].view = nb_++;
    for (int q = 0; q < nsx; q++) { S[q].a = nb_++; S[q].b = nb_++; S[q].h = nb_++; S[q].pc = nb_++; }
    uint32_t v16base = nb_; nb_ += (uint32_t)nsx;   // each store's 16-bit value
    size_t k = 0;
    for (int q = 0; q < 5; q++) o[k++] = w[q];
    for (size_t i = 5; i < n; ) { uint32_t len = w[i] >> 16, op = w[i] & 0xffff; const uint32_t *x = w + i;
        if (i == i_cap) { if (!has16) { o[k++] = 2u << 16 | 17; o[k++] = 4433; } if (!hasi16) { o[k++] = 2u << 16 | 17; o[k++] = 22; } }
        if (i == i_ext && !hasext) { o[k++] = 7u << 16 | 10; o[k++] = 0x5f565053; o[k++] = 0x5f52484b; o[k++] = 0x69623631; o[k++] = 0x74735f74; o[k++] = 0x6761726f; o[k++] = 0x65; }
        if (i == i_ann) {   // the view's decorations: the array's stride, the block, the member's offset; each view as its buffer (but Restrict), both Aliased
            o[k++] = 4u << 16 | 71; o[k++] = ra16; o[k++] = 6; o[k++] = 2;
            o[k++] = 3u << 16 | 71; o[k++] = st16; o[k++] = V[0].blk;
            o[k++] = 5u << 16 | 72; o[k++] = st16; o[k++] = 0; o[k++] = 35; o[k++] = 0;
            for (int q = 0; q < nv; q++) { size_t al; U16_DEC(V[q].var, 20, al);
                if (!al) { o[k++] = 3u << 16 | 71; o[k++] = V[q].var; o[k++] = 20; }
                o[k++] = 3u << 16 | 71; o[k++] = V[q].view; o[k++] = 20; }
        }
        if (i == i_fn) {   // the view's types, the constants and the views
            if (new16) { o[k++] = 4u << 16 | 21; o[k++] = u16; o[k++] = 16; o[k++] = 0; }
            o[k++] = 3u << 16 | 29; o[k++] = ra16; o[k++] = u16;
            o[k++] = 3u << 16 | 30; o[k++] = st16; o[k++] = ra16;
            o[k++] = 4u << 16 | 32; o[k++] = pst; o[k++] = sc_; o[k++] = st16;
            if (pu >= bound) { o[k++] = 4u << 16 | 32; o[k++] = pu; o[k++] = sc_; o[k++] = u16; }
            if (nc1) { o[k++] = 4u << 16 | 43; o[k++] = uty; o[k++] = c1; o[k++] = 1; }
            if (nc4) { o[k++] = 4u << 16 | 43; o[k++] = uty; o[k++] = c4; o[k++] = 4; }
            for (int q = 0; q < nv; q++) { o[k++] = 4u << 16 | 59; o[k++] = pst; o[k++] = V[q].view; o[k++] = sc_; }
        }
        if (op == 71 && len >= 3 && i < i_fn && x[2] != 19 && x[2] != 20) {   // a buffer's own decoration (but Restrict and Aliased), copied to its view
            int q = 0; while (q < nv && V[q].var != x[1]) q++;
            if (q < nv) { for (uint32_t j = 0; j < len; j++) o[k + j] = x[j]; o[k + 1] = V[q].view; k += len; }
        }
        if (op == 71 && len == 3 && x[2] == 19) { int q = 0; while (q < nv && V[q].var != x[1]) q++; if (q < nv) { i += len; continue; } }   // Restrict: not with Aliased
        if (op == 15 && w[1] >= 0x10400) {   // SPIR-V 1.4: the entry point's interface lists every global it uses, so the views too
            for (uint32_t j = 0; j < len; j++) o[k + j] = x[j];
            uint32_t ln = len; for (int q = 0; q < nv; q++) { int in = 0; for (uint32_t j = 3; j < len; j++) if (x[j] == V[q].var) in = 1; if (in) o[k + ln++] = V[q].view; }
            o[k] = ln << 16 | 15; k += ln; i += len; continue;
        }
        int s = -1; if (op == 230) for (int q = 0; q < nsx && s < 0; q++) if (S[q].cas == i) s = q;
        if (s >= 0) {   // the store of the low 16 bits to half word * 2 + (offset >> 4); the compare-and-swap's result its comparator, so the loop ends
            uint32_t ity = w[def[S[s].idx] + 1], oty = w[def[S[s].off] + 1], v16 = v16base + (uint32_t)s;
            o[k++] = 5u << 16 | 196; o[k++] = ity; o[k++] = S[s].a; o[k++] = S[s].idx; o[k++] = c1;   // OpShiftLeftLogical
            o[k++] = 5u << 16 | 194; o[k++] = oty; o[k++] = S[s].b; o[k++] = S[s].off; o[k++] = c4;   // OpShiftRightLogical
            o[k++] = 5u << 16 | 128; o[k++] = ity; o[k++] = S[s].h; o[k++] = S[s].a; o[k++] = S[s].b;   // OpIAdd
            o[k++] = 6u << 16 | 65; o[k++] = pu; o[k++] = S[s].pc; o[k++] = V[S[s].v].view; o[k++] = S[s].i0; o[k++] = S[s].h;
            o[k++] = 4u << 16 | 113; o[k++] = u16; o[k++] = v16; o[k++] = S[s].ins;   // OpUConvert
            o[k++] = 3u << 16 | 62; o[k++] = S[s].pc; o[k++] = v16;
            o[k++] = 4u << 16 | 83; o[k++] = x[1]; o[k++] = x[2]; o[k++] = x[8];   // OpCopyObject result = comparator
            i += len; continue;
        }
        for (uint32_t q = 0; q < len; q++) o[k + q] = x[q];
        k += len; i += len;
    }
    #undef U16_DEC
    #undef U16_CV
    #undef U16_I32
    #undef U16_ROOT
    #undef U16_OP
    o[3] = nb_; *ns = nsx;
    return k;
}
