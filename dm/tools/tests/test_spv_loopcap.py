"""dm/android/spv_loopcap.h (each compute loop leaves once its header made the cap's trips in one invocation, DM_SPV_LOOPCAP), built for the PC and run on compute
shaders assembled with the NDK's spirv-as (test_spv_loopcount.py's loops): a header that branches on (OpBranch), its OpBranchConditional either way (c ? body : merge,
c ? merge : body), the exit in the continue block, two loops, nested loops, SPIR-V 1.5, and a merge block with OpPhi (left alone). spirv-val checks each result for
Vulkan 1.1 and 1.3; each capped header ends in its count (load, add 1, store, compare with the cap), the new condition, the OpLoopMerge second to last and a branch that,
evaluated for each value of the loop's own condition, goes where it went while under the cap and to the merge block at it; every other instruction of each function is
kept in order. Also Kirby Air Riders' 1927ff971edb3600 and its play1 folder (DM_SPV_LOOPCOUNT_MODULES overrides it). Skipped without the NDK."""
import ctypes
from concurrent.futures import ThreadPoolExecutor
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))
from test_spv_readonly import NDK, HOST, EXE, REPO   # noqa: E402
from test_spv_loopcount import ENV, HEAD15, HUNG, KIRBY, NESTED, extra, functions, loop, module, ops   # noqa: E402

LIM = 4096
ADDED = {59, 61, 128, 62, 174, 168, 167, 166, 250}   # what a cap adds: its variable, the count, the compare, the new condition and the branch


