// The numeric class each image of a module is read as: the Sampled Type of its OpTypeImage (float, signed or unsigned integer), by Binding number, for the replay's check
// of the views bound there (gfx_vk_draw.inc texel_check). Vulkan reads a texel buffer or a storage image through an image type whose class must be the view format's
// (float for UNORM, SNORM, SFLOAT, UFLOAT and sRGB, int for SINT, uint for UINT); otherwise what the shader reads is undefined, and Banana Native found Turnip on an AYN
// Thor's Adreno 740 turning integer data read through float-typed texel buffers into garbage counts (git.eden-emu.dev/moceure/BananaNative, docs/reference/shaders.md).
// The translator types every texture float, and an image float unless its declared format says otherwise (res.json "format"), so a format-less image over an integer
// texture, or a buffer texture over integer data, is read through the wrong class. Read only: the module is not changed. Self-contained (no libc), so that
// dm/tools/tests/test_spv_texty.py builds it alone.
// w[n]: the module. scratch: 2 x bound words (w[3]). bind[cap], cls[cap]: the Binding numbers of the UniformConstant variables of an image or sampled-image type (or an
// array of one) and their class, 'f' float, 's' int, 'u' uint, in the module's order. -> how many (at most cap); -1: not a module (or a broken one)
#pragma once
#include <stddef.h>
#include <stdint.h>

static int spv_texty(const uint32_t *w, size_t n, uint32_t *scratch, uint32_t *bind, char *cls, int cap) {
    if (n < 5 || w[0] != 0x07230203) return -1;
    uint32_t bound = w[3], *kind = scratch, *bnd = scratch + bound;   // kind: a scalar type's class; an image type's, and its sampled-image, array and pointer types': 0x100 | class. bnd: Binding + 1
    for (uint32_t i = 0; i < 2 * bound; i++) scratch[i] = 0;
    int k = 0;
#define ID(x) ((x) < bound)
    for (size_t i = 5; i < n; ) {
        uint32_t len = w[i] >> 16, op = w[i] & 0xffff; const uint32_t *x = w + i;
        if (!len || i + len > n) return -1;
        if (op == 54) break;   // OpFunction: every global variable is declared before it
        if (op == 71 && len == 4 && x[2] == 33 && ID(x[1])) bnd[x[1]] = x[3] + 1;   // OpDecorate Binding (the annotations come before the types)
        else if (op == 22 && len >= 3 && ID(x[1])) kind[x[1]] = 'f';   // OpTypeFloat
        else if (op == 21 && len == 4 && ID(x[1])) kind[x[1]] = x[3] ? 's' : 'u';   // OpTypeInt width signedness
        else if (op == 25 && len >= 9 && ID(x[1]) && ID(x[2]) && kind[x[2]] && kind[x[2]] < 0x100) kind[x[1]] = 0x100 | kind[x[2]];   // OpTypeImage result, sampled type, ...
        else if ((op == 27 || op == 28 || op == 29) && len >= 3 && ID(x[1]) && ID(x[2]) && kind[x[2]] >= 0x100) kind[x[1]] = kind[x[2]];   // OpTypeSampledImage, OpTypeArray, OpTypeRuntimeArray of one
        else if (op == 32 && len == 4 && x[2] == 0 && ID(x[1]) && ID(x[3]) && kind[x[3]] >= 0x100) kind[x[1]] = kind[x[3]];   // OpTypePointer UniformConstant to one
        else if (op == 59 && len >= 4 && x[3] == 0 && ID(x[1]) && ID(x[2]) && kind[x[1]] >= 0x100 && bnd[x[2]] && k < cap) { bind[k] = bnd[x[2]] - 1; cls[k++] = (char)(kind[x[1]] & 0xff); }   // OpVariable UniformConstant
        i += len;
    }
#undef ID
    return k;
}
