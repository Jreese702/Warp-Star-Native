// Texture arrays whose handles sit in one of the game's uniform buffers, read through the texture and sampler pools by ID instead of as descriptor arrays. Ryujinx's
// BindlessToArray turns a handle the shader indexes in c[3..17] into an array the translator sizes to every handle a 64 KB buffer holds, 8,192 elements (Program.cs
// QueryTextureArrayLengthFromBuffer), element e the handle at word w0 + 2 e of the bank. The replay resolves and writes such an array element by element for every draw
// (stage_textures, stage_set: the first TEX_ARR_MAX of them, spv_harr.h), and Kirby Air Riders has 2,541 shaders with one or two: that walk, the memo that skips it
// (tam_same) and the views behind it (vt_get_) were about 40% of the replay thread in a race on an AYN Thor. Banana Native reads them in the shader instead
// (vk_android_spv.py ubo_handle_tables), and so does this: every use of such an array becomes a read of its handle word from the bank's uniform block and a read of
// the texture and sampler pools by the IDs in it, which the replay keeps in one set for every shader (gfx_vk_pool.inc), so the CPU never touches the handles.
// For each array named in the spec (struct spv_hpool_arr: its binding, the binding of the uniform block of its bank, the handle word of element 0, the handle type and its
// sampler operand), each access chain into it becomes
//     w = (u32)index << 1 (+ w0);  w = UMin(w, 16383)            the handle's word in the bank, kept inside its 4,096 vec4 rows (the translator clamped the index to 8,191)
//     h = bank[w >> 2][w & 3]                                     the handle word (bitcast from the block's component type)
//     chain = &tpool[h & 0xfffff]                                 the texture pool by ID, an array of 2^20 images of the element's image type
// and for an array of combined image samplers also
//     sid = h >> 20 (type 0), sampler bank word w1 >> 20 (type 1), or the constant w1 (type 2)
//     schain = &spool[sid]                                        the sampler pool by ID, 4,096 samplers
// stage_set reads the same words the same way (gfx_vk_draw.inc: the texture ID from the handle word, the sampler ID from the separate word for type 1), so a pool element
// read here is the texture stage_set would have bound. Each load through the chain loads the image (and the sampler beside it), and an OpSampledImage of the two is made
// right before each use of the loaded value (a sampled image must be made in the block that uses it); an OpImage of it becomes a copy of the image.
// The pool variables are declared at set 0, bindings SPV_HPOOL_BIND + k: as spv_pool.h knows pools by their shape (an array of 2^20 images or 4,096 samplers), lm_code runs
// spv_pool right after this, and it moves them to the pool set, clamps the texture IDs to the pool's size, decorates the reads NonUniform, makes depth reads take the
// comparison samplers and adds the marks by which the host learns which IDs were read. Nothing of that is done here.
// A bank the module declares no uniform block for at all (the shader read it only through the handles: 1,080 of Kirby Air Riders' 2,541 such shaders) gets one, 4,096
// uvec4 rows at the array's descriptor set and the spec's binding, which the replay then binds as it binds the shader's other banks (gfx_vk_draw.inc hp_pick adds it).
// An array used other than as the base of a one-index access chain into it whose loads feed only image instructions, a binding the spec names for a bank that is
// something else than a block of 4,096 rows of 4 32-bit components, or a type 2 sampler past the pool's 4,096 are left as they are, and so is the whole module (SPV_HPOOL_FAIL, why in *info >> 8): the replay's layout of such a shader keeps the
// array, so no module of it may lose it. An array the spec names that the module does not have is skipped.
// Self-contained (no libc), like spv_pool.h, so that dm/tools/tests/test_spv_hpool.py builds it alone and runs it over a game's shaders on the PC.
#pragma once
#include <stddef.h>
#include <stdint.h>

enum { SPV_HPOOL_DONE = 1, SPV_HPOOL_FAIL = 2 };
// why a module was left as it is (*info >> 8 with SPV_HPOOL_FAIL)
enum { SPV_HPOOL_WHY_SHAPE = 1,   // the variable is no UniformConstant array of images or combined image samplers that a pool can hold (a buffer texture, a storage image)
       SPV_HPOOL_WHY_BLOCK,       // the bank's (or the type 1 sampler bank's) uniform block is not in the module, or not 4,096 rows of 4 32-bit components
       SPV_HPOOL_WHY_VAR_USE,     // the array is used other than as an access chain's base (loaded whole, passed to a function)
       SPV_HPOOL_WHY_CHAIN,       // an access chain into it with more than one index, or an index that is not a 32-bit integer
       SPV_HPOOL_WHY_PTR_USE,     // an element's pointer used other than by a load
       SPV_HPOOL_WHY_VAL_USE,     // a loaded element used other than by an image instruction (a phi, a select, a store, a call)
       SPV_HPOOL_WHY_TYPES,       // no 32-bit unsigned integer type in the module
       SPV_HPOOL_WHY_SID,         // a type 2 handle's sampler ID past the sampler pool
       SPV_HPOOL_WHY_BAD };       // a module this cannot read
