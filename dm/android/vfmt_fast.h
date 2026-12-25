// A run of vertex attribute elements to their four registers each (gfx_vk_draw.inc bind_vbufs), as vfmt_regs makes them one at a time: the format's kind and bits decided once
// for the run instead of per component, each component's conversion inlined. Kinds 0-6 (unorm, snorm, uint, sint, float, uint-to-float, sint-to-float) in 8, 16 or 32 bits;
// the packed ones (RGB10A2, R11G11B10F) go through vfmt_regs per element. The same arithmetic as vfmt_regs, so the same bits (dm/tools/tests/test_vfmt_fast.py compares them).
// Why: vfmt_regs was 9% of Kirby Air Riders' replay thread in a race on an AYN Thor (2026-11-20), converting whole buffers again whenever their pages changed.
// Needs vfmt_regs and half_f (defined before it is included) and memcpy (string.h, included by its includer).
#pragma once
#include <stdint.h>

static void vfmt_run(int kind, int bits, int n, const uint8_t *src, uint64_t stride, uint64_t count, uint32_t *out) {
    if (kind > 6 || n < 1 || n > 4 || (bits != 8 && bits != 16 && bits != 32)) {
        for (uint64_t v = 0; v < count; v++) vfmt_regs(kind, bits, n, src + v * stride, out + v * 4);
        return;
    }
    const uint32_t one = 0x3f800000u;   // 1.0f
    const int ftype = !(kind == 2 || kind == 3);   // vfmt_class: 'u' / 's' for 2 / 3, else 'f'
    const uint32_t w3 = ftype ? one : 1;
    const float umax = (float)((1ull << bits) - 1), smax = (float)((1ull << (bits - 1)) - 1);
    #define VF_LOOP(READ, CONV) \
        for (uint64_t v = 0; v < count; v++) { const uint8_t *s = src + v * stride; uint32_t *o = out + v * 4; o[0] = o[1] = o[2] = 0; o[3] = w3; \
            for (int c = 0; c < n; c++) { READ; CONV; } }
    #define RD8   uint64_t u = s[c]; int64_t sv = (int8_t)s[c]; (void)u; (void)sv
    #define RD16  uint16_t h_; memcpy(&h_, s + 2 * c, 2); uint64_t u = h_; int64_t sv = (int16_t)h_; (void)u; (void)sv
    #define RD32  uint32_t w_; memcpy(&w_, s + 4 * c, 4); uint64_t u = w_; int64_t sv = (int32_t)w_; (void)u; (void)sv
    #define F(x)  { float f_ = (x); memcpy(&o[c], &f_, 4); }
    switch (kind * 64 + bits) {
        case 0 * 64 + 8:  VF_LOOP(RD8,  F((float)u / umax)) break;
        case 0 * 64 + 16: VF_LOOP(RD16, F((float)u / umax)) break;
        case 0 * 64 + 32: VF_LOOP(RD32, F((float)u / umax)) break;
        case 1 * 64 + 8:  VF_LOOP(RD8,  { float fv = (float)sv / smax; if (fv < -1) fv = -1; F(fv) }) break;
        case 1 * 64 + 16: VF_LOOP(RD16, { float fv = (float)sv / smax; if (fv < -1) fv = -1; F(fv) }) break;
        case 1 * 64 + 32: VF_LOOP(RD32, { float fv = (float)sv / smax; if (fv < -1) fv = -1; F(fv) }) break;
        case 2 * 64 + 8:  VF_LOOP(RD8,  o[c] = (uint32_t)(int64_t)u) break;
        case 2 * 64 + 16: VF_LOOP(RD16, o[c] = (uint32_t)(int64_t)u) break;
        case 2 * 64 + 32: VF_LOOP(RD32, o[c] = (uint32_t)(int64_t)u) break;
        case 3 * 64 + 8:  VF_LOOP(RD8,  o[c] = (uint32_t)sv) break;
        case 3 * 64 + 16: VF_LOOP(RD16, o[c] = (uint32_t)sv) break;
        case 3 * 64 + 32: VF_LOOP(RD32, o[c] = (uint32_t)sv) break;
        case 4 * 64 + 16: VF_LOOP(RD16, F(half_f((uint16_t)u))) break;
        case 4 * 64 + 32: VF_LOOP(RD32, o[c] = (uint32_t)u) break;   // float32: its bits
        case 5 * 64 + 8:  VF_LOOP(RD8,  F((float)u)) break;
        case 5 * 64 + 16: VF_LOOP(RD16, F((float)u)) break;
        case 5 * 64 + 32: VF_LOOP(RD32, F((float)u)) break;
        case 6 * 64 + 8:  VF_LOOP(RD8,  F((float)sv)) break;
        case 6 * 64 + 16: VF_LOOP(RD16, F((float)sv)) break;
        case 6 * 64 + 32: VF_LOOP(RD32, F((float)sv)) break;
        default: for (uint64_t v = 0; v < count; v++) vfmt_regs(kind, bits, n, src + v * stride, out + v * 4); break;   // (float8: none in NVN)
    }
    #undef VF_LOOP
    #undef RD8
    #undef RD16
    #undef RD32
    #undef F
}
