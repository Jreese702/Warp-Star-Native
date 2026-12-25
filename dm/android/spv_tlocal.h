// A compute shader's shared memory used as one private slot per invocation, made a Private array. NVIDIA's compilers spill or stage per-thread arrays into shared
// memory when they see fit, and the translator keeps them there: Kirby Air Riders' dc18d866b6690050 (LocalSize 64x4, about 516 dispatches of 30-666 workgroups in
// a heavy frame, 1-6 ms each, ~180 ms of GPU on an AYN Thor: Adreno 740, Turnip) declares one Workgroup uint[4864], 19 words for each of its 256 invocations
// (19,456 bytes), and every one of its 42 accesses is at ((lid.y * 64 + lid.x) * 76 + off) >> 2 with a constant off of 0 to 72: the invocation's own 76-byte slot.
// No other invocation reads it and there is no barrier, but the workgroup's 19 KB of shared memory bound how many of them an Adreno keeps resident. Here a
// Workgroup array whose every use is an OpAccessChain with one index of the form S * (local invocation index) + k (S the slot's words, 0 <= k < S constant;
// evaluated through bitcasts, OpCopyObject, once-stored Function locals, IAdd / ISub / IMul / shifts by constants, the LocalInvocationId's components and
// LocalInvocationIndex), loaded from and stored to only (no atomic, no copy, no call), in a module with no barrier, becomes a Private array of S words, each
// chain indexing k into it, and the Workgroup variable is dropped (its names and decorations too, its interface slot the Private one's in SPIR-V 1.4). The slots
// must fit the array (S * invocations <= its length). A dimension of size 1 may have any coefficient. Anything else (a dynamic offset, another invocation's slot, a
// barrier) leaves the module as it is. Self-contained (no libc) for dm/tools/tests/test_spv_tlocal.py.
#pragma once
#include <stddef.h>
#include <stdint.h>

enum { SPV_TLOCAL_FORM = 1, SPV_TLOCAL_BARRIER = 2, SPV_TLOCAL_USE = 3, SPV_TLOCAL_ROOM = 4 };   // why a module was left: an access not in the form; a barrier; another use; out too small
#define SPV_TLOCAL_VARS 8      // Workgroup arrays taken at most
#define SPV_TLOCAL_SMAX 256u   // slot words at most
#define SPV_TLOCAL_EXTRA(nv, s) (16 + (size_t)(nv) * (24 + 4 * (size_t)(s)))   // words a rewrite adds at most: each array's length constant, types, variable, k constants

// Whether the module may have such arrays: a compute entry point and a Workgroup variable
static int spv_tlocal_wanted(const uint32_t *w, size_t n) {
    if (n < 5 || w[0] != 0x07230203) return 0;
    int cs = 0, wg = 0;
    for (size_t i = 5; i < n; ) { uint32_t len = w[i] >> 16, op = w[i] & 0xffff; if (!len || i + len > n) return 0;
        if (op == 15 && len >= 3) { if (w[i + 1] != 5) return 0; cs = 1; }
        if (op == 59 && len >= 4 && w[i + 3] == 4) wg = 1;
        if (op == 54) break;
        i += len; }
    return cs && wg;
}

typedef struct { int64_t c[3], k; } spv_tl_aff;   // an affine form: c[0..2] times the LocalInvocationId's components, plus k

