"""vfmt_run (dm/android/vfmt_fast.h) against vfmt_regs (dm/android/gfx_vk_draw.inc): every NVN vertex format vfmt_desc knows, random bytes (NaN and
infinity patterns included), strides with padding; the registers must be the same bits. The reference functions are taken from gfx_vk_draw.inc as they are.
Needs a C compiler: the Android NDK's clang (ANDROID_NDK, or the default SDK path) or cc on PATH."""
import ctypes, os, random, re, shutil, subprocess, sys, tempfile
from pathlib import Path

REPO = Path(__file__).resolve().parents[3]
DRAW = (REPO / 'dm/android/gfx_vk_draw.inc').read_text(encoding='utf-8')

def grab(start, stop):
    i = DRAW.index(start); j = DRAW.index(stop, i); return DRAW[i:j]

ref = grab('static int vfmt_desc(int f, int *kind, int *bits) {', '// whether attribute format f can be bound as it is')
ref = ref[:ref.index('static char vfmt_class')] + ref[ref.index('static char vfmt_class'):]

def compiler():
    ndk = os.environ.get('ANDROID_NDK') or str(Path.home() / 'AppData/Local/Android/Sdk/ndk/27.2.12479018')
    for c in (Path(ndk) / 'toolchains/llvm/prebuilt/windows-x86_64/bin/clang.exe', Path(ndk) / 'toolchains/llvm/prebuilt/linux-x86_64/bin/clang'):
        if c.exists(): return str(c), Path(ndk)
    cc = shutil.which('cc') or shutil.which('clang')
    if not cc: sys.exit('no C compiler')
    return cc, None

def main():
    tmp = Path(tempfile.mkdtemp()); src = tmp / 't.c'
    # freestanding (the NDK's clang has no C library headers for a Windows target): builtins for memcpy / memset / INFINITY, a plain ldexpf (both functions use it alike)
    pre = ('#include <stdint.h>\nint _fltused = 0;\n'
           'void *memcpy(void *d, const void *s, __SIZE_TYPE__ n) { char *a = d; const char *b = s; while (n--) *a++ = *b++; return d; }\n'
           'void *memset(void *d, int c, __SIZE_TYPE__ n) { char *a = d; while (n--) *a++ = (char)c; return d; }\n'
           '#define INFINITY __builtin_inff()\n'
           '#define ldexpf t_ldexpf\nstatic float t_ldexpf(float x, int e) { while (e > 0) { x *= 2; e--; } while (e < 0) { x *= 0.5f; e++; } return x; }\n')
    src.write_text(pre + ref + '\n#include "vfmt_fast.h"\n'
                   '#ifdef _WIN32\n#define EX __declspec(dllexport)\n#else\n#define EX\n#endif\n'
                   'EX int desc(int f, int *k, int *b) { return vfmt_desc(f, k, b); }\n'
                   'EX void one(int k, int b, int n, const uint8_t *s, uint32_t *o) { vfmt_regs(k, b, n, s, o); }\n'
                   'EX void run(int k, int b, int n, const uint8_t *s, uint64_t st, uint64_t c, uint32_t *o) { vfmt_run(k, b, n, s, st, c, o); }\n', encoding='utf-8')
    cc, ndk = compiler()
    if ndk:
        bindir = Path(cc).parent; lib = tmp / 't.dll'
        r = subprocess.run([cc, '--target=x86_64-pc-windows-msvc', '-ffreestanding', '-nostdlib', '-O2', '-Wall', '-Werror', '-Wno-unused-function', '-I', str(REPO / 'dm/android'), '-c', str(src), '-o', str(tmp / 't.obj')], capture_output=True, text=True)
        if r.returncode: sys.exit(r.stderr)
        r = subprocess.run([str(bindir / 'ld.lld.exe'), '-flavor', 'link', '-dll', '-noentry', f'-out:{lib}', str(tmp / 't.obj')],
                           capture_output=True, text=True, env=dict(os.environ, MSYS_NO_PATHCONV='1'))
        if r.returncode: sys.exit(r.stdout + r.stderr)
    else:
        lib = tmp / 't.so'; subprocess.run([cc, '-O2', '-shared', '-fPIC', '-Wall', '-Werror', '-I', str(REPO / 'dm/android'), str(src), '-o', str(lib), '-lm'], check=True)
    L = ctypes.CDLL(str(lib))
    random.seed(1)
    fmts = []
    for f in range(256):
        k, b = ctypes.c_int(), ctypes.c_int(); n = L.desc(f, ctypes.byref(k), ctypes.byref(b))
        if n: fmts.append((f, k.value, b.value, n))
    specials = [b'\x00\x00\x80\x7f', b'\x00\x00\xc0\x7f', b'\x01\x00\x80\xff', b'\x00\x7c', b'\x01\x7e', b'\xff\xff\xff\xff', b'\x80', b'\x7f', b'\x00\x80']
    bad = checked = 0
    for f, k, b, n in fmts:
        elem = 4 if k >= 7 else n * b // 8
        for stride in (elem, elem + 4, elem + 12):
            count = 200000 // len(fmts) + 1
            buf = bytearray(os.urandom(stride * count + 16))
            for _ in range(count // 8):   # sprinkle NaN / infinity / extremes
                at = random.randrange(0, stride * count); sp = random.choice(specials); buf[at:at + len(sp)] = sp[:len(buf) - at]
            cb = (ctypes.c_uint8 * len(buf)).from_buffer(buf)
            a = (ctypes.c_uint32 * (4 * count))(); bb = (ctypes.c_uint32 * (4 * count))()
            for v in range(count): L.one(k, b, n, ctypes.byref(cb, v * stride), ctypes.byref(a, v * 16))
            L.run(k, b, n, cb, ctypes.c_uint64(stride), ctypes.c_uint64(count), bb)
            checked += count
            if bytes(a) != bytes(bb):
                bad += 1
                i = next(i for i in range(4 * count) if a[i] != bb[i])
                print(f'MISMATCH format {f:#x} kind {k} bits {b} n {n} stride {stride}: element {i // 4} reg {i % 4}: {a[i]:#010x} != {bb[i]:#010x}')
    print(f'{len(fmts)} formats, {checked} elements: {"all the same" if not bad else str(bad) + " format/stride runs differ"}')
    sys.exit(1 if bad else 0)

if __name__ == '__main__':
    main()
