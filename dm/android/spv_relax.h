// Fragment shaders' float arithmetic decorated RelaxedPrecision (mediump), so a driver that honours it may run it in 16-bit ALU: Kirby Air Riders on an AYN Thor
// (Adreno 740, Turnip) spends about 8 ms of a 25 ms GPU frame in work that scales with pixels, the costliest fragment shaders included. Off unless listed
// (gfx_vk_draw.inc spv_fit_relax, DM_SPV_RELAX_FS). Every OpFNegate, OpFAdd, OpFSub, OpFMul, OpFDiv, OpFRem, OpFMod, OpVectorTimesScalar, OpVectorTimesMatrix,
// OpMatrixTimesVector, OpDot and GLSL.std.450 float function whose result is a 32-bit float scalar or vector is decorated, except a result that reaches, through
// any chain of instructions (a backwards walk from each use below to its operands, through loads and stores of the shader's own Function, Private and Output
// variables, calls' arguments and return values), one of:
//  - an image instruction's coordinate, depth reference, offset, gradient, LOD or sample operand (a sample address off by a texel is a visible seam);
//  - a derivative's input (OpDPdx .. OpFwidthCoarse);
//  - a store to FragDepth, or to any memory not the shader's own variables (storage buffers, images, pointers made from integers);
//  - an OpBitcast, OpConvertFToU, OpConvertFToS or OpFConvert (integer and bit-cast paths, packing).
// Those stay 32-bit ("kept"). A module already decorated keeps its decorations and gets no second one. Self-contained (no libc), so that
// dm/tools/tests/test_spv_relax.py builds it alone.
// regs (spv_relax_x, DM_SPV_RELAX_FS_REGS): the values between those results kept 16-bit too, so a chain of them stays in half registers. Turnip (Mesa) already
// removes the translator's Function variables (vars_to_ssa) and folds a relaxed result's f2f32 into the next relaxed operand's f2fmp, so the variables are not
// decorated (that would only round at each store, and truncate an integer one); what breaks a chain is an undecorated instruction between two relaxed ones:
//  - SPV_REGS_SEL: an ordered or unordered float compare of two 16-bit values (a relaxed result, a load of a variable all of whose stores are 16-bit, a constant
//    exact in fp16, a move or a select of those): exact, as both operands are fp16 already. An OpSelect of two such values is a 16-bit value for this
//    bookkeeping (its compares, stores and outputs), but it is NOT decorated: Mesa sends OpSelect to vtn_handle_select (not vtn_handle_alu), which makes a
//    32-bit bcsel and never reads RelaxedPrecision, so a decoration there would do nothing on Turnip. A select between two relaxed chains stays a 32-bit bcsel
//    (its operands' f2f32, its consumers' f2fmp: exact, not free); *rg's sel counts those selects, not as 16-bit;
//  - SPV_REGS_IN: a Location input (not flat, not built in) every load of which is consumed only by relaxed arithmetic (through the translator's variables and
//    moves; a select, compare or output store keeps it 32-bit): it is interpolated 16-bit (bary.f to a half register) where it was interpolated 32-bit and rounded
//    at its first use, the one rounding this adds;
//  - SPV_REGS_OUT: a Location output (not FragDepth, not built in) whose every store is such a 16-bit value: written from a half register (exact, as the value is).
// Nothing kept above (a coordinate's path, depth, derivatives, memory, integer and bit-cast paths) is touched: a 16-bit value is a relaxed result or made only of
// them. *rg counts the translator's registers (Function variables of float type) whose every stored value is 16-bit, against those that are not.
#pragma once
#include <stddef.h>
#include <stdint.h>

// scratch words for a module of this bound and length (spv_relax's s)
#define SPV_RELAX_SCRATCH(bound, n) (3 * (size_t)(bound) + (size_t)(n) + 1)
// the output's words at most: the module and a decoration (3 words) per id
#define SPV_RELAX_CAP(bound, n) ((size_t)(n) + 3 * (size_t)(bound))