@unittest.skipIf(NDK is None, 'no Android NDK')
class SpvLoopCap(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        assert NDK is not None
        cls.tmp = Path(tempfile.mkdtemp())
        tools = NDK / 'shader-tools' / HOST; cls.spv_as, cls.spv_val = tools / f'spirv-as{EXE}', tools / f'spirv-val{EXE}'
        cls.bin = NDK / 'toolchains/llvm/prebuilt' / HOST / 'bin'
        src = cls.tmp / 't.c'
        export = '__declspec(dllexport)' if os.name == 'nt' else '__attribute__((visibility("default")))'
        src.write_text(f'#include "spv_loopcap.h"\n'
                       f'{export} size_t cap(const uint32_t *w, size_t n, uint32_t *s, uint32_t *o, size_t c, uint32_t lim, int *nl) {{ return spv_loopcap(w, n, s, o, c, lim, nl); }}\n'
                       f'{export} size_t cap_any(const uint32_t *w, size_t n, uint32_t *s, uint32_t *o, size_t c, uint32_t lim, int *nl) {{ return spv_loopcap_m(w, n, s, o, c, lim, nl, 1); }}\n')
        env = dict(os.environ, MSYS_NO_PATHCONV='1')
        if os.name == 'nt':   # no C library: a DLL linked by lld alone
            subprocess.run([cls.bin / 'clang.exe', '--target=x86_64-pc-windows-msvc', '-ffreestanding', '-nostdlib', '-O1', '-Wall', '-Wextra', '-Werror', '-I', REPO / 'dm/android', '-c', src,
                            '-o', cls.tmp / 't.obj'], check=True)
            subprocess.run([cls.bin / 'ld.lld.exe', '-flavor', 'link', '-dll', '-noentry', f'-out:{cls.tmp / "t.dll"}', str(cls.tmp / 't.obj')], check=True, env=env)
            cls.lib = ctypes.CDLL(str(cls.tmp / 't.dll'))
        else:   # the system's clang, as test_spv_limits.py explains
            cc = ['xcrun', 'clang'] if sys.platform == 'darwin' else [shutil.which('clang') or cls.bin / 'clang']
            subprocess.run([*cc, '-shared', '-fPIC', '-O1', '-Wall', '-Wextra', '-Werror', '-I', REPO / 'dm/android', src, '-o', cls.tmp / 't.so'], check=True)
            cls.lib = ctypes.CDLL(str(cls.tmp / 't.so'))
        cls.lib.cap.restype = ctypes.c_size_t
        cls.lib.cap.argtypes = [ctypes.c_void_p, ctypes.c_size_t, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_size_t, ctypes.c_uint32, ctypes.c_void_p]
        cls.lib.cap_any.restype = ctypes.c_size_t; cls.lib.cap_any.argtypes = cls.lib.cap.argtypes

    @classmethod
    def tearDownClass(cls): shutil.rmtree(cls.tmp, ignore_errors=True)

    def asm(self, text, name, env='vulkan1.1'):
        (self.tmp / f'{name}.spvasm').write_text(text)
        r = subprocess.run([self.spv_as, '--target-env', env, self.tmp / f'{name}.spvasm', '-o', self.tmp / f'{name}.spv'], capture_output=True, text=True)
        self.assertEqual(r.returncode, 0, f'{name}: ' + r.stdout + r.stderr)
        data = (self.tmp / f'{name}.spv').read_bytes(); self.assertEqual(self.val(data, f'{name}_in', (env,)), [])
        return data

    def val(self, data, name, envs):   # → the failures
        p = self.tmp / f'{name}.out.spv'; p.write_bytes(data); bad = []
        for env in envs:
            r = subprocess.run([self.spv_val, '--target-env', env, p], capture_output=True, text=True)
            if r.returncode: bad.append(f'{name} {env}: ' + (r.stdout + r.stderr).strip()[:400])
        return bad

    def envs(self, data):
        v = struct.unpack_from('<I', data, 4)[0]; return (ENV.get(v, 'vulkan1.1'), 'vulkan1.3') if v <= 0x10300 else (ENV.get(v, 'vulkan1.2'), 'vulkan1.3')

    def cap(self, data, cap=None):   # → (the module or None, loops capped)
        n = len(data) // 4; w = (ctypes.c_uint32 * n).from_buffer_copy(data); cap = cap or n + 32 + 32 * 256; o = (ctypes.c_uint32 * cap)()
        s = (ctypes.c_uint32 * (2 * w[3]))(); nl = ctypes.c_int(-1)
        k = self.lib.cap(w, n, s, o, cap, LIM, ctypes.byref(nl)); return (bytes(o)[:4 * k] if k else None), nl.value

    def check(self, data, name, nloops, envs=None):
        """the rewrite: valid, nloops capped, each as designed (structure); → the output's instructions"""
        out, nl = self.cap(data); self.assertIsNotNone(out, name); assert out is not None
        self.assertEqual(nl, nloops, name)
        self.assertEqual(self.val(out, name, envs or self.envs(data)), [])
        self.assertEqual(self.structure(data, out, name), nloops, name)
        return ops(out)

    def structure(self, data, out, name):   # → the headers capped
        i_ops, o_ops = ops(data), ops(out); fi, fo = functions(i_ops), functions(o_ops)
        self.assertEqual(len(fo), len(fi), name)
        cnst = {x[1]: x[2] for op, x in o_ops if op == 43 and len(x) == 3}
        capped = 0
        for a, b in zip(fi, fo):
            ab, bb = self.blocks(a), self.blocks(b)
            self.assertEqual(list(ab), list(bb), f'{name}: the blocks of function %{a[0][1][1]} changed')
            fvars = {x[1]: x[3] for op, x in bb[next(iter(bb))] if op == 59 and len(x) == 4 and x[2] == 7}
            first = next(iter(ab))
            for lab, bl in ab.items():
                nb = bb[lab]
                if not any(op == 246 for op, x in bl) or bl[-1] == nb[-1]:   # no header, or one left alone: the same block (the first: and the count variables)
                    added = extra(bl, nb)
                    self.assertTrue(added == [] or (lab == first and all(op == 59 and x[2] == 7 for op, x in added)), f'{name}: block %{lab} changed')
                    continue
                capped += 1
                # every instruction kept but the branch, in order; only the count's, the condition's and the branch added
                added = extra(bl[:-1], nb); self.assertIsNotNone(added, f'{name}: header %{lab} lost an instruction'); assert added is not None
                self.assertTrue(all(op in ADDED for op, x in added), f'{name}: header %{lab}: {sorted({op for op, x in added})}')
                self.assertEqual(nb[-2][0], 246, f'{name}: header %{lab}: OpLoopMerge not second to last')
                self.assertEqual(nb[-2], bl[-2], f'{name}: header %{lab}: its OpLoopMerge changed')
                self.assertEqual(nb[-1][0], 250, f'{name}: header %{lab}: no OpBranchConditional')
                # the count: %a = OpLoad %v; %b = OpIAdd %a 1; OpStore %v %b; %cp = OpUGreaterThanEqual %b cap
                d = {x[1]: (op, x) for op, x in nb if op in (61, 128, 174, 168, 167, 166)}
                had = {y[1] for o2, y in bl if o2 == 174}; cps = [x for op, x in nb if op == 174 and x[1] not in had]
                self.assertEqual(len(cps), 1, f'{name}: header %{lab}'); cp = cps[0]
                self.assertEqual(cnst.get(cp[3]), LIM, f'{name}: header %{lab}: not compared with the cap')
                self.assertEqual(d.get(cp[2], (0,))[0], 128, f'{name}: header %{lab}'); ad = d[cp[2]][1]
                self.assertEqual(cnst.get(ad[3]), 1, f'{name}: header %{lab}: the count does not go up by 1')
                self.assertEqual(d.get(ad[2], (0,))[0], 61, f'{name}: header %{lab}'); var = d[ad[2]][1][2]
                self.assertTrue(var in fvars and cnst.get(fvars[var]) == 0, f'{name}: header %{lab}: %{var} is no Function variable set to 0')
                self.assertIn((62, (var, ad[1])), nb, f'{name}: header %{lab}: the count is not stored back')
                # the branch: for each value of the loop's own condition, where it went under the cap, and the merge block at it
                m = bl[-2][1][0]; old = bl[-1]
                for c in (False, True):
                    for at_cap in (False, True):
                        was = old[1][0] if old[0] == 249 else (old[1][1] if c else old[1][2])
                        new = nb[-1][1]; to = new[1] if self.ev(new[0], d, cp[1], at_cap, old, c, name) else new[2]
                        self.assertEqual(to, m if at_cap else was, f'{name}: header %{lab}: the loop\'s condition {c}, at the cap {at_cap}')
        return capped

    def ev(self, i, d, cp, at_cap, old, c, name):   # the new condition's value: the cap's compare and the loop's own condition the leaves
        if i == cp: return at_cap
        if old[0] == 250 and i == old[1][0]: return c
        self.assertIn(i, d, f'{name}: the branch tests %{i}, neither the cap nor the loop\'s condition'); op, x = d[i]
        if op == 168: return not self.ev(x[2], d, cp, at_cap, old, c, name)
        if op == 167: return self.ev(x[2], d, cp, at_cap, old, c, name) and self.ev(x[3], d, cp, at_cap, old, c, name)
        if op == 166: return self.ev(x[2], d, cp, at_cap, old, c, name) or self.ev(x[3], d, cp, at_cap, old, c, name)
        self.fail(f'{name}: the branch tests op {op}')

    @staticmethod
    def blocks(f):   # label → the block's instructions, label and terminator included, in order
        out, cur = {}, None
        for op, x in f:
            if op == 248: cur = x[0]; out[cur] = []
            if cur is not None and op != 56: out[cur].append((op, x))
        return out

    def test_each_form(self):
        for form in ('branch', 'dowhile', 'cond', 'flip'): self.check(self.asm(module([loop('a', form)]), f'cap_{form}'), f'cap_{form}', 1)

    def test_two_in_a_row(self): self.check(self.asm(module([loop('a', 'cond'), loop('b', 'flip')]), 'cap_two'), 'cap_two', 2)

    def test_nested(self): self.check(self.asm(NESTED, 'cap_nested'), 'cap_nested', 2)

    def test_spirv15(self): self.check(self.asm(module([loop('a', 'cond')], head=HEAD15), 'cap_v15', 'vulkan1.2'), 'cap_v15', 1)

    def test_merge_phi_left_alone(self):   # a merge block with OpPhi: its loop as it is (the cap's exit would be a new predecessor of the OpPhi)
        self.assertEqual(self.cap(self.asm(module([loop('a', 'cond', phi_merge=True)]), 'cap_phi'))[0], None)
        self.check(self.asm(module([loop('a', 'cond', phi_merge=True), loop('b', 'flip')]), 'cap_phi2'), 'cap_phi2', 1)

    def test_no_room(self):
        data = self.asm(module([loop('a', 'cond')]), 'cap_room'); self.assertIsNone(self.cap(data, cap=len(data) // 4 + 8)[0])

    def kirby(self):
        if not KIRBY.is_dir(): self.skipTest(f'{KIRBY} not here')
        return KIRBY

    def test_fragment_any(self):   # DM_SPV_LOOPCAP_GFX: Kirby Air Riders' menu anti-aliasing pass (a fragment shader, 4 edge-search loops) that hung a Retroid Pocket Duo
        f = Path(os.environ.get('DM_SPV_LOOPCAP_GFX_MODULE', 'D:/Switch 2/Kirby Air Riders/040077201BE50000_build/spv/f2186b6fedd324ab.spv'))
        if not f.exists(): self.skipTest(f'{f} not here')
        data = f.read_bytes(); n = len(data) // 4; w = (ctypes.c_uint32 * n).from_buffer_copy(data)
        bound = struct.unpack_from('<I', data, 12)[0]; s = (ctypes.c_uint32 * (2 * bound))(); cap = n + 32 + 256 * 32; o = (ctypes.c_uint32 * cap)(); nl = ctypes.c_int(0)
        self.assertEqual(self.lib.cap(w, n, s, o, cap, 256, ctypes.byref(nl)), 0)   # compute only: a fragment shader left
        k = self.lib.cap_any(w, n, s, o, cap, 256, ctypes.byref(nl))
        self.assertGreater(k, n); self.assertEqual(nl.value, 4)
        out = bytes(o)[:k * 4]; self.assertEqual(self.val(out, 'cap_frag', self.envs(out)), [])

    def test_hung_shader(self):
        p = self.kirby() / f'{HUNG}.spv'
        if not p.is_file(): self.skipTest(f'{p} not here')
        o = self.check(p.read_bytes(), HUNG, 3)
        self.assertEqual(sum(op == 224 for op, x in o), sum(op == 224 for op, x in ops(p.read_bytes())))   # its barriers as they were

    def one(self, p):   # → (name, loops capped or None, failures)
        data = p.read_bytes()
        out, nl = self.cap(data) if len(data) >= 20 else (None, 0)
        if out is None: return p.name, None, []
        bad = self.val(out, p.stem, self.envs(data))
        try: self.assertEqual(self.structure(data, out, p.stem), nl)
        except AssertionError as e: bad.append(f'{p.name}: {e}')
        return p.name, nl, bad

    def test_play1_folder(self):
        d = self.kirby()
        with ThreadPoolExecutor(max_workers=os.cpu_count() or 4) as ex: res = list(ex.map(self.one, sorted(d.glob('*.spv'))))
        done = [r for r in res if r[1] is not None]; bad = [b for r in res for b in r[2]]
        print(f'\n{len(res)} modules in {d}: {len(done)} capped ({sum(r[1] for r in done)} loops), invalid or changed {len(bad)}')
        self.assertTrue(done); self.assertFalse(bad, '\n'.join(bad[:10]))


if __name__ == '__main__':
    unittest.main()
