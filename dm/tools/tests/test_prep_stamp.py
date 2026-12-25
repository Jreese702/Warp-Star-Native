"""dm/android/prep_stamp.h (the shader preparation's stamp, run file and decisions: whether a start holds the game behind "Compiling shaders", gfx_vk_prepare.inc), built
for the PC with the system's clang and driven through ctypes. POSIX only: skipped on Windows, and without a C compiler."""
import ctypes
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

REPO = Path(__file__).resolve().parents[3]
CC = ['xcrun', 'clang'] if sys.platform == 'darwin' and shutil.which('xcrun') else [shutil.which('clang') or shutil.which('cc') or '']
SRC = '''#include "prep_stamp.h"
#define X __attribute__((visibility("default")))
X int s_fmt(char *o, size_t n, uint64_t chain, long gn, long cn, int complete) { return prep_stamp_fmt(o, n, chain, gn, cn, complete); }
X int s_parse(const char *t, uint64_t *chain, long *gn, long *cn, int *complete) { return prep_stamp_parse(t, chain, gn, cn, complete); }
X int s_need(int mode, int have, uint64_t och, long ogn, long ocn, int ocomp, uint64_t ch, long gn, long cn) { return prep_need(mode, have, och, ogn, ocn, ocomp, ch, gn, cn); }
X int s_runfmt(char *o, size_t n, int ends, uint64_t chain) { return prep_run_fmt(o, n, ends, chain); }
X int s_runs(int have, const char *t, uint64_t chain) { return prep_runs(have, t, chain); }
X long long s_eta(long d, long t, long long el) { return prep_eta_ms(d, t, el); }
X uint64_t s_env(char *const *env, int *n) { return prep_env_hash(env, n); }
X uint64_t s_fnv(const char *s) { return prep_fnv_s(PREP_FNV0, s); }
'''
NONE, RESTAMP, RESUME, ALL = range(4)