enum { SPR_KEEP = 1, SPR_F32 = 2, SPR_HAD = 4, SPR_DEPTH = 8, SPR_KVAR = 16, SPR_LOCAL = 32, SPR_GLSL = 64, SPR_STOP = 128, SPR_SVAR = 256 };   // STOP: kept, its operands not, but through loads and copies (loose); SVAR: a variable such a load reads
// regs: PF32 a pointer to a float scalar or vector; FS a float scalar type; CH a float constant exact in fp16 (normal or zero); BI, FLAT, LOCN: a variable built in,
// Flat, with a Location; IN, OUT, FVAR: an Input, Output, Function variable; H: a 16-bit value (or a variable all of whose stores are); CN: a value consumed only by
// relaxed instructions; HC, CNC: a value whose H, CN is worked out (else fixed); VT: a variable followed; VCN: a variable all of whose loads are CN; STORED: one stored (an input: read)
enum { SPR_PF32 = 1u << 9, SPR_FS = 1u << 10, SPR_CH = 1u << 11, SPR_BI = 1u << 12, SPR_FLAT = 1u << 13, SPR_LOCN = 1u << 14, SPR_IN = 1u << 15, SPR_OUT = 1u << 16,
       SPR_FVAR = 1u << 17, SPR_H = 1u << 18, SPR_CN = 1u << 19, SPR_HC = 1u << 20, SPR_CNC = 1u << 21, SPR_VT = 1u << 22, SPR_VCN = 1u << 23, SPR_STORED = 1u << 24 };
enum { SPV_REGS_SEL = 1, SPV_REGS_IN = 2, SPV_REGS_OUT = 4, SPV_REGS_ALL = 7 };
// what regs did (spv_relax_x): the translator's float registers (Function variables) all of whose stores are 16-bit against the others; sel: the selects of two 16-bit
// values (left undecorated, a 32-bit bcsel on Turnip); the compares, inputs and outputs decorated (of the inputs and outputs that could be)
struct spv_relax_regs { int regs16, regs32, sel, cmp, in, in_all, out, out_all; };

static int spv_relax_head(uint32_t op) {   // the opening run (as spv_precise_head): the decorations go at its end
    return (op >= 2 && op <= 8) || op == 10 || op == 11 || op == 14 || op == 15 || op == 16 || op == 17 || op == 330 || op == 331 || (op >= 71 && op <= 75) || op == 332 ||
           op == 5632 || op == 5633;
}
// whether the module is a fragment shader (an entry point of the Fragment model in its opening run)
static int spv_relax_wanted(const uint32_t *w, size_t n) {
    if (n < 5 || w[0] != 0x07230203) return 0;
    for (size_t i = 5; i < n; ) {
        uint32_t len = w[i] >> 16, op = w[i] & 0xffff;
        if (!len || i + len > n) return 0;
        if (op == 15 && len >= 2 && w[i + 1] == 4) return 1;   // OpEntryPoint Fragment
        if (!spv_relax_head(op)) return 0;
        i += len;
    }
    return 0;
}
static int spv_relax_op(uint32_t op) {   // the arithmetic decorated (OpFNegate .. OpDot)
    return op == 127 || op == 129 || op == 131 || op == 133 || op == 136 || op == 140 || op == 141 || op == 142 || op == 144 || op == 145 || op == 148;
}
static int spv_relax_glsl(uint32_t f) {   // GLSL.std.450 functions of float results: rounding, abs, sign, trig, exp/log, sqrt, min/max/clamp, mix, step, fma, geometry
    return (f >= 1 && f <= 4) || f == 6 || (f >= 8 && f <= 32) || f == 37 || f == 40 || f == 43 || f == 46 || f == 48 || f == 49 || f == 50 || (f >= 66 && f <= 72) ||
           (f >= 79 && f <= 81);
}
// instructions inside a function with no result type and result id at words 1 and 2
static int spv_relax_nores(uint32_t op) {
    return op == 8 || op == 317 || op == 56 || op == 62 || op == 63 || op == 64 || op == 99 || op == 224 || op == 225 || op == 228 || op == 319 || (op >= 246 && op <= 257) ||
           op == 218 || op == 219 || op == 220 || op == 221 || op == 4416 || op == 5364 || op == 5365 || op == 5380 || op == 4448 || op == 5294 || op == 5295;
}