// v's affine form into *r → 1, 0 when it isn't one. *steps bounds the work
static int spv_tl_ev(const uint32_t *w, const uint32_t *def, const uint32_t *stv, const uint32_t *cls, uint32_t bound, uint32_t lid, uint32_t lix, const uint32_t *ls,
                     uint32_t v, int depth, int *steps, spv_tl_aff *r) {
    if (depth > 64 || --*steps < 0 || v >= bound || !def[v]) return 0;
    const uint32_t *x = w + def[v]; uint32_t op = x[0] & 0xffff, len = x[0] >> 16;
    for (int q = 0; q < 3; q++) r->c[q] = 0; r->k = 0;
    if (op == 43 && len == 4) {   // a 32-bit integer constant (its type's signedness)
        uint32_t t = x[1]; if (t >= bound || !def[t] || (w[def[t]] & 0xffff) != 21 || w[def[t] + 2] != 32) return 0;
        r->k = w[def[t] + 3] ? (int64_t)(int32_t)x[3] : (int64_t)x[3]; return 1; }
    if ((op == 124 || op == 83) && len == 4) return spv_tl_ev(w, def, stv, cls, bound, lid, lix, ls, x[3], depth + 1, steps, r);   // OpBitcast, OpCopyObject
    if (op == 61 && len >= 4) {   // OpLoad: a once-stored Function local, a component of the LocalInvocationId, the LocalInvocationIndex
        uint32_t p = x[3]; if (p >= bound) return 0;
        if (cls[p] == 7 + 1) return stv[p] && stv[p] != ~0u && spv_tl_ev(w, def, stv, cls, bound, lid, lix, ls, stv[p], depth + 1, steps, r);
        if (p == lix && lix) { r->c[0] = 1; r->c[1] = ls[0]; r->c[2] = (int64_t)ls[0] * ls[1]; return 1; }
        if (def[p] && ((w[def[p]] & 0xffff) == 65 || (w[def[p]] & 0xffff) == 66) && (w[def[p]] >> 16) == 5 && w[def[p] + 3] == lid && lid) {
            spv_tl_aff a; if (!spv_tl_ev(w, def, stv, cls, bound, lid, lix, ls, w[def[p] + 4], depth + 1, steps, &a) || a.c[0] || a.c[1] || a.c[2] || a.k < 0 || a.k > 2) return 0;
            r->c[a.k] = 1; return 1; }
        return 0; }
    if (op == 81 && len == 5) {   // OpCompositeExtract of the LocalInvocationId loaded whole
        uint32_t s = x[3]; if (s >= bound || !def[s] || (w[def[s]] & 0xffff) != 61 || w[def[s] + 3] != lid || !lid || x[4] > 2) return 0;
        r->c[x[4]] = 1; return 1; }
    if ((op == 128 || op == 130 || op == 132 || op == 194 || op == 195 || op == 196) && len == 5) {   // IAdd, ISub, IMul, shifts right (logical, arithmetic) and left
        spv_tl_aff a, b;
        if (!spv_tl_ev(w, def, stv, cls, bound, lid, lix, ls, x[3], depth + 1, steps, &a) || !spv_tl_ev(w, def, stv, cls, bound, lid, lix, ls, x[4], depth + 1, steps, &b)) return 0;
        int bc = !b.c[0] && !b.c[1] && !b.c[2], ac = !a.c[0] && !a.c[1] && !a.c[2];
        if (op == 128 || op == 130) { int64_t s = op == 130 ? -1 : 1; for (int q = 0; q < 3; q++) r->c[q] = a.c[q] + s * b.c[q]; r->k = a.k + s * b.k; return 1; }
        if (op == 132) { if (!bc && !ac) return 0; spv_tl_aff m = bc ? a : b; int64_t f = bc ? b.k : a.k; for (int q = 0; q < 3; q++) r->c[q] = m.c[q] * f; r->k = m.k * f; return 1; }
        if (!bc || b.k < 0 || b.k > 16) return 0;
        if (op == 196) { for (int q = 0; q < 3; q++) r->c[q] = a.c[q] << b.k; r->k = a.k << b.k; return 1; }
        // a shift right of a form whose invocation terms are multiples of 2^b and whose constant is not negative (every value then is): exact on each term
        for (int q = 0; q < 3; q++) { if (a.c[q] < 0 || (a.c[q] & ((1ll << b.k) - 1))) return 0; r->c[q] = a.c[q] >> b.k; }
        if (a.k < 0) return 0; r->k = a.k >> b.k; return 1; }
    return 0;
}

