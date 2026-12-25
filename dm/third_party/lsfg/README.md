# lsfg: Lossless Scaling frame generation passes

Where it came from: DS Forever 1.0.x (a GameNative fork, commit `593abfbd`), `app/src/main/cpp/lsfg/`. That code is the Eden Emulator project's port of
lsfg-vk (PancakeTAS and contributors, https://github.com/PancakeTAS/lsfg-vk), adapted by WinNative and DS Forever. License: GPL-3.0-or-later (`LICENSE`;
the SPDX lines in the files name their authors).

What it does here: the Android host's frame generation (`DM_FRAMEGEN=2`, `dm/android/front_fg.inc`): a frame made between each two of the game's.
The compute shaders are not in this repository: they are read at run time out of the player's own `Lossless.dll` (Lossless Scaling, on Steam), which the
player puts beside `env.txt`, into a shader cache beside it (`lossless_fp16.lsfgcache` / `lossless_fp32.lsfgcache`).

Local changes:

- `lsfg_log.h`, `lsfg_log.c` (new): the log lines go to the host's stderr (logcat and log.txt, with `[framegen]`), not `__android_log_print`; the three files
  that logged include it.
- `lsfg_dxbc_stub.c` (new) in place of `lsfg_dxbc.cpp`: no DXBC translation (it needs DXVK's dxbc, and makes SPIR-V 1.6 with the Vulkan memory model, which the
  host's Vulkan 1.1 device does not take). Lossless.dll carries the shaders as SPIR-V 1.0 as well (fp16 and fp32), which are used as they are.
- `lsfg_dll.c` / `.h`: `lsfg_cache_variant` (new), the variant a cache holds.
- `vk_dispatch.h`: the two `#define vkCreateShaderModule` / `vkDestroyShaderModule` macros removed (the host's own `vk*` pointers have those names).
- Not taken: `lsfg_probe.c`, `lsfg_jni.c` (JNI; the host checks the device itself) and `lsfg_dxbc.cpp`.