#define SPV_HPOOL_MAX 8          // arrays a spec names at most
#define SPV_HPOOL_SCRATCH 9      // scratch words per id of the module's bound (w[3])
#define SPV_HPOOL_BIND 0x7000u   // the pool variables' bindings at set 0, until spv_pool moves them
// bind: the array's binding; cb_bind: the binding of the uniform block of its bank (declared when no variable has it); w0: the word of element 0's handle in it (element e at w0 + 2 e); ty: the handle type
// (0 the sampler ID in the same word, 1 in word w1 of the uniform block at sb_bind, 2 the constant w1)
struct spv_hpool_arr { uint32_t bind, cb_bind, w0, ty, w1, sb_bind; };

static size_t spv_hpool_put(uint32_t *o, size_t k, uint32_t op, const uint32_t *a, uint32_t na) { o[k++] = (na + 1) << 16 | op; for (uint32_t q = 0; q < na; q++) o[k++] = a[q]; return k; }
#define SPV_HPOOL_PUT(op, ...) do { const uint32_t a_[] = {__VA_ARGS__}; k = spv_hpool_put(o, k, (op), a_, (uint32_t)(sizeof a_ / sizeof *a_)); } while (0)
static int spv_hpool_glsl(const uint32_t *w, uint32_t nw) {   // a string operand of nw words is "GLSL.std.450"
    static const char s[] = "GLSL.std.450";
    for (uint32_t c = 0; c < sizeof s; c++) { if (c / 4 >= nw) return 0; if ((uint8_t)(w[c / 4] >> (8 * (c % 4))) != (uint8_t)s[c]) return 0; }
    return 1;
}
// Operand q of a function-body instruction that is a literal, not an id (spv_harr.h's list, and the image instructions' operand masks): a tracked id met there is no use
static int spv_hpool_literal(uint32_t op, uint32_t q) {
    switch (op) {
        case 12: return q == 4;                     // OpExtInst: the instruction number
        case 61: return q >= 4;                     // OpLoad: memory operands
        case 62: case 63: return q >= 3;            // OpStore, OpCopyMemory: memory operands
        case 79: case 82: return q >= 5;            // OpVectorShuffle components, OpCompositeInsert indices
        case 81: return q >= 4;                     // OpCompositeExtract indices
        case 246: return q >= 3;                    // OpLoopMerge: the control mask and its operands
        case 247: return q == 2;                    // OpSelectionMerge: the control mask
        case 250: return q >= 4;                    // OpBranchConditional: branch weights
        case 251: return q >= 3 && q % 2 == 1;      // OpSwitch: the case literals
        case 8: return 1;                           // OpLine
        case 87: case 88: case 91: case 92: case 95: case 98: case 305: case 306: case 309: case 310: case 313: case 320: return q == 5;   // image operands' mask
        case 89: case 90: case 93: case 94: case 96: case 97: case 307: case 308: case 311: case 312: case 314: case 315: return q == 6;
        case 99: return q == 4;                     // OpImageWrite's mask
        default: return 0;
    }
}
// Whether opcode op takes a loaded element (at word 3) as an image instruction does: a combined image sampler (comb) or an image
static int spv_hpool_use_ok(uint32_t op, int comb) {
    if (comb) switch (op) {
        case 87: case 88: case 89: case 90: case 91: case 92: case 93: case 94: case 96: case 97:   // samples, gathers
        case 100: case 105:                                                                         // OpImage, OpImageQueryLod
        case 305: case 306: case 307: case 308: case 309: case 310: case 311: case 312: case 314: case 315: return 1;   // their sparse forms
        default: return 0;
    }
    switch (op) {
        case 86: case 95: case 98: case 103: case 104: case 106: case 107: case 313: case 320: return 1;   // OpSampledImage, fetch, read, queries, sparse fetch and read
        default: return 0;
    }
}

