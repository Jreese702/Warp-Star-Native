// A warp's key match and OR reduction written with 32 shuffles each, made clustered subgroup reductions of the warp. NVIDIA's code aggregates an atomic OR across a
// warp by hand (as __match_any / __reduce_or_sync would): Kirby Air Riders' 482e6f18bc3d265f and ed0331c1e9e45078 (LocalSize 64, 46-53 ms each of a heavy frame's GPU
// on an AYN Thor: Adreno 740, Turnip, even with spv_wide's broadcasts) run four rounds of
//   active = Ballot(true) word 0;
//   mask = OR over c of (Shuffle(key, c) == key ? 1 << c : 0);  allSame = (mask & active) == active          (32 shuffles of the key)
//   if (!allSame) each lane atomicOr(shared[key], val);
//   else { sum = Select(active bit 0, Shuffle(val, 0), 0); then for c = 1..31 sum = Select(active bit c, sum | Shuffle(val, c), sum);   (32 shuffles of the value)
//          the active lane FindUMsb(active) atomicOr(shared[key], sum); and sum is kept for later }
// in data-dependent branches (no barrier can stand there), 256 shuffles in all; about 7,860 of the game's compute modules have such rounds. The two trees are exact
// in a 32-lane cluster: the compare is whether every active lane of the warp has the key's bits, ClusteredReduce UMin(key) == ClusteredReduce UMax(key) over 32
// lanes; the sum is the OR of the active lanes' values, ClusteredReduce BitwiseOr(val) over 32 lanes. A cluster of 32 is spv_wide's warp (lane & ~31) on any
// subgroup of 32 lanes or more, and like the shuffles' results the reductions read only the lanes active there. Each tree is taken only when it is exactly that
// form (through bitcasts, OpCopyObject and once-stored Function locals: the 32 leaves of its own constant lanes 0..31, one value, the active word of a Ballot of true,
// the ballot, the shuffles and the result in one block, the scope Subgroup), and its root becomes the reduction; its shuffles become copies of their values when
// nothing outside the tree reads them (else they stay, and the driver drops what is dead). Anything else is left as translated. Needs SPIR-V 1.3 and the GPU's
// arithmetic and clustered subgroup operations in compute (gfx_vk_draw.inc spv_fit_wagg); run before spv_wide, which keeps clustered reductions of 32 lanes or
// fewer as they are. Self-contained (no libc) for dm/tools/tests/test_spv_wagg.py.
#pragma once
#include <stddef.h>
#include <stdint.h>

enum { SPV_WAGG_FORM = 1, SPV_WAGG_ROOM = 2 };   // why a module was left: a compute shader with shuffles but no tree in the form; out too small
#define SPV_WAGG_MAX 64   // trees rewritten at most in one module
#define SPV_WAGG_EXTRA(nt) (16 + (size_t)(nt) * 20)   // words a rewrite adds at most: capabilities, a constant, each tree's bitcast and reductions

// Whether the module may have such trees: a compute shader with shuffles and a ballot
static int spv_wagg_wanted(const uint32_t *w, size_t n) {
    if (n < 5 || w[0] != 0x07230203 || w[1] < 0x10300) return 0;
    int cs = 0, sh = 0, bal = 0;
    for (size_t i = 5; i < n; ) { uint32_t len = w[i] >> 16, op = w[i] & 0xffff; if (!len || i + len > n) return 0;
        if (op == 15 && len >= 3) { if (w[i + 1] != 5) return 0; cs = 1; }
        if (op == 345) sh = 1; if (op == 339) bal = 1; i += len; }
    return cs && sh && bal;
}