// The module rewritten into o (cap words) → its length; 0 when nothing is done (*why says why: 0 no Workgroup variable, else SPV_TLOCAL_*). *nacc: the accesses
// rewritten, *slot: the first array's slot words. sc: 3 * bound words of scratch
static size_t spv_tlocal(const uint32_t *w, size_t n, uint32_t *sc, uint32_t *o, size_t cap, int *nacc, uint32_t *slot, int *why) {
    *why = 0; *nacc = 0; *slot = 0;
    if (n < 5 || w[0] != 0x07230203) return 0;
    uint32_t bound = w[3], *def = sc, *stv = sc + bound, *cls = sc + 2 * (size_t)bound;   // def: each result's word; stv: a Function variable's one store's value (~0: more); cls: a variable's class + 1
    for (size_t i = 0; i < 3 * (size_t)bound; i++) sc[i] = 0;
    size_t i_fn = 0; uint32_t lid = 0, lix = 0, ls[3] = {0, 0, 0}, uty = 0; int barrier = 0, neps = 0;
    for (size_t i = 5; i < n; ) { uint32_t len = w[i] >> 16, op = w[i] & 0xffff; const uint32_t *x = w + i; if (!len || i + len > n) return 0;
        if (op == 54 && !i_fn) i_fn = i;
        if (op == 15 && len >= 3) { neps++; if (x[1] != 5) return 0; }
        if (op == 16 && len == 6 && x[2] == 17) { ls[0] = x[3]; ls[1] = x[4]; ls[2] = x[5]; }   // OpExecutionMode LocalSize
        if (op == 71 && len == 4 && x[2] == 11) { if (x[3] == 27) lid = x[1]; if (x[3] == 29) lix = x[1]; }   // BuiltIn LocalInvocationId, LocalInvocationIndex
        if (op == 224 || op == 225) barrier = 1;   // OpControlBarrier, OpMemoryBarrier
        if (op == 21 && len == 4 && x[2] == 32 && x[3] == 0 && !uty) uty = x[1];
        if (op >= 19 && op <= 39 && len >= 2 && x[1] < bound) def[x[1]] = (uint32_t)i;
        else if (len >= 3 && x[2] < bound && ((op >= 41 && op <= 46) || op == 54 || op == 55 || op == 57 || op == 59 || op == 61 || op == 65 || op == 66 || (op >= 77 && op <= 83) ||
                 (op >= 109 && op <= 202) || (op >= 227 && op <= 242) || op == 245 || (op >= 333 && op <= 366))) def[x[2]] = (uint32_t)i;
        if (op == 59 && len >= 4 && x[2] < bound) cls[x[2]] = x[3] + 1;
        if (op == 62 && len >= 3 && x[1] < bound) stv[x[1]] = stv[x[1]] ? ~0u : x[2];
        i += len; }
    if (!i_fn || neps != 1 || !ls[0] || !uty) return 0;
    // the Workgroup arrays: a pointer to an OpTypeArray of a constant length
    struct { uint32_t var, et, len, s, pe, pa, at, lc, kc, pv; } V[SPV_TLOCAL_VARS]; int nv = 0;
    for (size_t i = 5; i < i_fn; i += w[i] >> 16) {
        if ((w[i] & 0xffff) != 59 || (w[i] >> 16) < 4 || w[i + 3] != 4) continue;
        uint32_t pt = w[i + 1], var = w[i + 2]; if (pt >= bound || !def[pt] || (w[def[pt]] & 0xffff) != 32) { *why = SPV_TLOCAL_FORM; return 0; }
        uint32_t at = w[def[pt] + 3]; if (at >= bound || !def[at] || (w[def[at]] & 0xffff) != 28) { *why = SPV_TLOCAL_FORM; return 0; }
        uint32_t lc = w[def[at] + 3]; if (lc >= bound || !def[lc] || (w[def[lc]] & 0xffff) != 43 || (w[def[lc]] >> 16) != 4) { *why = SPV_TLOCAL_FORM; return 0; }
        if (nv == SPV_TLOCAL_VARS) { *why = SPV_TLOCAL_FORM; return 0; }
        V[nv].var = var; V[nv].et = w[def[at] + 2]; V[nv].len = w[def[lc] + 3]; V[nv].s = 0; nv++;
    }
    if (!nv) return 0;
    if (barrier) { *why = SPV_TLOCAL_BARRIER; return 0; }
    uint64_t inv = (uint64_t)ls[0] * ls[1] * ls[2];
    // every use of each: an access chain whose index is the form, its result only loaded from and stored to
    int nacc_ = 0;
    for (size_t i = i_fn; i < n; i += w[i] >> 16) {
        uint32_t len = w[i] >> 16, op = w[i] & 0xffff; const uint32_t *x = w + i;
        for (int q = 0; q < nv; q++) for (uint32_t j = 1; j < len; j++) if (x[j] == V[q].var) {
            if (!((op == 65 || op == 66) && j == 3 && len == 5)) { *why = SPV_TLOCAL_USE; return 0; }
            spv_tl_aff a; int steps = 4096;
            if (!spv_tl_ev(w, def, stv, cls, bound, lid, lix, ls, x[4], 0, &steps, &a)) { *why = SPV_TLOCAL_FORM; return 0; }
            int64_t s = a.c[0];   // the slot's words: the x coefficient (a dimension of size 1 may have any)
            if (ls[0] < 2 || s <= 0 || s > SPV_TLOCAL_SMAX || (ls[1] > 1 && a.c[1] != s * ls[0]) || (ls[2] > 1 && a.c[2] != s * ls[0] * ls[1]) || a.k < 0 || a.k >= s ||
                (V[q].s && V[q].s != (uint32_t)s) || (uint64_t)s * inv > V[q].len) { *why = SPV_TLOCAL_FORM; return 0; }
            V[q].s = (uint32_t)s; nacc_++;
            uint32_t r = x[2];   // the chain's uses: loads and stores through it
            for (size_t j2 = i_fn; j2 < n; j2 += w[j2] >> 16) { uint32_t l2 = w[j2] >> 16, o2 = w[j2] & 0xffff;
                for (uint32_t t = 1; t < l2; t++) if (w[j2 + t] == r && !((o2 == 61 && t == 3) || (o2 == 62 && t == 1)) && j2 != i) { *why = SPV_TLOCAL_USE; return 0; } }
        }
    }
    for (int q = 0; q < nv; q++) if (!V[q].s) { *why = SPV_TLOCAL_USE; return 0; }   // never accessed: nothing to gain, left
    size_t need = n + 16; for (int q = 0; q < nv; q++) need += 24 + 4 * (size_t)V[q].s;
    if (cap < need) { *why = SPV_TLOCAL_ROOM; return 0; }
    // the new ids: each array's length constant, its type and pointers (the module's Private pointer to the element where it has one), its k constants, its variable
    uint32_t nb = bound;
    for (int q = 0; q < nv; q++) {
        V[q].pe = 0;
        for (size_t i = 5; i < i_fn && !V[q].pe; i += w[i] >> 16) if ((w[i] & 0xffff) == 32 && (w[i] >> 16) == 4 && w[i + 2] == 6 && w[i + 3] == V[q].et) V[q].pe = w[i + 1];
        for (int p = 0; p < q && !V[q].pe; p++) if (V[p].et == V[q].et && V[p].pe >= bound) V[q].pe = V[p].pe;   // (made for an earlier one)
        if (!V[q].pe) V[q].pe = nb++;
        V[q].lc = nb++; V[q].at = nb++; V[q].pa = nb++; V[q].pv = nb++; V[q].kc = nb; nb += V[q].s;
    }
    size_t k = 0;
    for (int q = 0; q < 5; q++) o[k++] = w[q];
    for (size_t i = 5; i < n; ) { uint32_t len = w[i] >> 16, op = w[i] & 0xffff; const uint32_t *x = w + i;
        int wv = -1;
        if ((op == 5 || op == 6 || op == 71 || op == 72) && len >= 2) for (int q = 0; q < nv; q++) if (x[1] == V[q].var) wv = q;   // its names and decorations
        if (op == 59 && len >= 4) for (int q = 0; q < nv; q++) if (x[2] == V[q].var) wv = q;   // the Workgroup variable itself
        if (wv >= 0) { i += len; continue; }
        if (i == i_fn) {   // before the first function: the private arrays
            for (int q = 0; q < nv; q++) {
                int made = V[q].pe >= bound; for (int p = 0; p < q; p++) if (V[p].pe == V[q].pe) made = 0;
                o[k++] = 4u << 16 | 43; o[k++] = uty; o[k++] = V[q].lc; o[k++] = V[q].s;
                for (uint32_t c = 0; c < V[q].s; c++) { o[k++] = 4u << 16 | 43; o[k++] = uty; o[k++] = V[q].kc + c; o[k++] = c; }
                o[k++] = 4u << 16 | 28; o[k++] = V[q].at; o[k++] = V[q].et; o[k++] = V[q].lc;   // OpTypeArray
                o[k++] = 4u << 16 | 32; o[k++] = V[q].pa; o[k++] = 6; o[k++] = V[q].at;   // OpTypePointer Private
                if (made) { o[k++] = 4u << 16 | 32; o[k++] = V[q].pe; o[k++] = 6; o[k++] = V[q].et; }
                o[k++] = 4u << 16 | 59; o[k++] = V[q].pa; o[k++] = V[q].pv; o[k++] = 6;   // OpVariable Private
            }
        }
        size_t at = k; for (uint32_t j = 0; j < len; j++) o[k++] = x[j];
        if (op == 15) for (uint32_t j = 3; j < len; j++) for (int q = 0; q < nv; q++) if (o[at + j] == V[q].var) o[at + j] = V[q].pv;   // the interface (SPIR-V 1.4): the Private one
        if ((op == 65 || op == 66) && len == 5 && i > i_fn) for (int q = 0; q < nv; q++) if (x[3] == V[q].var) {
            spv_tl_aff a; int steps = 4096; spv_tl_ev(w, def, stv, cls, bound, lid, lix, ls, x[4], 0, &steps, &a);
            o[at + 1] = V[q].pe; o[at + 3] = V[q].pv; o[at + 4] = V[q].kc + (uint32_t)a.k; }
        i += len;
    }
    o[3] = nb; *nacc = nacc_; *slot = V[0].s;
    return k;
}