// The module with RelaxedPrecision on each such result, into o (cap words, at least SPV_RELAX_CAP). s: SPV_RELAX_SCRATCH words. *relaxed: the results decorated;
// *kept: the candidates left 32-bit. loose: a bit cast or a float-to-integer conversion that is not itself on a kept path (a seed: a sign test, a packing) keeps only the value it converts
// 32-bit, not what computed it; a cast met walking back from a coordinate, depth reference, derivative, FragDepth or memory is followed like any other instruction (the
// translator bit-casts Maxwell's registers often: its sign tests and its square root's slow path reach most of a shader's arithmetic, and Kirby Air Riders'
// fragment shaders kept about three in four results that way). Returns the words written, or 0: not a fragment shader, nothing to decorate, a malformed module,
// or o too small
// or o too small. regs: SPV_REGS_* (0: as without it, byte for byte), *rg (may be NULL) what it did
static size_t spv_relax_x(const uint32_t *w, size_t n, uint32_t *s, uint32_t *o, size_t cap, int loose, int regs, int *relaxed, int *kept, struct spv_relax_regs *rg) {
    *relaxed = 0; *kept = 0;
    if (rg) { rg->regs16 = rg->regs32 = rg->sel = rg->cmp = rg->in = rg->in_all = rg->out = rg->out_all = 0; }
    if (n < 5 || w[0] != 0x07230203 || !spv_relax_wanted(w, n)) return 0;
    const uint32_t bound = w[3];
    uint32_t *rt = s, *dp = s + bound, *fl = s + 2 * (size_t)bound, *st = s + 3 * (size_t)bound;   // result type, defining instruction's word, flags; instruction starts in functions
    for (size_t k = 0; k < 3 * (size_t)bound; k++) s[k] = 0;
    size_t at = 0, i = 5, ns = 0; int head = 1, infn = 0;
    #define SPR_ID(x) ((x) && (x) < bound)
    while (i < n) {   // the facts: types, variables, decorations, the defining instruction of each result in a function
        uint32_t len = w[i] >> 16, op = w[i] & 0xffff;
        if (!len || i + len > n) return 0;
        if (head && !spv_relax_head(op)) { head = 0; at = i; }
        if (op == 11 && len >= 3 && SPR_ID(w[i + 1])) {   // OpExtInstImport "GLSL.std.450"
            const char *nm = (const char *)&w[i + 2]; const char *g = "GLSL.std.450"; int eq = 1;
            for (int c = 0; c < 13; c++) { if (4 * (size_t)(len - 2) <= (size_t)c || nm[c] != g[c]) { eq = 0; break; } }
            if (eq) fl[w[i + 1]] |= SPR_GLSL; }
        else if (op == 71 && len >= 3 && SPR_ID(w[i + 1])) {
            if (w[i + 2] == 0) fl[w[i + 1]] |= SPR_HAD;   // RelaxedPrecision already
            if (w[i + 2] == 11 && len >= 4 && w[i + 3] == 22) fl[w[i + 1]] |= SPR_DEPTH; }   // BuiltIn FragDepth
        else if (op == 22 && len >= 3 && SPR_ID(w[i + 1]) && w[i + 2] == 32) fl[w[i + 1]] |= SPR_F32 | SPR_FS;   // OpTypeFloat 32
        else if (op == 23 && len >= 4 && SPR_ID(w[i + 1]) && SPR_ID(w[i + 2]) && (fl[w[i + 2]] & SPR_F32)) fl[w[i + 1]] |= SPR_F32;   // a vector of them
        if (regs) {   // regs' facts: float pointers and constants, interface variables' decorations
            if (op == 71 && len >= 3 && SPR_ID(w[i + 1])) fl[w[i + 1]] |= w[i + 2] == 11 ? SPR_BI : w[i + 2] == 14 ? SPR_FLAT : w[i + 2] == 30 ? SPR_LOCN : 0;
            else if (op == 32 && len >= 4 && SPR_ID(w[i + 1]) && SPR_ID(w[i + 3]) && (fl[w[i + 3]] & SPR_F32)) fl[w[i + 1]] |= SPR_PF32;   // OpTypePointer
            else if (op == 43 && len >= 4 && SPR_ID(w[i + 1]) && SPR_ID(w[i + 2]) && (fl[w[i + 1]] & SPR_FS)) {   // OpConstant: exact in fp16 (zero, or normal with 10 bits)
                uint32_t b = w[i + 3] & 0x7fffffffu, e = b >> 23;
                if (!b || (e >= 127 - 14 && e <= 127 + 15 && !(b & 0x1fffu))) fl[w[i + 2]] |= SPR_CH | SPR_H; }
            else if (op == 44 && len >= 4 && SPR_ID(w[i + 1]) && SPR_ID(w[i + 2]) && (fl[w[i + 1]] & SPR_F32)) {   // OpConstantComposite of those
                int ok = 1; for (uint32_t a = 3; a < len; a++) if (!SPR_ID(w[i + a]) || !(fl[w[i + a]] & SPR_CH)) ok = 0;
                if (ok) fl[w[i + 2]] |= SPR_CH | SPR_H; }
            else if (op == 46 && len >= 3 && SPR_ID(w[i + 1]) && SPR_ID(w[i + 2]) && (fl[w[i + 1]] & SPR_F32)) fl[w[i + 2]] |= SPR_CH | SPR_H;   // OpConstantNull
        }
        if (op == 59 && len >= 4 && SPR_ID(w[i + 2])) {   // OpVariable: the shader's own (Output, Private, Function) or memory beyond it
            uint32_t sc = w[i + 3]; dp[w[i + 2]] = (uint32_t)i; rt[w[i + 2]] = w[i + 1];
            if (sc == 3 || sc == 6 || sc == 7) fl[w[i + 2]] |= SPR_LOCAL;
            if (regs) fl[w[i + 2]] |= sc == 1 ? SPR_IN : sc == 3 ? SPR_OUT : sc == 7 ? SPR_FVAR : 0; }
        if (op == 54) infn = 1;
        if (infn) {
            st[ns++] = (uint32_t)i;
            if (op == 248 && len >= 2 && SPR_ID(w[i + 1])) dp[w[i + 1]] = (uint32_t)i;   // OpLabel
            else if (!spv_relax_nores(op) && len >= 3 && SPR_ID(w[i + 2]) && !dp[w[i + 2]]) { dp[w[i + 2]] = (uint32_t)i; rt[w[i + 2]] = w[i + 1]; }
            if (op == 56) infn = 0;
        }
        i += len;
    }
    if (head) return 0;
    // the root variable of a pointer: through access chains and copies; 0 when it is none (a parameter, a pointer made from an integer)
    #define SPR_ROOT(p0) ({ uint32_t p_ = (p0), r_ = 0; for (int d_ = 0; d_ < 64 && SPR_ID(p_) && dp[p_]; d_++) { uint32_t o_ = w[dp[p_]] & 0xffff; \
        if (o_ == 59) { r_ = p_; break; } if (o_ == 65 || o_ == 66 || o_ == 67 || o_ == 70 || o_ == 83) p_ = w[dp[p_] + 3]; else break; } r_; })
    // a variable handed to a call is not the shader's own any more: what is stored into it is kept (the callee may read it through its parameter)
    for (size_t k = 0; k < ns; k++) { size_t j = st[k]; uint32_t len = w[j] >> 16;
        if ((w[j] & 0xffff) == 57) for (uint32_t a = 4; a < len; a++) { uint32_t r = SPR_ROOT(w[j + a]); if (r) fl[r] &= ~(uint32_t)SPR_LOCAL; } }
    int ch = 1;
    #define SPR_MARK(x) do { uint32_t x_ = (x); if (SPR_ID(x_) && (fl[x_] & (SPR_KEEP | SPR_STOP)) != SPR_KEEP) { fl[x_] = (fl[x_] | SPR_KEEP) & ~(uint32_t)SPR_STOP; ch = 1; } } while (0)
    #define SPR_CAST(x) do { uint32_t c_ = (x); if (!loose) SPR_MARK(c_); else if (SPR_ID(c_) && !(fl[c_] & SPR_KEEP)) { fl[c_] |= SPR_KEEP | SPR_STOP; ch = 1; } } while (0)   // a cast's operand
    // the seeds
    for (size_t k = 0; k < ns; k++) {
        size_t j = st[k]; uint32_t len = w[j] >> 16, op = w[j] & 0xffff;
        if ((op >= 87 && op <= 98) || op == 99) {   // samples, fetches, gathers, reads: the coordinate, a depth reference or gather component, and the image operands' ids
            uint32_t a = op == 99 ? 2 : 4, m;   // OpImageWrite: the coordinate and the texel
            SPR_MARK(w[j + a]); a++;
            if (op == 99 || op == 89 || op == 90 || op == 93 || op == 94 || op == 96 || op == 97) { if (a < len) SPR_MARK(w[j + a]); a++; }
            for (m = a + 1; m < len; m++) SPR_MARK(w[j + m]);   // past the operand mask (a literal)
        }
        else if ((op >= 305 && op <= 320) || op == 60) { for (uint32_t a = 4; a < len; a++) SPR_MARK(w[j + a]); }   // sparse forms, OpImageTexelPointer: every operand past the image
        else if (op >= 207 && op <= 215 && len >= 4) SPR_MARK(w[j + 3]);   // derivatives' inputs
        else if ((op == 124 || op == 109 || op == 110 || op == 115) && len >= 4) SPR_CAST(w[j + 3]);   // bit casts, float to integer, float width changes
        else if (op == 62 && len >= 3) { uint32_t r = SPR_ROOT(w[j + 1]); if (!r || !(fl[r] & SPR_LOCAL) || (fl[r] & SPR_DEPTH)) SPR_MARK(w[j + 2]); }   // FragDepth, memory beyond the shader's own
    }
    // backwards, from each kept result to its operands, until nothing changes (a loop's phis take another round)
    for (int round = 0; ch && round < 1000; round++) {
        ch = 0;
        for (size_t k = ns; k-- > 0;) {
            size_t j = st[k]; uint32_t len = w[j] >> 16, op = w[j] & 0xffff;
            if (op == 62 && len >= 3) { uint32_t r = SPR_ROOT(w[j + 1]); if (r && (fl[r] & SPR_KVAR)) SPR_MARK(w[j + 2]); else if (r && (fl[r] & SPR_SVAR)) SPR_CAST(w[j + 2]); continue; }   // a store into a variable a kept load reads
            if (spv_relax_nores(op) || op == 248 || len < 3) continue;
            uint32_t res = w[j + 2]; if (!SPR_ID(res) || !(fl[res] & SPR_KEEP)) continue;
            if (fl[res] & SPR_STOP) {   // loose: a cast's operand, followed through the translator's loads, stores and copies to the instruction that computed it
                if (op == 61 && len >= 4) { uint32_t r = SPR_ROOT(w[j + 3]); if (r && !(fl[r] & (SPR_KVAR | SPR_SVAR))) { fl[r] |= SPR_SVAR; ch = 1; } }
                else if (op == 83 && len >= 4) SPR_CAST(w[j + 3]);
                continue; }
            // a cast whose result is kept whole (it reaches a coordinate, a depth reference, a derivative, FragDepth or memory): what it converts is kept whole too,
            // loose or not (a sign flip done on the bits of a coordinate); loose only stops at a cast that is itself a seed (above) or a STOP's
            if ((op == 124 || op == 109 || op == 110 || op == 115) && len >= 4) { SPR_MARK(w[j + 3]); continue; }
            if (op == 61 && len >= 4) { uint32_t r = SPR_ROOT(w[j + 3]); if (r && !(fl[r] & SPR_KVAR)) { fl[r] |= SPR_KVAR; ch = 1; } }   // OpLoad: its variable's stores
            if (op == 57 && len >= 4 && SPR_ID(w[j + 3]) && dp[w[j + 3]]) {   // OpFunctionCall: the callee's returned values
                for (size_t q = dp[w[j + 3]]; q < n; ) { uint32_t l2 = w[q] >> 16, o2 = w[q] & 0xffff; if (!l2) break; if (o2 == 254 && l2 >= 2) SPR_MARK(w[q + 1]); if (o2 == 56) break; q += l2; } }
            if (op == 55) {   // OpFunctionParameter: the arguments of every call at its place
                uint32_t fn = 0, idx = 0; for (size_t q = k; q-- > 0;) { uint32_t o2 = w[st[q]] & 0xffff; if (o2 == 55) idx++; else if (o2 == 54) { fn = w[st[q] + 2]; break; } else break; }
                for (size_t q = 0; fn && q < ns; q++) { size_t c = st[q]; if ((w[c] & 0xffff) == 57 && w[c + 3] == fn && 4 + idx < (w[c] >> 16)) SPR_MARK(w[c + 4 + idx]); }
                continue; }
            uint32_t a0 = 3, a1 = len;   // the operands (words past the result type and result), less the literals of the common forms
            if (op == 81) a1 = 4 < len ? 4 : len;                         // OpCompositeExtract: the composite
            else if (op == 82) a1 = 5 < len ? 5 : len;                    // OpCompositeInsert: the object and the composite
            else if (op == 79) a1 = 5 < len ? 5 : len;                    // OpVectorShuffle: the two vectors
            else if (op == 12) a0 = 5;                                    // OpExtInst: past the set and the number
            else if (op == 59) a0 = 4;                                    // OpVariable: its initializer (not the storage class)
            else if (op == 61 || op == 68) a1 = 4 < len ? 4 : len;        // OpLoad (not its memory operands), OpArrayLength (not the member)
            for (uint32_t a = a0; a < a1; a++) SPR_MARK(w[j + a]);
        }
    }
    // regs: which values are 16-bit (H), which are consumed only by relaxed instructions (CN), from the optimistic start down to the greatest fixed point (a loop's
    // variable stored from itself stays 16-bit); each round only clears bits, so it ends; a module that has not settled after 1000 rounds gets none of it
    #define SPR_RELAXED(j_, op_, len_) (((spv_relax_op(op_) && (len_) >= 4) || ((op_) == 12 && (len_) >= 5 && SPR_ID(w[(j_) + 3]) && (fl[w[(j_) + 3]] & SPR_GLSL) && \
        spv_relax_glsl(w[(j_) + 4]))) && SPR_ID(w[(j_) + 1]) && SPR_ID(w[(j_) + 2]) && (fl[w[(j_) + 1]] & SPR_F32) && (!(fl[w[(j_) + 2]] & SPR_KEEP) || (fl[w[(j_) + 2]] & SPR_HAD)))
    #define SPR_HV(x) (SPR_ID(x) && (fl[x] & SPR_H))
    #define SPR_CLR(x, b) do { if (fl[x] & (b)) { fl[x] &= ~(uint32_t)(b); ch = 1; } } while (0)
    #define SPR_ISCMP(op_) ((op_) >= 180 && (op_) <= 191)
    #define SPR_CMPOK(j_) ((regs & SPV_REGS_SEL) && SPR_ID(w[(j_) + 2]) && !(fl[w[(j_) + 2]] & SPR_KEEP) && SPR_HV(w[(j_) + 3]) && SPR_HV(w[(j_) + 4]))
    #define SPR_OUTOK(r_) ((fl[r_] & (SPR_OUT | SPR_LOCN | SPR_LOCAL)) == (SPR_OUT | SPR_LOCN | SPR_LOCAL) && !(fl[r_] & (SPR_BI | SPR_DEPTH | SPR_HAD)) && \
        SPR_ID(rt[r_]) && (fl[rt[r_]] & SPR_PF32))
    if (regs) {
        for (uint32_t x = 1; x < bound; x++) {   // the variables followed: the shader's own float ones, and (SPV_REGS_IN) the inputs that may be relaxed
            if (!dp[x] || (w[dp[x]] & 0xffff) != 59 || !SPR_ID(rt[x]) || !(fl[rt[x]] & SPR_PF32)) continue;
            int in_ok = (regs & SPV_REGS_IN) && (fl[x] & SPR_IN) && (fl[x] & SPR_LOCN) && !(fl[x] & (SPR_BI | SPR_FLAT | SPR_HAD));
            if (((fl[x] & SPR_LOCAL) && !(fl[x] & SPR_DEPTH)) || in_ok) { fl[x] |= SPR_VT | SPR_H | SPR_VCN;
                uint32_t l = w[dp[x]] >> 16; if (l >= 5 && !(SPR_ID(w[dp[x] + 4]) && (fl[w[dp[x] + 4]] & SPR_CH))) fl[x] &= ~(uint32_t)SPR_H; }   // an initializer not exact in fp16
            if (rg && (fl[x] & SPR_IN) && (fl[x] & SPR_LOCN) && !(fl[x] & (SPR_BI | SPR_FLAT))) rg->in_all++;
            if (rg && SPR_OUTOK(x)) rg->out_all++;
        }
        for (size_t k = 0; k < ns; k++) {   // the values worked out, optimistic; what no fixed point can give
            size_t j = st[k]; uint32_t len = w[j] >> 16, op = w[j] & 0xffff;
            if (op == 62 && len >= 3) { uint32_t r = SPR_ROOT(w[j + 1]); if (r && (fl[r] & SPR_VT)) fl[r] |= SPR_STORED; continue; }
            if (op == 63 && len >= 3) {   // OpCopyMemory: the target's value unknown, the source's read whole
                uint32_t r = SPR_ROOT(w[j + 1]), r2 = SPR_ROOT(w[j + 2]); if (r) fl[r] &= ~(uint32_t)SPR_H; if (r2) fl[r2] &= ~(uint32_t)(SPR_VCN | (fl[r2] & SPR_IN ? SPR_H : 0)); continue; }
            if (op == 57) { for (uint32_t a = 4; a < len; a++) { uint32_t r = SPR_ROOT(w[j + a]); if (r && (fl[r] & SPR_IN)) fl[r] &= ~(uint32_t)SPR_H; } }   // an input handed to a call
            if (spv_relax_nores(op) || op == 248 || len < 3) continue;
            uint32_t t = w[j + 1], res = w[j + 2];
            if (!SPR_ID(res) || !SPR_ID(t)) continue;
            if (SPR_RELAXED(j, op, len)) { if (!(fl[res] & SPR_KEEP)) fl[res] |= SPR_H; continue; }
            int f32 = (fl[t] & SPR_F32) && !(fl[res] & SPR_KEEP);
            if (op == 61 && len >= 4) {
                uint32_t r = SPR_ROOT(w[j + 3]);
                if (r && (fl[r] & SPR_VT)) { if (fl[r] & SPR_IN) fl[r] |= SPR_STORED;   // (an input: read)
                    if (f32) fl[res] |= SPR_HC | SPR_H | SPR_CNC | SPR_CN; else fl[r] &= ~(uint32_t)(SPR_VCN | (fl[r] & SPR_IN ? SPR_H : 0)); }   // a kept load
                continue; }
            if (f32 && (op == 83 || op == 81 || op == 79 || op == 80 || op == 245)) fl[res] |= SPR_HC | SPR_H | SPR_CNC | SPR_CN;   // moves
            else if (f32 && op == 169 && len >= 6 && (regs & SPV_REGS_SEL)) fl[res] |= SPR_HC | SPR_H;   // OpSelect (H for its consumers' bookkeeping only: never decorated)
        }
        int settled = 0;
        for (int round = 0; round < 1000; round++) {
            ch = 0;
            for (size_t k = 0; k < ns; k++) {
                size_t j = st[k]; uint32_t len = w[j] >> 16, op = w[j] & 0xffff;
                if (op == 62 && len >= 3) {   // OpStore: the variable 16-bit only if the value is; the value consumed narrow only by a variable (not an output) whose loads all are
                    uint32_t r = SPR_ROOT(w[j + 1]), v = w[j + 2];
                    if (r && (fl[r] & SPR_VT) && !SPR_HV(v)) SPR_CLR(r, SPR_H);
                    if (SPR_ID(v) && (fl[v] & SPR_CNC) && (fl[v] & SPR_CN) && !(r && (fl[r] & SPR_VT) && (fl[r] & SPR_VCN) && !(fl[r] & (SPR_IN | SPR_OUT)))) SPR_CLR(v, SPR_CN);
                    continue; }
                int hasres = !spv_relax_nores(op) && op != 248 && len >= 3;
                uint32_t res = hasres ? w[j + 2] : 0;
                if (hasres && SPR_ID(res) && (fl[res] & SPR_HC) && (fl[res] & SPR_H)) {   // a value's rule
                    int h = 1;
                    if (op == 61) { uint32_t r = SPR_ROOT(w[j + 3]); h = r && (fl[r] & SPR_VT) && (fl[r] & SPR_H); }
                    else if (op == 169) h = SPR_HV(w[j + 4]) && SPR_HV(w[j + 5]);
                    else if (op == 83 || op == 81) h = SPR_HV(w[j + 3]);
                    else if (op == 79) h = SPR_HV(w[j + 3]) && SPR_HV(w[j + 4]);
                    else if (op == 80) { for (uint32_t a = 3; a < len; a++) if (!SPR_HV(w[j + a])) h = 0; }
                    else if (op == 245) { for (uint32_t a = 3; a < len; a += 2) if (!SPR_HV(w[j + a])) h = 0; }
                    if (!h) SPR_CLR(res, SPR_H);
                }
                if (op == 61 && SPR_ID(res) && (fl[res] & SPR_CNC) && !(fl[res] & SPR_CN)) {   // a load not consumed narrow: its variable's loads are not all, an input stays 32-bit
                    uint32_t r = SPR_ROOT(w[j + 3]); if (r && (fl[r] & SPR_VT)) { SPR_CLR(r, SPR_VCN); if (fl[r] & SPR_IN) SPR_CLR(r, SPR_H); } }
                // the uses: each operand that is a CN value, consumed narrow here or no more (a literal taken for an id only clears: on the safe side). Only the
                // relaxed arithmetic consumes narrow (it rounds its operands to fp16 anyway): not a select, a compare or an output, which would round an input
                // only because it is 16-bit itself
                uint32_t a0 = hasres ? 3 : 1;
                int relaxed_here = hasres && SPR_RELAXED(j, op, len);
                int mv_here = hasres && SPR_ID(res) && (fl[res] & SPR_CNC) && (fl[res] & SPR_CN) && op != 61;
                for (uint32_t a = a0; a < len; a++) {
                    uint32_t u = w[j + a]; if (!SPR_ID(u) || !(fl[u] & SPR_CNC) || !(fl[u] & SPR_CN)) continue;
                    int ok = (relaxed_here && a >= (op == 12 ? 5u : 3u)) ||
                             (mv_here && ((op == 83 || op == 81) ? a == 3 : op == 79 ? a == 3 || a == 4 : op == 245 ? (a & 1) : op == 80));
                    if (!ok) SPR_CLR(u, SPR_CN);
                }
            }
            if (!ch) { settled = 1; break; }
        }
        if (!settled) regs = 0;
    }
    // the decorations
    size_t q = 0; int nr = 0, nk = 0, nsel = 0, ncmp = 0, nin = 0, nout = 0;
    if (cap < at) return 0;
    for (size_t k = 0; k < at; k++) o[q++] = w[k];
    #define SPR_DEC(x) do { if (q + 3 > cap) return 0; o[q++] = (3u << 16) | 71; o[q++] = (x); o[q++] = 0; } while (0)
    for (size_t k = 0; k < ns; k++) {
        size_t j = st[k]; uint32_t len = w[j] >> 16, op = w[j] & 0xffff;
        int cand = (spv_relax_op(op) && len >= 4) || (op == 12 && len >= 5 && SPR_ID(w[j + 3]) && (fl[w[j + 3]] & SPR_GLSL) && spv_relax_glsl(w[j + 4]));
        if (!cand) {
            if (!regs || len < 3 || !SPR_ID(w[j + 2]) || (fl[w[j + 2]] & SPR_HAD)) continue;
            if (op == 169 && (fl[w[j + 2]] & SPR_HC) && (fl[w[j + 2]] & SPR_H)) nsel++;   // counted, not decorated (Mesa ignores it on a select: above)
            else if (SPR_ISCMP(op) && len >= 5 && SPR_CMPOK(j)) { SPR_DEC(w[j + 2]); ncmp++; }
            continue; }
        uint32_t t = w[j + 1], r = w[j + 2];
        if (!SPR_ID(t) || !SPR_ID(r) || !(fl[t] & SPR_F32) || (fl[r] & SPR_HAD)) continue;
        if (fl[r] & SPR_KEEP) { nk++; continue; }
        SPR_DEC(r); nr++;
    }
    if (regs) for (uint32_t x = 1; x < bound; x++) {   // the interface variables, and the registers counted
        if (!(fl[x] & SPR_VT)) continue;
        if ((fl[x] & SPR_IN) && (fl[x] & SPR_H) && (fl[x] & SPR_STORED)) { SPR_DEC(x); nin++; }
        else if ((regs & SPV_REGS_OUT) && SPR_OUTOK(x) && (fl[x] & SPR_H) && (fl[x] & SPR_STORED)) { SPR_DEC(x); nout++; }
        if (rg && (fl[x] & SPR_FVAR) && (fl[x] & SPR_STORED)) { if (fl[x] & SPR_H) rg->regs16++; else rg->regs32++; }
    }
    if (rg) { rg->sel = nsel; rg->cmp = ncmp; rg->in = nin; rg->out = nout; }
    #undef SPR_DEC
    #undef SPR_RELAXED
    #undef SPR_HV
    #undef SPR_CLR
    #undef SPR_ISCMP
    #undef SPR_CMPOK
    #undef SPR_OUTOK
    #undef SPR_MARK
    #undef SPR_CAST
    #undef SPR_ROOT
    #undef SPR_ID
    *relaxed = nr; *kept = nk;
    if (!(nr + ncmp + nin + nout) || q + (n - at) > cap) return 0;
    for (size_t k = at; k < n; k++) o[q++] = w[k];
    return q;
}
static size_t spv_relax(const uint32_t *w, size_t n, uint32_t *s, uint32_t *o, size_t cap, int loose, int *relaxed, int *kept) {
    return spv_relax_x(w, n, s, o, cap, loose, 0, relaxed, kept, NULL);
}