typedef struct { const uint32_t *w; size_t n; uint32_t bound, *def, *stv, *cls, *mark, stamp; } spv_wg_ctx;   // mark: ids (and locals) of the tree being matched (== stamp)
#define WG_OP(C, id) ((id) < (C)->bound && (C)->def[id] ? (C)->w[(C)->def[id]] & 0xffff : 0)
// v's root through bitcasts, copies and once-stored Function locals; rec: each id and local passed is marked as the tree's
static uint32_t spv_wg_root(spv_wg_ctx *C, uint32_t v, int rec) {
    for (int k = 0; k < 24 && v < C->bound; k++) { uint32_t op = WG_OP(C, v); const uint32_t *x = C->w + C->def[v];
        if (op == 124 || op == 83) { if (rec) C->mark[v] = C->stamp; v = x[3]; continue; }
        if (op == 61 && x[3] < C->bound && C->cls[x[3]] == 7 + 1 && C->stv[x[3]] && C->stv[x[3]] != ~0u) { if (rec) { C->mark[v] = C->stamp; C->mark[x[3]] = C->stamp; } v = C->stv[x[3]]; continue; }
        break; }
    return v;
}
static int spv_wg_const(spv_wg_ctx *C, uint32_t v, uint32_t *val) {   // a 32-bit integer constant
    if (WG_OP(C, v) != 43 || (C->w[C->def[v]] >> 16) != 4) return 0;
    uint32_t t = C->w[C->def[v] + 1]; if (WG_OP(C, t) != 21 || C->w[C->def[t] + 2] != 32) return 0;
    *val = C->w[C->def[v] + 3]; return 1;
}
// a := the active word: OpCompositeExtract 0 of a Ballot (scope Subgroup) of true; → the ballot's id, 0 if not
static uint32_t spv_wg_active(spv_wg_ctx *C, uint32_t r) {
    if (WG_OP(C, r) != 81 || (C->w[C->def[r]] >> 16) != 5 || C->w[C->def[r] + 4] != 0) return 0;
    uint32_t b = spv_wg_root(C, C->w[C->def[r] + 3], 0), s; if (WG_OP(C, b) != 339) return 0;
    const uint32_t *x = C->w + C->def[b]; if (!spv_wg_const(C, x[3], &s) || s != 3 || WG_OP(C, x[4]) != 41) return 0;
    return b;
}
// a shuffle (scope Subgroup) by a constant lane under 32 → its lane, or -1; its root value in *val, its value operand in *vop
static int spv_wg_shuffle(spv_wg_ctx *C, uint32_t s, uint32_t *val, uint32_t *vop) {
    if (WG_OP(C, s) != 345 || (C->w[C->def[s]] >> 16) != 6) return -1;
    const uint32_t *x = C->w + C->def[s]; uint32_t sc, c;
    if (!spv_wg_const(C, x[3], &sc) || sc != 3 || !spv_wg_const(C, x[5], &c) || c >= 32) return -1;
    *vop = x[4]; *val = spv_wg_root(C, x[4], 0); return (int)c;
}