@unittest.skipIf(os.name == 'nt' or not CC[-1], 'a C compiler needed (POSIX)')
class PrepStamp(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = Path(tempfile.mkdtemp())
        (cls.tmp / 's.c').write_text(SRC)
        subprocess.run([*CC, '-shared', '-fPIC', '-O1', '-Wall', '-Wextra', '-Werror', '-I', REPO / 'dm/android', cls.tmp / 's.c', '-o', cls.tmp / 's.so'], check=True)
        L = cls.lib = ctypes.CDLL(str(cls.tmp / 's.so'))
        u64, cl = ctypes.c_uint64, ctypes.c_long
        L.s_fmt.argtypes = [ctypes.c_char_p, ctypes.c_size_t, u64, cl, cl, ctypes.c_int]
        L.s_parse.argtypes = [ctypes.c_char_p, ctypes.POINTER(u64), ctypes.POINTER(cl), ctypes.POINTER(cl), ctypes.POINTER(ctypes.c_int)]
        L.s_need.argtypes = [ctypes.c_int, ctypes.c_int, u64, cl, cl, ctypes.c_int, u64, cl, cl]
        L.s_runfmt.argtypes = [ctypes.c_char_p, ctypes.c_size_t, ctypes.c_int, u64]
        L.s_runs.argtypes = [ctypes.c_int, ctypes.c_char_p, u64]
        L.s_eta.argtypes = [cl, cl, ctypes.c_longlong]; L.s_eta.restype = ctypes.c_longlong
        L.s_env.argtypes = [ctypes.POINTER(ctypes.c_char_p), ctypes.POINTER(ctypes.c_int)]; L.s_env.restype = u64
        L.s_fnv.argtypes = [ctypes.c_char_p]; L.s_fnv.restype = u64

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.tmp, ignore_errors=True)

    def stamp(self, chain, gn, cn, complete, tail=b''):
        b = ctypes.create_string_buffer(200)
        self.lib.s_fmt(b, 200, chain, gn, cn, complete)
        return b.value + tail

    def parse(self, t):
        c, g, k, d = ctypes.c_uint64(), ctypes.c_long(), ctypes.c_long(), ctypes.c_int()
        ok = self.lib.s_parse(t, ctypes.byref(c), ctypes.byref(g), ctypes.byref(k), ctypes.byref(d))
        return (c.value, g.value, k.value, d.value) if ok else None

    def test_stamp_round_trip(self):
        t = self.stamp(0xfedcba9876543210, 5858, 3803, 1, b'finished\ndriver turnip ...\n')
        self.assertTrue(t.startswith(b'prep1 fedcba9876543210 5858 3803 1\n'))
        self.assertEqual(self.parse(t), (0xfedcba9876543210, 5858, 3803, 1))
        self.assertEqual(self.parse(self.stamp(1, 0, 0, 0)), (1, 0, 0, 0))

    def test_stamp_refuses_junk(self):
        for t in [b'', b'prep0 0000000000000001 1 1 1\n', b'prep1 zz 1 1 1\n', b'prep1 0000000000000001 1 1\n', b'prep1 0000000000000001 -1 1 1\n',
                  b'prep1 0000000000000001 1 1 2\n']:
            self.assertIsNone(self.parse(t), t)

    def test_need(self):
        n = self.lib.s_need
        self.assertEqual(n(0, 0, 0, 0, 0, 0, 7, 10, 10), NONE)   # off
        self.assertEqual(n(1, 0, 0, 0, 0, 0, 7, 10, 10), ALL)    # no stamp yet
        self.assertEqual(n(1, 1, 6, 10, 10, 1, 7, 10, 10), ALL)  # another driver / host / SPIR-V set
        self.assertEqual(n(1, 1, 7, 10, 10, 0, 7, 10, 10), RESUME)   # skipped or stopped last time
        self.assertEqual(n(1, 1, 7, 10, 10, 1, 7, 10, 10), NONE)
        self.assertEqual(n(1, 1, 7, 10, 10, 1, 7, 900, 12), RESTAMP)   # the lists grew in play: no hold
        self.assertEqual(n(1, 1, 7, 10, 10, 1, 7, 3, 2), RESTAMP)      # a list set aside
        self.assertEqual(n(2, 1, 7, 10, 10, 1, 7, 10, 10), ALL)        # every start

    def test_runs(self):
        b = ctypes.create_string_buffer(64)
        self.lib.s_runfmt(b, 64, 1, 0x1234)
        self.assertEqual(self.lib.s_runs(1, b.value, 0x1234), 1)
        self.assertEqual(self.lib.s_runs(1, b.value, 0x1235), 0)   # another chain's ends do not count
        self.assertEqual(self.lib.s_runs(0, b.value, 0x1234), 0)   # no run file: the last one ended normally
        self.lib.s_runfmt(b, 64, 2, 0x1234)
        self.assertEqual(self.lib.s_runs(1, b.value, 0x1234), 2)
        self.assertEqual(self.lib.s_runs(1, b'junk', 0x1234), 0)

    def test_eta(self):
        e = self.lib.s_eta
        self.assertEqual(e(0, 100, 10000), -1)
        self.assertEqual(e(50, 100, 2000), -1)   # under 3 s in
        self.assertEqual(e(1, 1000, 60000), -1)   # under 2 % done
        self.assertEqual(e(50, 100, 10000), 10000)
        self.assertEqual(e(100, 100, 10000), 0)
        self.assertEqual(e(0, 0, 0), -1)

    def test_env_hash_order_and_prefixes(self):
        def h(*kv):
            arr = (ctypes.c_char_p * (len(kv) + 1))(*kv, None); n = ctypes.c_int()
            return self.lib.s_env(arr, ctypes.byref(n)), n.value
        a, na = h(b'DM_SPV_LOOPCAP_N=4096', b'PATH=/bin', b'DM_VK_HARR_POOL=1')
        b, nb = h(b'DM_VK_HARR_POOL=1', b'HOME=/x', b'DM_SPV_LOOPCAP_N=4096')
        self.assertEqual((a, na), (b, nb))
        self.assertEqual(na, 2)
        self.assertNotEqual(h(b'DM_SPV_LOOPCAP_N=4096')[0], h(b'DM_SPV_LOOPCAP_N=8192')[0])
        self.assertEqual(h(b'DM_VK_PREPARE=2')[1], 0)   # its own switch changes no module
        self.assertEqual(h(b'DM_SPV_RELAX_FS=0123456789abcdef,fedcba9876543210')[1], 0)   # a list of relaxed fragment shaders holds no preparation
        self.assertEqual(h(b'DM_SPV_RELAX_FS=all')[1], 1)   # every fragment shader does
        self.assertEqual(h(b'DM_SPV_RELAX_FS_LOOSE=1')[1], 0)
        self.assertEqual(h(b'DM_SPV_RELAX_FS_REGS=1')[1], 0)
        self.assertEqual(h(b'DM_SPV_RELAX_FS_REGS=si')[1], 0)
        self.assertNotEqual(self.lib.s_fnv(b'ab'), self.lib.s_fnv(b'a'))


if __name__ == '__main__':
    unittest.main()
