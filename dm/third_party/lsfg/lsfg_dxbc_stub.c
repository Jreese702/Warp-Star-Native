// DroidPlay change: no DXBC translation. Lossless.dll carries its frame generation shaders as SPIR-V too (fp16 and fp32 variants), which lsfg_dll.c takes
// as they are; the translated DXBC path (DS Forever's lsfg_dxbc.cpp on DXVK's dxbc) makes SPIR-V 1.6 with the Vulkan memory model, which the host's Vulkan 1.1
// device does not take. A DLL without the SPIR-V variants is refused (LSFG_MISSING_SHADERS / LSFG_TRANSLATION_FAILED) and the host runs without frame generation
#include "lsfg_dxbc.h"

#include <stdlib.h>

bool lsfg_translate_dxbc(const uint8_t* bytecode, uint32_t size, uint32_t** out_words, uint32_t* out_word_count) {
    (void)bytecode; (void)size;
    if (out_words) *out_words = NULL;
    if (out_word_count) *out_word_count = 0;
    return false;
}

void lsfg_free_translated(uint32_t* words) { free(words); }