// The module rewritten into o (cap words) → its length; 0 when nothing is done (*why: 0 nothing to look at, else SPV_WAGG_*). *nk, *nv: compares and sums rewritten;
// *nfull: of them, those whose shuffles became copies. sc: 5 * bound words of scratch
static size_t spv_wagg(const uint32_t *w, size_t n, uint32_t *sc, uint32_t *o, size_t cap, int *nk, int *nv, int *nfull, int *why) {
    *why = 0; *nk = *nv = *nfull = 0;
    if (!spv_wagg_wanted(w, n)) return 0;
    uint32_t bound = w[3]; spv_wg_ctx X = {w, n, bound, sc, sc + bound, sc + 2 * (size_t)bound, sc + 3 * (size_t)bound, 0}, *C = &X;
    uint32_t *copy = sc + 4 * (size_t)bound;   // a shuffle to make a copy: 1 + 1
    for (size_t i = 0; i < 5 * (size_t)bound; i++) sc[i] = 0;
    size_t i_fn = 0, i_cap = 0; uint32_t uty = 0, c32 = 0; int has63 = 0, has67 = 0;
    for (size_t i = 5; i < n; ) { uint32_t len = w[i] >> 16, op = w[i] & 0xffff; const uint32_t *x = w + i;
        if (op == 17 && len == 2) { if (!i_cap) i_cap = i; if (x[1] == 63) has63 = 1; if (x[1] == 67) has67 = 1; }
        if (op == 54 && !i_fn) i_fn = i;
        if (op == 21 && len == 4 && x[2] == 32 && x[3] == 0 && !uty) uty = x[1];
        if (op == 43 && len == 4 && uty && x[1] == uty && x[3] == 32 && !c32) c32 = x[2];
        if (op >= 19 && op <= 39 && len >= 2 && x[1] < bound) C->def[x[1]] = (uint32_t)i;
        else if (len >= 3 && x[2] < bound && ((op >= 41 && op <= 46) || op == 54 || op == 55 || op == 57 || op == 59 || op == 61 || op == 65 || op == 66 || (op >= 77 && op <= 83) ||
                 (op >= 109 && op <= 202) || (op >= 227 && op <= 242) || op == 245 || (op >= 333 && op <= 366))) C->def[x[2]] = (uint32_t)i;
        if (op == 59 && len >= 4 && x[2] < bound) C->cls[x[2]] = x[3] + 1;
        if (op == 62 && len >= 3 && x[1] < bound) C->stv[x[1]] = C->stv[x[1]] ? ~0u : x[2];
        i += len; }
    if (!i_fn || !i_cap || !uty) return 0;
    struct { uint32_t at, kind, s0, ty, b, mn, mx; } T[SPV_WAGG_MAX]; int nt = 0;   // at: the root's word; kind 1 compare, 2 sum; s0: lane 0's shuffle value; b, mn, mx: new ids
    int seen = 0;
    for (size_t i = i_fn; i < n && nt < SPV_WAGG_MAX; i += w[i] >> 16) {
        uint32_t op = w[i] & 0xffff, len = w[i] >> 16; const uint32_t *x = w + i;
        if (op == 345) seen = 1;
        if (!((op == 170 && len == 5) || (op == 169 && len == 6))) continue;   // a compare's IEqual, a sum's last Select
        C->stamp++;
        uint32_t lanes = 0, val = 0, s0 = 0, ballot = 0; size_t first = i; int ok = 1;
        if (op == 170) {   // (mask & active) == active, either way round
            uint32_t ra = spv_wg_root(C, x[3], 0), rb = spv_wg_root(C, x[4], 0), and_ = 0, act = 0, mop = 0;
            if (WG_OP(C, ra) == 199 && spv_wg_active(C, rb)) { and_ = ra; act = rb; spv_wg_root(C, x[3], 1); }
            else if (WG_OP(C, rb) == 199 && spv_wg_active(C, ra)) { and_ = rb; act = ra; spv_wg_root(C, x[4], 1); }
            else continue;
            ballot = spv_wg_active(C, act); C->mark[and_] = C->stamp;
            const uint32_t *a = w + C->def[and_];
            if (spv_wg_root(C, a[3], 0) == act) mop = a[4]; else if (spv_wg_root(C, a[4], 0) == act) mop = a[3]; else continue;
            // the mask: an OR tree of 32 leaves Select(IEqual(Shuffle(key, c), key), 1 << c, 0)
            uint32_t stack[64]; int sp = 0; stack[sp++] = mop;
            while (sp && ok) { uint32_t r = spv_wg_root(C, stack[--sp], 1); C->mark[r] = C->stamp;
                if (WG_OP(C, r) == 197) { if (sp + 2 > 64) { ok = 0; break; } stack[sp++] = w[C->def[r] + 3]; stack[sp++] = w[C->def[r] + 4]; continue; }
                if (WG_OP(C, r) != 169) { ok = 0; break; }
                const uint32_t *s = w + C->def[r]; uint32_t one, zero;
                if (!spv_wg_const(C, s[4], &one) || !spv_wg_const(C, s[5], &zero) || zero) { ok = 0; break; }
                uint32_t e = spv_wg_root(C, s[3], 1); C->mark[e] = C->stamp;
                if (WG_OP(C, e) != 170) { ok = 0; break; }
                const uint32_t *q = w + C->def[e]; uint32_t sv, sop, k1 = spv_wg_root(C, q[3], 0), k2 = spv_wg_root(C, q[4], 0), sh;
                int c = -1;
                if (WG_OP(C, k1) == 345) { sh = spv_wg_root(C, q[3], 1); c = spv_wg_shuffle(C, sh, &sv, &sop); if (c >= 0 && sv != k2) c = -1; }
                else if (WG_OP(C, k2) == 345) { sh = spv_wg_root(C, q[4], 1); c = spv_wg_shuffle(C, sh, &sv, &sop); if (c >= 0 && sv != k1) c = -1; }
                else sh = 0;
                if (c < 0 || one != 1u << c || (lanes >> c & 1) || (val && sv != val)) { ok = 0; break; }
                lanes |= 1u << c; val = sv; C->mark[sh] = C->stamp; if (!c) s0 = sop;
                if (C->def[sh] < first) first = C->def[sh]; }
        } else {   // the sum: Select(active bit c, sum | Shuffle(val, c), sum) for c = 31 down to 1, then Select(active bit 0, Shuffle(val, 0), 0)
            uint32_t r = (uint32_t)0, ty = x[1]; if (WG_OP(C, ty) != 21 || w[C->def[ty] + 2] != 32) continue;
            r = x[2]; uint32_t act = 0;
            for (int c = 31; c >= 0 && ok; c--) {
                if (WG_OP(C, r) != 169) { ok = 0; break; }
                const uint32_t *s = w + C->def[r]; C->mark[r] = C->stamp;
                // the condition: (active >> c) & 1 != 0 (no shift for c = 0)
                uint32_t ne = spv_wg_root(C, s[3], 1), zz, oo, sh_; C->mark[ne] = C->stamp;
                if (WG_OP(C, ne) != 171) { ok = 0; break; }
                const uint32_t *q = w + C->def[ne]; uint32_t an = spv_wg_root(C, q[3], 1);
                if (!spv_wg_const(C, q[4], &zz) || zz || WG_OP(C, an) != 199) { ok = 0; break; }
                C->mark[an] = C->stamp; const uint32_t *aa = w + C->def[an];
                if (!spv_wg_const(C, aa[4], &oo) || oo != 1) { ok = 0; break; }
                uint32_t src = spv_wg_root(C, aa[3], 0);
                if (c) { if (WG_OP(C, src) != 194 || !spv_wg_const(C, w[C->def[src] + 4], &sh_) || sh_ != (uint32_t)c) { ok = 0; break; }
                         spv_wg_root(C, aa[3], 1); C->mark[src] = C->stamp; src = spv_wg_root(C, w[C->def[src] + 3], 0); }
                if (!spv_wg_active(C, src) || (act && src != act)) { ok = 0; break; }
                act = src;
                uint32_t sv, sop;
                if (c) {   // s[4] = sum | Shuffle(val, c), s[5] = sum
                    uint32_t prev = spv_wg_root(C, s[5], 1), orr = spv_wg_root(C, s[4], 1); C->mark[orr] = C->stamp;
                    if (WG_OP(C, orr) != 197) { ok = 0; break; }
                    const uint32_t *b = w + C->def[orr]; uint32_t b1 = spv_wg_root(C, b[3], 0), b2 = spv_wg_root(C, b[4], 0), sh;
                    if (b1 == prev && WG_OP(C, b2) == 345) { spv_wg_root(C, b[3], 1); sh = spv_wg_root(C, b[4], 1); }
                    else if (b2 == prev && WG_OP(C, b1) == 345) { spv_wg_root(C, b[4], 1); sh = spv_wg_root(C, b[3], 1); }
                    else { ok = 0; break; }
                    if (spv_wg_shuffle(C, sh, &sv, &sop) != c || (val && sv != val)) { ok = 0; break; }
                    val = sv; C->mark[sh] = C->stamp; if (C->def[sh] < first) first = C->def[sh];
                    r = prev;
                } else {   // s[4] = Shuffle(val, 0), s[5] = 0
                    uint32_t sh = spv_wg_root(C, s[4], 1);
                    if (!spv_wg_const(C, s[5], &zz) || zz || spv_wg_shuffle(C, sh, &sv, &sop) != 0 || (val && sv != val)) { ok = 0; break; }
                    val = sv; C->mark[sh] = C->stamp; s0 = sop; if (C->def[sh] < first) first = C->def[sh];
                }
                lanes |= 1u << c; }
            ballot = act ? spv_wg_active(C, act) : 0;
        }
        if (!ok || lanes != 0xffffffffu || !s0 || !ballot) continue;
        // the ballot, the shuffles and the root in one block: the same active lanes
        size_t bpos = C->def[ballot]; if (bpos > first) continue;
        { int lab = 0; for (size_t j = bpos; j < i; j += w[j] >> 16) if ((w[j] & 0xffff) == 248) lab = 1; if (lab) continue; }
        // its shuffles become copies when nothing outside the tree reads the tree's ids or locals (the root, redefined, reads nothing of it now)
        int dead = 1;
        size_t fs = i_fn; for (size_t j = i_fn; j < i; j += w[j] >> 16) if ((w[j] & 0xffff) == 54) fs = j;
        for (size_t j = fs; j < n && dead; j += w[j] >> 16) { uint32_t l2 = w[j] >> 16, o2 = w[j] & 0xffff; const uint32_t *y = w + j;
            if (o2 == 56) break;
            if (j == i) continue;
            int inner = 0;
            if (l2 >= 3 && y[2] < bound && C->def[y[2]] == j && C->mark[y[2]] == C->stamp) inner = 1;   // an instruction of the tree
            if (o2 == 62 && y[1] < bound && C->mark[y[1]] == C->stamp && y[2] < bound && C->mark[y[2]] == C->stamp) inner = 1;   // its store to its local
            if (inner) continue;
            for (uint32_t t = 1; t < l2; t++) if (y[t] < bound && C->mark[y[t]] == C->stamp && y[t] != x[2]) dead = 0; }
        if (dead) for (uint32_t id = 0; id < bound; id++) if (C->mark[id] == C->stamp && WG_OP(C, id) == 345) copy[id] = 1;
        T[nt].at = (uint32_t)i; T[nt].kind = op == 170 ? 1 : 2; T[nt].s0 = s0; T[nt].ty = x[1]; nt++;
        if (op == 170) (*nk)++; else (*nv)++;
        if (dead) (*nfull)++;
    }
    if (!nt) { *why = seen ? SPV_WAGG_FORM : 0; return 0; }
    if (cap < n + SPV_WAGG_EXTRA(nt)) { *why = SPV_WAGG_ROOM; return 0; }
    uint32_t nb = bound, c32n = 0, c3 = 0, c3n = 0; if (!c32) c32 = c32n = nb++;
    for (size_t i = 5; i < i_fn && !c3; i += w[i] >> 16) if ((w[i] & 0xffff) == 43 && (w[i] >> 16) == 4 && w[i + 1] == uty && w[i + 3] == 3) c3 = w[i + 2];
    if (!c3) c3 = c3n = nb++;
    for (int q = 0; q < nt; q++) { T[q].b = nb++; T[q].mn = T[q].kind == 1 ? nb++ : 0; T[q].mx = T[q].kind == 1 ? nb++ : 0; }
    size_t k = 0;
    for (int q = 0; q < 5; q++) o[k++] = w[q];
    for (size_t i = 5; i < n; ) { uint32_t len = w[i] >> 16, op = w[i] & 0xffff; const uint32_t *x = w + i;
        if (i == i_cap) { if (!has63) { o[k++] = 2u << 16 | 17; o[k++] = 63; } if (!has67) { o[k++] = 2u << 16 | 17; o[k++] = 67; } }   // GroupNonUniformArithmetic, Clustered
        if (i == i_fn && c32n) { o[k++] = 4u << 16 | 43; o[k++] = uty; o[k++] = c32; o[k++] = 32; }
        if (i == i_fn && c3n) { o[k++] = 4u << 16 | 43; o[k++] = uty; o[k++] = c3; o[k++] = 3; }
        int t = -1; for (int q = 0; q < nt && t < 0; q++) if (T[q].at == i) t = q;
        if (t >= 0) {
            uint32_t vt = T[t].kind == 1 ? uty : T[t].ty, st = WG_OP(C, T[t].s0) ? w[C->def[T[t].s0] + 1] : 0;
            if (st == vt) { o[k++] = 4u << 16 | 83; o[k++] = vt; o[k++] = T[t].b; o[k++] = T[t].s0; }   // the value as the reduction's type (OpCopyObject, or OpBitcast)
            else { o[k++] = 4u << 16 | 124; o[k++] = vt; o[k++] = T[t].b; o[k++] = T[t].s0; }
            if (T[t].kind == 1) {   // the compare: ClusteredReduce UMin == UMax of the key over 32 lanes
                o[k++] = 7u << 16 | 354; o[k++] = uty; o[k++] = T[t].mn; o[k++] = c3; o[k++] = 3; o[k++] = T[t].b; o[k++] = c32;   // scope Subgroup, ClusteredReduce
                o[k++] = 7u << 16 | 357; o[k++] = uty; o[k++] = T[t].mx; o[k++] = c3; o[k++] = 3; o[k++] = T[t].b; o[k++] = c32;
                o[k++] = 5u << 16 | 170; o[k++] = x[1]; o[k++] = x[2]; o[k++] = T[t].mn; o[k++] = T[t].mx;
            } else {   // the sum: ClusteredReduce BitwiseOr of the value over 32 lanes
                o[k++] = 7u << 16 | 360; o[k++] = x[1]; o[k++] = x[2]; o[k++] = c3; o[k++] = 3; o[k++] = T[t].b; o[k++] = c32;
            }
            i += len; continue;
        }
        if (op == 345 && len == 6 && x[2] < bound && copy[x[2]]) { o[k++] = 4u << 16 | 83; o[k++] = x[1]; o[k++] = x[2]; o[k++] = x[4]; i += len; continue; }   // a dead shuffle: its value
        for (uint32_t q = 0; q < len; q++) o[k + q] = x[q];
        k += len; i += len;
    }
    #undef WG_OP
    o[3] = nb;
    return k;
}
