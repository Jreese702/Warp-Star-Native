// Which components of each vertex input (by Location) a SPIR-V vertex shader reads: bit c of mask[l] set when component c of the input at location l may be read.
// A component is known read only through OpAccessChain / OpInBoundsAccessChain with a constant first index on the input variable; any other use of the variable (a whole
// load, a dynamic index, anything else naming it) counts as all four. A location with no input variable reads none (0).
// Why: gfx_vk_draw.inc binds a 32-bit attribute whose type differs from the shader input's (an R32_FLOAT stream read as uint) directly with the bit-identical integer or
// float format when the shader reads no component past the format's (va_cast): the register bits are the attribute's bits either way, and the components the format lacks
// (which the hardware sets to 0, 0, 1.0f and Vulkan to 0, 0, 1) are never read. Kirby Air Riders on an AYN Thor: about one such stream a race frame, over a compute
// dispatch's pending write, made the replay wait for the GPU (the CPU conversion needs the bytes).
#pragma once
#include <stdint.h>
#include <stddef.h>
#include <string.h>

static void spv_vinmask(const uint32_t *w, size_t n, uint8_t mask[16]) {
    memset(mask, 0, 16);
    if (n < 5 || w[0] != 0x07230203u) { memset(mask, 0xf, 16); return; }
    enum { MAXV = 64 };
    uint32_t var[MAXV], loc[MAXV]; int nv = 0;
    // pass 1: Location decorations and Input variables
    uint32_t dl_id[MAXV], dl_loc[MAXV]; int nd = 0, builtin_n = 0; uint32_t builtin[MAXV];
    for (size_t i = 5; i < n;) { uint32_t wc = w[i] >> 16, op = w[i] & 0xffff; if (!wc || i + wc > n) { memset(mask, 0xf, 16); return; }
        if (op == 71 && wc >= 4 && w[i + 2] == 30 && nd < MAXV) { dl_id[nd] = w[i + 1]; dl_loc[nd] = w[i + 3]; nd++; }   // OpDecorate id Location l
        if (op == 71 && wc >= 3 && w[i + 2] == 11 && builtin_n < MAXV) builtin[builtin_n++] = w[i + 1];                     // BuiltIn
        if (op == 59 && wc >= 4 && w[i + 3] == 1) {   // OpVariable type id Input
            uint32_t id = w[i + 2]; int bi = 0; for (int k = 0; k < builtin_n; k++) bi |= builtin[k] == id;
            for (int k = 0; k < nd && !bi; k++) if (dl_id[k] == id && dl_loc[k] < 16 && nv < MAXV) { var[nv] = id; loc[nv] = dl_loc[k]; nv++; } }
        i += wc; }
    if (!nv) return;
    // pass 2: every use. In logical addressing an Input variable is named only by instructions taking a pointer: the base of an access chain (precise when its first index is
    // a constant), a load or a copy of the pointee (all four), a pointer copied, selected or passed on (all four); other instructions' words are ids or literals that
    // cannot be the variable (a literal equal to its id must not count)
    for (size_t i = 5; i < n;) { uint32_t wc = w[i] >> 16, op = w[i] & 0xffff;
        for (int v = 0; v < nv; v++) {
            uint32_t id = var[v]; uint8_t *m = &mask[loc[v]];
            if ((op == 65 || op == 66) && wc >= 4 && w[i + 3] == id) {   // OpAccessChain / OpInBoundsAccessChain type id base idx...
                uint32_t val = 0xffffffffu;
                if (wc >= 5) { uint32_t ix = w[i + 4]; for (size_t j = 5; j < n;) { uint32_t c = w[j] >> 16, o = w[j] & 0xffff; if (!c) break; if (o == 43 && c == 4 && w[j + 2] == ix) { val = w[j + 3]; break; } j += c; } }
                *m |= val <= 3 ? (uint8_t)(1u << val) : 0xf; }
            else if ((op == 67 && wc >= 4 && w[i + 3] == id) ||                            // OpPtrAccessChain
                     (op == 61 && wc >= 4 && w[i + 3] == id) ||                            // OpLoad
                     ((op == 63 || op == 64) && wc >= 3 && (w[i + 1] == id || w[i + 2] == id)) ||   // OpCopyMemory(Sized)
                     (op == 62 && wc >= 3 && w[i + 2] == id) ||                            // OpStore of the pointer itself
                     (op == 83 && wc >= 4 && w[i + 3] == id)) *m = 0xf;                    // OpCopyObject
            else if (op == 57 || op == 245 || op == 169) { for (uint32_t q = 3; q < wc; q++) if (w[i + q] == id) { *m = 0xf; break; } }   // OpFunctionCall, OpPhi, OpSelect
        }
        i += wc; }
}