static uint32_t spv_hpool_c(uint32_t *cv, uint32_t *cid, int *nc, uint32_t *nb, uint32_t v) {   // the id of a new 32-bit unsigned constant of value v (one per value)
    for (int c = 0; c < *nc; c++) if (cv[c] == v) return cid[c];
    cv[*nc] = v; cid[*nc] = (*nb)++; return cid[(*nc)++];
}

// w[n]: the module. arr[na]: the arrays to read through the pools. scratch: SPV_HPOOL_SCRATCH × bound words. o[cap]: the result. → its word count, or 0: *info 0 (none of
// the arrays in the module, or with *need set: o too small, *need the size to give; o NULL and cap 0 ask whether it applies), SPV_HPOOL_FAIL | why << 8 (left as it is).
// *info SPV_HPOOL_DONE when rewritten
static size_t spv_hpool(const uint32_t *w, size_t n, const struct spv_hpool_arr *arr, int na, uint32_t *scratch, uint32_t *o, size_t cap, size_t *need, int *info) {
    enum { F_VAR = 1, F_AC = 2, F_LD = 4, F_EP = 8 };
    *info = 0; *need = 0;
    if (n < 5 || w[0] != 0x07230203 || na <= 0 || na > SPV_HPOOL_MAX) return 0;
    uint32_t bound = w[3], ver = w[1];
    uint32_t *def = scratch, *a1 = scratch + bound, *a2 = scratch + 2 * (size_t)bound, *fl = scratch + 3 * (size_t)bound, *x1 = scratch + 4 * (size_t)bound,
             *x2 = scratch + 5 * (size_t)bound, *x3 = scratch + 6 * (size_t)bound, *bnd = scratch + 7 * (size_t)bound, *dset = scratch + 8 * (size_t)bound;
    for (size_t i = 0; i < SPV_HPOOL_SCRATCH * (size_t)bound; i++) scratch[i] = 0;
#define ID(x) ((x) && (x) < bound)
#define HP_FAIL(r) do { *info = SPV_HPOOL_FAIL | (r) << 8; return 0; } while (0)
    // The globals: the GLSL.std.450 import, bindings, types, constants, variables
    uint32_t glsl = 0, tu = 0, ti = 0, tsmp = 0, fn0 = 0, nep = 0, tuv4 = 0;
    for (size_t i = 5; i < n; ) {
        uint32_t l = w[i] >> 16, op = w[i] & 0xffff;
        if (!l || i + l > n) return 0;
        if (op == 54) { fn0 = (uint32_t)i; break; }
        switch (op) {
            case 15: nep++; break;
            case 11: if (l > 2 && ID(w[i + 1]) && spv_hpool_glsl(w + i + 2, l - 2)) glsl = w[i + 1]; break;
            case 71: if (l > 3 && ID(w[i + 1]) && w[i + 2] == 33) bnd[w[i + 1]] = w[i + 3] + 1;   // Binding, DescriptorSet, + 1 so that 0 is none
                     if (l > 3 && ID(w[i + 1]) && w[i + 2] == 34) dset[w[i + 1]] = w[i + 3] + 1; break;
            case 21: if (l > 3 && ID(w[i + 1])) { def[w[i + 1]] = op; a1[w[i + 1]] = w[i + 2]; a2[w[i + 1]] = w[i + 3];
                         if (w[i + 2] == 32 && !w[i + 3] && !tu) tu = w[i + 1]; if (w[i + 2] == 32 && w[i + 3] == 1 && !ti) ti = w[i + 1]; } break;
            case 22: if (l > 2 && ID(w[i + 1])) { def[w[i + 1]] = op; a1[w[i + 1]] = w[i + 2]; } break;   // OpTypeFloat width
            case 23: case 28: case 32: if (l > 3 && ID(w[i + 1])) { def[w[i + 1]] = op; a1[w[i + 1]] = w[i + 2]; a2[w[i + 1]] = w[i + 3];   // vector comp n; array elem length; pointer class type
                         if (op == 23 && tu && w[i + 2] == tu && w[i + 3] == 4 && !tuv4) tuv4 = w[i + 1]; } break;
            case 25: if (l > 8 && ID(w[i + 1])) { def[w[i + 1]] = op; a1[w[i + 1]] = (w[i + 3] & 15) | (w[i + 4] & 15) << 4 | (w[i + 5] & 1) << 8 | (w[i + 6] & 1) << 12 | (w[i + 7] & 3) << 16; } break;
            case 26: if (l > 1 && ID(w[i + 1])) { def[w[i + 1]] = op; if (!tsmp) tsmp = w[i + 1]; } break;
            case 27: if (l > 2 && ID(w[i + 1])) { def[w[i + 1]] = op; a1[w[i + 1]] = w[i + 2]; } break;   // OpTypeSampledImage image
            case 30: if (l > 1 && ID(w[i + 1])) { def[w[i + 1]] = op; a1[w[i + 1]] = l > 2 ? w[i + 2] : 0; a2[w[i + 1]] = l - 2; } break;   // OpTypeStruct: first member, members
            case 43: if (l > 3 && ID(w[i + 2])) { def[w[i + 2]] = op; a1[w[i + 2]] = w[i + 1]; a2[w[i + 2]] = w[i + 3]; } break;   // OpConstant type id value (its low word)
            case 59: if (l > 3 && ID(w[i + 2])) { def[w[i + 2]] = op; a1[w[i + 2]] = w[i + 1]; a2[w[i + 2]] = w[i + 3]; } break;   // OpVariable pointer id class
            default: break;
        }
        i += l;
    }
    // The arrays the spec names, their banks' uniform blocks
    struct { uint32_t var, el, img, comb, blk, bsc, sblk, ssc; } sp[SPV_HPOOL_MAX];
    uint32_t nbb[2 * SPV_HPOOL_MAX], nbs[2 * SPV_HPOOL_MAX], nbv[2 * SPV_HPOOL_MAX]; int nnb = 0;   // the blocks to declare: binding, descriptor set, variable
    int ns = 0;
    for (int k = 0; k < na; k++) {
        uint32_t v = 0;
        for (uint32_t q = 1; q < bound && !v; q++) if (def[q] == 59 && a2[q] == 0 && bnd[q] == arr[k].bind + 1 && !(fl[q] & F_VAR)) v = q;
        if (!v) continue;   // not in this module
        uint32_t pt = a1[v], at = ID(pt) && def[pt] == 32 ? a2[pt] : 0, el = ID(at) && def[at] == 28 ? a1[at] : 0, img = 0, comb = 0;
        if (ID(el) && def[el] == 27) { comb = 1; img = a1[el]; } else if (ID(el) && def[el] == 25) img = el;
        if (!ID(img) || def[img] != 25 || ((a1[img] >> 16) & 3) != 1 || (a1[img] & 15) == 5 || (a1[img] & 15) == 6) HP_FAIL(SPV_HPOOL_WHY_SHAPE);
        if (comb && arr[k].ty > 2) HP_FAIL(SPV_HPOOL_WHY_SHAPE);
        if (comb && arr[k].ty == 2 && arr[k].w1 >= 4096) HP_FAIL(SPV_HPOOL_WHY_SID);
        uint32_t bb[2] = {arr[k].cb_bind, arr[k].sb_bind}, bv[2] = {0, 0}, bs[2] = {0, 0};
        for (int j = 0; j < (comb && arr[k].ty == 1 ? 2 : 1); j++) {   // a Uniform variable: a struct of one array of 4,096 vectors of 4 32-bit components
            int named = 0;
            for (uint32_t q = 1; q < bound && !bv[j]; q++) {
                if (def[q] != 59 || bnd[q] != bb[j] + 1) continue;
                named = 1;
                uint32_t p = a1[q], st = ID(p) && def[p] == 32 ? a2[p] : 0, ar = ID(st) && def[st] == 30 && a2[st] == 1 ? a1[st] : 0;
                uint32_t vec = ID(ar) && def[ar] == 28 ? a1[ar] : 0, ln = ID(ar) ? a2[ar] : 0, sc = ID(vec) && def[vec] == 23 && a2[vec] == 4 ? a1[vec] : 0;
                if (a2[q] != 2 || !ID(ln) || def[ln] != 43 || a2[ln] != 4096 || !ID(sc) || (def[sc] != 21 && def[sc] != 22) || a1[sc] != 32) continue;
                bv[j] = q; bs[j] = sc;
            }
            if (bv[j]) continue;
            if (named || !dset[v]) HP_FAIL(SPV_HPOOL_WHY_BLOCK);   // the binding is something else's, or the array has no set to put a block beside
            int q = 0; while (q < nnb && nbb[q] != bb[j]) q++;   // none at that binding: one is declared (its variable's id below)
            if (q == nnb) { nbb[q] = bb[j]; nbs[q] = dset[v] - 1; nnb++; }
            bv[j] = 0x80000000u | (uint32_t)q;
        }
        fl[v] |= F_VAR; x1[v] = (uint32_t)ns;
        sp[ns].var = v; sp[ns].el = el; sp[ns].img = img; sp[ns].comb = comb; sp[ns].blk = bv[0]; sp[ns].bsc = bs[0]; sp[ns].sblk = bv[1]; sp[ns].ssc = bs[1];
        x2[v] = (uint32_t)k;   // the spec's entry
        ns++;
    }
    if (!ns) return 0;
    if (!fn0) HP_FAIL(SPV_HPOOL_WHY_BAD);
    if (!tu) HP_FAIL(SPV_HPOOL_WHY_TYPES);
    // The function bodies: each use of such an array the base of a one-index access chain, each chain's pointer loaded, each loaded element used by image instructions
    uint32_t nac = 0, nld = 0, nuse = 0;
    for (size_t i = fn0; i < n; ) {
        uint32_t l = w[i] >> 16, op = w[i] & 0xffff;
        if (!l || i + l > n) HP_FAIL(SPV_HPOOL_WHY_BAD);
        switch (op) {   // result types, for the indices' types (spv_pool.h's list, and function parameters and integer arithmetic)
            case 1: case 12: case 55: case 57: case 61: case 65: case 66: case 67: case 81: case 83: case 86: case 100: case 109: case 110: case 111: case 112: case 113: case 114:
            case 124: case 126: case 128: case 130: case 132: case 134: case 135: case 137: case 138: case 139: case 169: case 194: case 195: case 196: case 197: case 198: case 199: case 200: case 245:
                if (l > 2 && ID(w[i + 2])) a1[w[i + 2]] = w[i + 1]; break;
            default: break;
        }
        int chain = (op == 65 || op == 66) && l > 3 && ID(w[i + 3]) && (fl[w[i + 3]] & F_VAR);
        for (uint32_t q = 1; q < l; q++) {
            uint32_t id = w[i + q];
            if (!ID(id) || spv_hpool_literal(op, q)) continue;
            if ((fl[id] & F_VAR) && !(chain && q == 3)) HP_FAIL(SPV_HPOOL_WHY_VAR_USE);
            if ((fl[id] & F_AC) && !(op == 61 && q == 3)) HP_FAIL(SPV_HPOOL_WHY_PTR_USE);
            if (fl[id] & F_LD) { if (q != 3 || !spv_hpool_use_ok(op, (int)sp[x2[id]].comb)) HP_FAIL(SPV_HPOOL_WHY_VAL_USE); nuse++; }
        }
        if (chain) {
            uint32_t r = w[i + 2];
            if (l != 5 || !ID(r) || !ID(w[i + 4])) HP_FAIL(SPV_HPOOL_WHY_CHAIN);   // one index: the element
            uint32_t it = a1[w[i + 4]];
            if (!(it == tu || (ti && it == ti))) HP_FAIL(SPV_HPOOL_WHY_CHAIN);
            fl[r] |= F_AC; x1[r] = w[i + 4]; x2[r] = x1[w[i + 3]]; nac++;
        }
        if (op == 61 && l > 3 && ID(w[i + 2]) && ID(w[i + 3]) && (fl[w[i + 3]] & F_AC)) { fl[w[i + 2]] |= F_LD; x2[w[i + 2]] = x2[w[i + 3]]; nld++; }
        i += l;
    }
    // The new ids: constants, the pools' array, pointer and variable per image type and for the samplers, the blocks' component pointers
    uint32_t nb = bound, new_glsl = glsl ? 0 : nb++, new_smp = 0;
    if (!glsl) glsl = new_glsl;
    int anycomb = 0; for (int k = 0; k < ns; k++) anycomb |= (int)sp[k].comb;
    if (anycomb && !tsmp) tsmp = new_smp = nb++;
    uint32_t cv[48], cid[48]; int nc = 0;
#define HP_C(val) spv_hpool_c(cv, cid, &nc, &nb, (val))   // (at most 9 + 3 per array: 33)
    uint32_t c0 = HP_C(0), c1 = HP_C(1), c2 = HP_C(2), c3 = HP_C(3), c20 = HP_C(20), cmask = HP_C(0xfffffu), cwmax = HP_C(16383), cimg = HP_C(1u << 20), csmp = anycomb ? HP_C(4096) : 0;
    uint32_t cw0[SPV_HPOOL_MAX] = {0}, cs1[SPV_HPOOL_MAX] = {0}, cs2[SPV_HPOOL_MAX] = {0};
    for (int k = 0; k < ns; k++) {
        const struct spv_hpool_arr *a = &arr[x2[sp[k].var]];
        if (a->w0) cw0[k] = HP_C(a->w0);
        if (sp[k].comb && a->ty == 1) { cs1[k] = HP_C(a->w1 >> 2); cs2[k] = HP_C(a->w1 & 3); }
        if (sp[k].comb && a->ty == 2) cs1[k] = HP_C(a->w1);
    }
    uint32_t nv4 = 0, narr = 0, nst = 0, npst = 0;   // the declared blocks' types: uvec4 (when the module has none), its array of 4,096, the struct, its pointer
    if (nnb) { if (!tuv4) tuv4 = nv4 = nb++; narr = nb++; nst = nb++; npst = nb++; HP_C(4096); for (int q = 0; q < nnb; q++) nbv[q] = nb++; }
    for (int k = 0; k < ns; k++) {
        if (sp[k].blk & 0x80000000u) { sp[k].blk = nbv[sp[k].blk & 0xff]; sp[k].bsc = tu; }
        if (sp[k].sblk & 0x80000000u) { sp[k].sblk = nbv[sp[k].sblk & 0xff]; sp[k].ssc = tu; }
    }
    uint32_t it_img[SPV_HPOOL_MAX], it_arr[SPV_HPOOL_MAX], it_pa[SPV_HPOOL_MAX], it_pe[SPV_HPOOL_MAX], it_var[SPV_HPOOL_MAX]; int nit = 0;
    uint32_t tvar[SPV_HPOOL_MAX], tpe[SPV_HPOOL_MAX];
    for (int k = 0; k < ns; k++) {
        int j = 0; while (j < nit && it_img[j] != sp[k].img) j++;
        if (j == nit) { it_img[j] = sp[k].img; it_arr[j] = nb++; it_pa[j] = nb++; it_pe[j] = nb++; it_var[j] = nb++; nit++; }
        tvar[k] = it_var[j]; tpe[k] = it_pe[j];
    }
    uint32_t s_arr = 0, s_pa = 0, s_pe = 0, s_var = 0;
    if (anycomb) { s_arr = nb++; s_pa = nb++; s_pe = nb++; s_var = nb++; }
    uint32_t sc_t[2 * SPV_HPOOL_MAX], sc_p[2 * SPV_HPOOL_MAX]; int nsc = 0;
    uint32_t bpe[SPV_HPOOL_MAX], spe[SPV_HPOOL_MAX];
    for (int k = 0; k < ns; k++) for (int j = 0; j < 2; j++) {
        uint32_t t = j ? sp[k].ssc : sp[k].bsc; if (!t) { spe[k] = 0; continue; }
        int q = 0; while (q < nsc && sc_t[q] != t) q++;
        if (q == nsc) { sc_t[q] = t; sc_p[q] = nb++; nsc++; }
        if (j) spe[k] = sc_p[q]; else bpe[k] = sc_p[q];
    }
    uint32_t blks[2 * SPV_HPOOL_MAX]; int nblk = 0;   // the uniform blocks read (SPIR-V 1.4: in the entry points' interfaces)
    for (int k = 0; k < ns; k++) for (int j = 0; j < 2; j++) {
        uint32_t b = j ? sp[k].sblk : sp[k].blk; if (!b) continue;
        int q = 0; while (q < nblk && blks[q] != b) q++;
        if (q == nblk) blks[nblk++] = b;
    }
    size_t room = n + 96 * (size_t)nac + 10 * (size_t)nld + 6 * (size_t)nuse + 4 * (size_t)nc + 16 * (size_t)nit + 16 + 6 * (size_t)nsc + 8 * (size_t)(nit + 1)
                + (size_t)nep * (size_t)(nit + 1 + nblk) + 32 + 20 * (size_t)nnb + 64;
    if (cap < room) { *need = room; *info = 0; return 0; }
    // The module again, rewritten
    size_t k = 0; for (int q = 0; q < 5; q++) o[k++] = w[q];
    int glsl_done = !new_glsl, decos_done = 0, tail_done = 0;
    for (size_t i = 5; i < n; ) {
        uint32_t l = w[i] >> 16, op = w[i] & 0xffff;
        if (!glsl_done && op != 17 && op != 10 && op != 11) {   // before OpMemoryModel
            o[k++] = 6u << 16 | 11; o[k++] = glsl; o[k++] = 0x4c534c47; o[k++] = 0x6474732e; o[k++] = 0x3035342e; o[k++] = 0; glsl_done = 1; }   // "GLSL.std.450"
        if (!decos_done && ((op >= 19 && op <= 39) || op == 41 || op == 42 || op == 43 || op == 44 || op == 45 || op == 46 || op == 59 || op == 1 || op == 54 || op == 322 || op == 4472)) {
            uint32_t b = SPV_HPOOL_BIND;   // the pools at set 0, bindings from SPV_HPOOL_BIND: spv_pool.h moves them to the pool set
            for (int j = 0; j < nit; j++) { SPV_HPOOL_PUT(71, it_var[j], 34, 0); SPV_HPOOL_PUT(71, it_var[j], 33, b++); }
            if (anycomb) { SPV_HPOOL_PUT(71, s_var, 34, 0); SPV_HPOOL_PUT(71, s_var, 33, b++); }
            if (nnb) { SPV_HPOOL_PUT(71, narr, 6, 16); SPV_HPOOL_PUT(71, nst, 2); SPV_HPOOL_PUT(72, nst, 0, 35, 0); }   // ArrayStride 16, Block, Offset 0
            for (int q = 0; q < nnb; q++) { SPV_HPOOL_PUT(71, nbv[q], 34, nbs[q]); SPV_HPOOL_PUT(71, nbv[q], 33, nbb[q]); }
            decos_done = 1;
        }
        if (!tail_done && op == 54) {   // the end of the globals: the sampler type, the constants, the pools, the blocks' component pointers
            if (new_smp) SPV_HPOOL_PUT(26, new_smp);
            for (int c = 0; c < nc; c++) SPV_HPOOL_PUT(43, tu, cid[c], cv[c]);
            for (int j = 0; j < nit; j++) { SPV_HPOOL_PUT(28, it_arr[j], it_img[j], cimg); SPV_HPOOL_PUT(32, it_pa[j], 0, it_arr[j]); SPV_HPOOL_PUT(32, it_pe[j], 0, it_img[j]); SPV_HPOOL_PUT(59, it_pa[j], it_var[j], 0); }
            if (anycomb) { SPV_HPOOL_PUT(28, s_arr, tsmp, csmp); SPV_HPOOL_PUT(32, s_pa, 0, s_arr); SPV_HPOOL_PUT(32, s_pe, 0, tsmp); SPV_HPOOL_PUT(59, s_pa, s_var, 0); }
            for (int q = 0; q < nsc; q++) SPV_HPOOL_PUT(32, sc_p[q], 2, sc_t[q]);
            if (nnb) {
                if (nv4) SPV_HPOOL_PUT(23, nv4, tu, 4);
                SPV_HPOOL_PUT(28, narr, tuv4, HP_C(4096)); SPV_HPOOL_PUT(30, nst, narr); SPV_HPOOL_PUT(32, npst, 2, nst);
                for (int q = 0; q < nnb; q++) SPV_HPOOL_PUT(59, npst, nbv[q], 2);
            }
            tail_done = 1;
        }
        if ((op == 71 || op == 5 || op == 332 || op == 5632) && l > 1 && ID(w[i + 1]) && (fl[w[i + 1]] & F_VAR)) { i += l; continue; }   // the arrays' names and decorations
        if (op == 59 && i < fn0 && l > 2 && ID(w[i + 2]) && (fl[w[i + 2]] & F_VAR)) { i += l; continue; }   // the arrays
        if (op == 15 && ver >= 0x00010400 && l > 3) {   // SPIR-V 1.4: the interface lists every global variable the entry point uses
            uint32_t s0 = 3; while (s0 < l) { uint32_t x = w[i + s0++]; if (!(x & 0xff) || !(x & 0xff00) || !(x & 0xff0000) || !(x & 0xff000000)) break; }   // past the name
            size_t at = k; o[k++] = 0;
            for (uint32_t q = 1; q < s0; q++) o[k++] = w[i + q];
            for (uint32_t q = s0; q < l; q++) { uint32_t x = w[i + q]; if (ID(x) && (fl[x] & F_VAR)) continue; if (ID(x)) fl[x] |= F_EP; o[k++] = x; }
            for (int j = 0; j < nit; j++) o[k++] = it_var[j];
            if (anycomb) o[k++] = s_var;
            for (int q = 0; q < nblk; q++) if (!(fl[blks[q]] & F_EP)) o[k++] = blks[q];
            for (uint32_t q = s0; q < l; q++) if (ID(w[i + q])) fl[w[i + q]] &= ~(uint32_t)F_EP;
            o[at] = (uint32_t)(k - at) << 16 | 15;
            i += l; continue;
        }
        if ((op == 65 || op == 66) && l == 5 && ID(w[i + 2]) && (fl[w[i + 2]] & F_AC)) {   // an element's pointer: its handle read, the pools indexed by its IDs
            uint32_t r = w[i + 2], idx = x1[r], e = x2[r], it = a1[idx];
            const struct spv_hpool_arr *a = &arr[x2[sp[e].var]];
            uint32_t ku = idx;
            if (it != tu) { ku = nb++; SPV_HPOOL_PUT(124, tu, ku, idx); }
            uint32_t t1 = nb++; SPV_HPOOL_PUT(196, tu, t1, ku, c1);
            if (cw0[e]) { uint32_t t2 = nb++; SPV_HPOOL_PUT(128, tu, t2, t1, cw0[e]); t1 = t2; }
            uint32_t wc = nb++, rw = nb++, cw = nb++, p = nb++, hv = nb++;
            SPV_HPOOL_PUT(12, tu, wc, glsl, 38, t1, cwmax);   // UMin: inside the block's 16,384 words
            SPV_HPOOL_PUT(194, tu, rw, wc, c2); SPV_HPOOL_PUT(199, tu, cw, wc, c3);
            SPV_HPOOL_PUT(65, bpe[e], p, sp[e].blk, c0, rw, cw); SPV_HPOOL_PUT(61, sp[e].bsc, hv, p);
            uint32_t h = hv; if (sp[e].bsc != tu) { h = nb++; SPV_HPOOL_PUT(124, tu, h, hv); }
            uint32_t tid = nb++; SPV_HPOOL_PUT(199, tu, tid, h, cmask);
            SPV_HPOOL_PUT(op, tpe[e], r, tvar[e], tid);
            if (sp[e].comb) {
                uint32_t sid;
                if (a->ty == 2) sid = cs1[e];
                else {
                    uint32_t sw = h;
                    if (a->ty == 1) {   // the sampler's word, at w1 of its bank
                        uint32_t p2 = nb++, sv = nb++; SPV_HPOOL_PUT(65, spe[e], p2, sp[e].sblk, c0, cs1[e], cs2[e]); SPV_HPOOL_PUT(61, sp[e].ssc, sv, p2); sw = sv;
                        if (sp[e].ssc != tu) { sw = nb++; SPV_HPOOL_PUT(124, tu, sw, sv); }
                    }
                    sid = nb++; SPV_HPOOL_PUT(194, tu, sid, sw, c20);
                }
                x3[r] = nb++; SPV_HPOOL_PUT(op, s_pe, x3[r], s_var, sid);
            }
            i += l; continue;
        }
        if (op == 61 && l > 3 && ID(w[i + 2]) && (fl[w[i + 2]] & F_LD)) {   // an element loaded: the image (the same id), and the sampler beside it
            uint32_t L = w[i + 2], r = w[i + 3], e = x2[L];
            o[k++] = w[i]; o[k++] = sp[e].img; o[k++] = L; for (uint32_t q = 3; q < l; q++) o[k++] = w[i + q];
            if (sp[e].comb) { x1[L] = nb++; SPV_HPOOL_PUT(61, tsmp, x1[L], x3[r]); }
            i += l; continue;
        }
        if (l > 3 && i > fn0 && ID(w[i + 3]) && (fl[w[i + 3]] & F_LD) && sp[x2[w[i + 3]]].comb && spv_hpool_use_ok(op, 1)) {   // a use of a loaded combined element: made again right before it
            uint32_t L = w[i + 3], e = x2[L];
            if (op == 100) { SPV_HPOOL_PUT(83, w[i + 1], w[i + 2], L); i += l; continue; }   // OpImage: the image itself
            uint32_t si = nb++; SPV_HPOOL_PUT(86, sp[e].el, si, L, x1[L]);
            o[k++] = w[i]; o[k++] = w[i + 1]; o[k++] = w[i + 2]; o[k++] = si; for (uint32_t q = 4; q < l; q++) o[k++] = w[i + q];
            i += l; continue;
        }
        for (uint32_t q = 0; q < l; q++) o[k++] = w[i + q];
        i += l;
    }
    if (!tail_done || !decos_done || k > cap) HP_FAIL(SPV_HPOOL_WHY_BAD);
    o[3] = nb;
    *info = SPV_HPOOL_DONE;
#undef HP_C
#undef HP_FAIL
#undef ID
    return k;
}
#undef SPV_HPOOL_PUT
