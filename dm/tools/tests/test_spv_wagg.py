"""dm/android/spv_wagg.h (a warp's key match and OR reduction written with 32 shuffles each made ClusteredReduce UMin / UMax / BitwiseOr over 32 lanes), built for the PC
and run on compute shaders assembled with the NDK's spirv-as in the form of Kirby Air Riders' warp-aggregated atomic OR (in SSA and with every value through a
Function local, as DebugMode writes it); spirv-val checks each result for Vulkan 1.1 and 1.3, and spv_wide must still take it (its clustered reductions kept).
Left: a lane missing from a tree, a wrong bit for a lane, a shuffle by a computed lane, a block boundary between the ballot and the tree, a tree of another
kind. With DM_SPV_WAGG_MODULES=<translated modules, separated by ;> (Kirby Air Riders' 482e6f18bc3d265f.spv;ed0331c1e9e45078.spv), also checks those: every compare
and sum rewritten, no shuffle left, valid. With DM_SPV_DIR=<a game's packed spv folder>, every compute module with shuffles and a ballot: valid, and a count of
modules rewritten fully, partly, and left. Skipped without the NDK."""
import ctypes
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

FORM, ROOM = 1, 2   # spv_wagg.h's reasons
ENV = {0x10300: 'vulkan1.1', 0x10400: 'vulkan1.1spv1.4', 0x10500: 'vulkan1.2', 0x10600: 'vulkan1.3'}
ADRENO = 0x3f   # subgroupSupportedStages for spv_wide


class Gen:
    """Instructions with every value optionally through a once-stored Function local (DebugMode's form)"""
    def __init__(self, debug):
        self.debug, self.body, self.locs, self.n = debug, [], [], 0

    def val(self, ty, expr):   # → an id holding expr's value, of type ty
        self.n += 1; v = f'%t{self.n}'
        self.body.append(f'{v} = {expr}')
        if not self.debug: return v
        l = f'%L{self.n}'; self.locs.append(f'{l} = OpVariable %pf_{ty} Function'); self.body.append(f'OpStore {l} {v}')
        self.n += 1; r = f'%t{self.n}'; self.body.append(f'{r} = OpLoad %{ty} {l}'); return r


def cs(debug=False, skip_lane=None, bad_bit=None, dyn_lane=None, split=False, use_shuffle=False, rounds=1, sum_only=False):
    g = Gen(debug); b = g.body
    b += ['%li = OpLoad %uint %lid0v', '%lane = OpLoad %uint %sgl']
    keyi = g.val('int', 'OpBitcast %int %li')
    key = g.val('int', f'OpShiftRightArithmetic %int {keyi} %i3')
    vali = g.val('int', f'OpShiftLeftLogical %int {keyi} %i1')
    out = []
    for r in range(rounds):
        cond = f'%cnd{r}'
        b += [f'{cond} = OpULessThan %bool %lane %u40', f'OpSelectionMerge %mg{r} None', f'OpBranchConditional {cond} %bd{r} %mg{r}', f'%bd{r} = OpLabel']
        b.append(f'%bal{r} = OpGroupNonUniformBallot %v4uint %u3 %true'); bal = f'%bal{r}'   # extracted directly, as the translator does (spv_wide takes no other use)
        act = g.val('uint', f'OpCompositeExtract %uint {bal} 0')
        if split: b += [f'OpBranch %sp{r}', f'%sp{r} = OpLabel']
        if not sum_only:   # the key match: OR of (Shuffle(key, c) == key) << c, then (mask & active) == active
            mask = None
            for c in range(32):
                if c == skip_lane: continue
                kf = g.val('float', f'OpBitcast %float {key}')
                idx = '%dyn' if c == dyn_lane else f'%u{c}'
                sh = g.val('float', f'OpGroupNonUniformShuffle %float %u3 {kf} {idx}')
                shi = g.val('int', f'OpBitcast %int {sh}')
                eq = g.val('bool', f'OpIEqual %bool {shi} {key}')
                bit = (1 << c) if c != bad_bit else (1 << ((c + 1) % 32))
                bit = bit - (1 << 32) if bit >= 1 << 31 else bit
                sel = g.val('int', f'OpSelect %int {eq} %bit{bit & 0xffffffff} %i0')
                mask = sel if mask is None else g.val('int', f'OpBitwiseOr %int {mask} {sel}')
                if use_shuffle and c == 7: out.append(shi)
            acti = g.val('int', f'OpBitcast %int {act}')
            mk = g.val('int', f'OpBitwiseAnd %int {mask} {acti}')
            acti2 = g.val('int', f'OpBitcast %int {act}')
            same = g.val('bool', f'OpIEqual %bool {mk} {acti2}')
            out.append(g.val('int', f'OpSelect %int {same} %i1 %i0'))
        # the sum: Select(active bit c, sum | Shuffle(val, c), sum)
        s = None
        for c in range(32):
            vf = g.val('float', f'OpBitcast %float {vali}')
            sh = g.val('float', f'OpGroupNonUniformShuffle %float %u3 {vf} %u{c}')
            shi = g.val('int', f'OpBitcast %int {sh}')
            ai = g.val('int', f'OpBitcast %int {act}')
            sr = ai if c == 0 else g.val('int', f'OpShiftRightLogical %int {ai} %i{c}')
            an = g.val('int', f'OpBitwiseAnd %int {sr} %i1')
            ne = g.val('bool', f'OpINotEqual %bool {an} %i0')
            if c == 0: s = g.val('int', f'OpSelect %int {ne} {shi} %i0')
            else:
                o = g.val('int', f'OpBitwiseOr %int {s} {shi}')
                s = g.val('int', f'OpSelect %int {ne} {o} {s}')
        out.append(s)
        for k, v in enumerate(out):   # the results kept: stored to the buffer, in the round's block
            b += [f'%po{r}_{k} = OpAccessChain %pbu %buf %i0 %i{k % 8}', f'%vo{r}_{k} = OpBitcast %uint {v}', f'OpStore %po{r}_{k} %vo{r}_{k}']
        out = []
        b += [f'OpBranch %mg{r}', f'%mg{r} = OpLabel']
    bits = sorted({(1 << c) for c in range(32)} | ({1 << ((bad_bit + 1) % 32)} if bad_bit is not None else set()))
    return f'''OpCapability Shader
OpCapability GroupNonUniform
OpCapability GroupNonUniformBallot
OpCapability GroupNonUniformShuffle
OpMemoryModel Logical GLSL450
OpEntryPoint GLCompute %main "main" %lid0v %sgl
OpExecutionMode %main LocalSize 64 1 1
OpDecorate %lid0v BuiltIn LocalInvocationIndex
OpDecorate %sgl BuiltIn SubgroupLocalInvocationId
OpDecorate %ra ArrayStride 4
OpMemberDecorate %bb 0 Offset 0
OpDecorate %bb Block
OpDecorate %buf DescriptorSet 0
OpDecorate %buf Binding 1
%void = OpTypeVoid
%fn = OpTypeFunction %void
%bool = OpTypeBool
%uint = OpTypeInt 32 0
%int = OpTypeInt 32 1
%float = OpTypeFloat 32
%v4uint = OpTypeVector %uint 4
%pin = OpTypePointer Input %uint
%lid0v = OpVariable %pin Input
%sgl = OpVariable %pin Input
%ra = OpTypeRuntimeArray %uint
%bb = OpTypeStruct %ra
%pbb = OpTypePointer StorageBuffer %bb
%pbu = OpTypePointer StorageBuffer %uint
%buf = OpVariable %pbb StorageBuffer
%pf_int = OpTypePointer Function %int
%pf_uint = OpTypePointer Function %uint
%pf_float = OpTypePointer Function %float
%pf_bool = OpTypePointer Function %bool
%pf_v4uint = OpTypePointer Function %v4uint
%true = OpConstantTrue %bool
{chr(10).join(f"%i{c} = OpConstant %int {c}" for c in range(32))}
{chr(10).join(f"%u{c} = OpConstant %uint {c}" for c in range(41))}
{chr(10).join(f"%bit{x} = OpConstant %int {x - (1 << 32) if x >= 1 << 31 else x}" for x in bits)}
%main = OpFunction %void None %fn
%ml = OpLabel
{chr(10).join(g.locs)}
%dyn = OpLoad %uint %sgl
{chr(10).join(b)}
OpReturn
OpFunctionEnd
'''


def ops(data):
    w = struct.unpack('<%dI' % (len(data) // 4), data); i = 5; out = []
    while i < len(w): n = w[i] >> 16; out.append((w[i] & 0xffff, w[i + 1:i + n])); i += max(n, 1)
    return out


@unittest.skipIf(NDK is None, 'no Android NDK')
class SpvWagg(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        assert NDK is not None
        cls.tmp = Path(tempfile.mkdtemp())
        tools = NDK / 'shader-tools' / HOST; cls.spv_as, cls.spv_val = tools / f'spirv-as{EXE}', tools / f'spirv-val{EXE}'
        cls.bin = NDK / 'toolchains/llvm/prebuilt' / HOST / 'bin'
        src = cls.tmp / 't.c'
        export = '__declspec(dllexport)' if os.name == 'nt' else '__attribute__((visibility("default")))'
        src.write_text(f'#include "spv_wagg.h"\n#include "spv_wide.h"\n'
                       f'{export} size_t run(const uint32_t *w, size_t n, uint32_t *sc, uint32_t *o, size_t cap, int *nk, int *nv, int *nf, int *why) '
                       f'{{ return spv_wagg(w, n, sc, o, cap, nk, nv, nf, why); }}\n'
                       f'{export} size_t wide(const uint32_t *w, size_t n, uint32_t sg, uint32_t bs, uint32_t *s, uint32_t *o, size_t cap, size_t *need, int *what) '
                       f'{{ return spv_wide_b(w, n, sg, bs, s, o, cap, need, what); }}\n'
                       f'{export} int wanted(const uint32_t *w, size_t n) {{ return spv_wagg_wanted(w, n) + 0 * (int)spv_wide_wanted(w, n, 0) + 0 * (int)spv_wide(w, 0, 0, 0, 0, 0, 0, 0); }}\n')
        env = dict(os.environ, MSYS_NO_PATHCONV='1')
        if os.name == 'nt':   # no C library: a DLL linked by lld alone
            subprocess.run([cls.bin / 'clang.exe', '--target=x86_64-pc-windows-msvc', '-ffreestanding', '-nostdlib', '-O1', '-Wall', '-Werror', '-I', REPO / 'dm/android', '-c', src,
                            '-o', cls.tmp / 't.obj'], check=True)
            subprocess.run([cls.bin / 'ld.lld.exe', '-flavor', 'link', '-dll', '-noentry', f'-out:{cls.tmp / "t.dll"}', str(cls.tmp / 't.obj')], check=True, env=env)
            cls.lib = ctypes.CDLL(str(cls.tmp / 't.dll'))
        else:   # the system's clang, as test_spv_limits.py explains
            cc = ['xcrun', 'clang'] if sys.platform == 'darwin' else [shutil.which('clang') or cls.bin / 'clang']
            subprocess.run([*cc, '-shared', '-fPIC', '-O1', '-Wall', '-Wextra', '-Werror', '-I', REPO / 'dm/android', src, '-o', cls.tmp / 't.so'], check=True)
            cls.lib = ctypes.CDLL(str(cls.tmp / 't.so'))
        cls.lib.run.restype = ctypes.c_size_t; cls.lib.wide.restype = ctypes.c_size_t
        cls.lib.run.argtypes = [ctypes.c_void_p, ctypes.c_size_t, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_size_t, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_void_p]
        cls.lib.wanted.argtypes = [ctypes.c_void_p, ctypes.c_size_t]

    @classmethod
    def tearDownClass(cls): shutil.rmtree(cls.tmp, ignore_errors=True)

    def asm(self, text, name):
        (self.tmp / f'{name}.spvasm').write_text(text)
        subprocess.run([self.spv_as, '--target-env', 'vulkan1.1', self.tmp / f'{name}.spvasm', '-o', self.tmp / f'{name}.spv'], check=True)
        data = (self.tmp / f'{name}.spv').read_bytes(); self.valid(data, f'{name}_in', ('vulkan1.1',))
        return data

    def valid(self, data, name, envs=('vulkan1.1', 'vulkan1.3')):
        (self.tmp / f'{name}.out.spv').write_bytes(data)
        for env in envs:
            r = subprocess.run([self.spv_val, '--target-env', env, self.tmp / f'{name}.out.spv'], capture_output=True, text=True)
            self.assertEqual(r.returncode, 0, f'{name} {env}: ' + r.stdout + r.stderr)

    def run_on(self, data, cap=None):
        n = len(data) // 4; w = (ctypes.c_uint32 * n).from_buffer_copy(data); cap = cap or n + 4096; o = (ctypes.c_uint32 * cap)()
        sc = (ctypes.c_uint32 * (5 * struct.unpack_from('<I', data, 12)[0]))(); why, nk, nv, nf = (ctypes.c_int(-1) for _ in range(4))
        k = self.lib.run(w, n, sc, o, cap, ctypes.byref(nk), ctypes.byref(nv), ctypes.byref(nf), ctypes.byref(why))
        return (bytes(o)[:4 * k] if k else None), nk.value, nv.value, nf.value, why.value

    def wide(self, data, bs=64):   # spv_wide after it: must take the module (its clustered reductions kept)
        n = len(data) // 4; w = (ctypes.c_uint32 * n).from_buffer_copy(data); s = (ctypes.c_uint32 * (2 * w[3]))(); need = ctypes.c_size_t(); what = ctypes.c_int()
        self.lib.wide(w, n, ADRENO, bs, s, None, 0, ctypes.byref(need), ctypes.byref(what))
        if not need.value: return None, what.value
        o = (ctypes.c_uint32 * need.value)(); k = self.lib.wide(w, n, ADRENO, bs, s, o, need.value, ctypes.byref(need), ctypes.byref(what))
        return (bytes(o)[:4 * k] if k else None), what.value

    def check(self, data, name, nk, nv, full):
        out, k_, v_, f_, why = self.run_on(data); self.assertIsNotNone(out, why); assert out is not None
        self.assertEqual((k_, v_, f_), (nk, nv, full))
        self.valid(out, name)
        o = ops(out)
        self.assertTrue({63, 67} <= {x[0] for op, x in o if op == 17})   # GroupNonUniformArithmetic, Clustered
        self.assertEqual(sum(op in (354, 357) for op, x in o), 2 * nk); self.assertEqual(sum(op == 360 for op, x in o), nv)
        self.assertTrue(all(x[3] == 3 for op, x in o if op in (354, 357, 360)))   # ClusteredReduce
        wo, what = self.wide(out); self.assertIsNotNone(wo, what); self.assertEqual(what & 2, 0)   # spv_wide takes it, not KEPT
        self.valid(wo, name + '_wide')
        return o

    def test_ssa(self):
        o = self.check(self.asm(cs(), 'ssa'), 'ssa', 1, 1, 2); self.assertEqual(sum(op == 345 for op, x in o), 0)

    def test_debug_locals(self):
        o = self.check(self.asm(cs(debug=True), 'dbg'), 'dbg', 1, 1, 2); self.assertEqual(sum(op == 345 for op, x in o), 0)

    def test_two_rounds(self): self.check(self.asm(cs(debug=True, rounds=2), 'two'), 'two', 2, 2, 4)

    def test_shuffle_read_elsewhere_kept(self):   # the compare's lane 7 shuffle is also stored: its tree is rewritten, its shuffles stay
        o = self.check(self.asm(cs(use_shuffle=True), 'use'), 'use', 1, 1, 1); self.assertEqual(sum(op == 345 for op, x in o), 32)

    def test_lane_missing_left(self):   # the compare is left (31 lanes); the sum is still taken
        self.check(self.asm(cs(skip_lane=5), 'skip'), 'skip', 0, 1, 1)

    def test_wrong_bit_left(self): self.check(self.asm(cs(bad_bit=9), 'bit'), 'bit', 0, 1, 1)

    def test_dynamic_lane_left(self): self.check(self.asm(cs(dyn_lane=3), 'dynl'), 'dynl', 0, 1, 1)

    def test_block_boundary_left(self):   # the ballot in another block than the shuffles: both trees left
        out, k_, v_, f_, why = self.run_on(self.asm(cs(split=True), 'split')); self.assertIsNone(out); self.assertEqual(why, FORM)

    def test_room(self):
        data = self.asm(cs(), 'room'); out, k_, v_, f_, why = self.run_on(data, cap=len(data) // 4 + 4); self.assertIsNone(out); self.assertEqual(why, ROOM)

    @unittest.skipUnless(os.environ.get('DM_SPV_WAGG_MODULES'), 'DM_SPV_WAGG_MODULES (translated modules with warp-aggregated atomics) not set')
    def test_game_modules_named(self):
        for p in os.environ['DM_SPV_WAGG_MODULES'].split(';'):
            data = Path(p).read_bytes(); out, k_, v_, f_, why = self.run_on(data)
            self.assertIsNotNone(out, why); assert out is not None
            env = ENV.get(struct.unpack_from('<I', data, 4)[0], 'vulkan1.1'); self.valid(out, Path(p).stem, (env, 'vulkan1.3'))
            sh = sum(op == 345 for op, x in ops(data)); left = sum(op == 345 for op, x in ops(out))
            print(f'\n{Path(p).name}: {k_} compares and {v_} sums rewritten, {f_} with their shuffles; shuffles {sh} -> {left}')
            self.assertEqual(left, 0)

    @unittest.skipUnless(os.environ.get('DM_SPV_DIR'), 'DM_SPV_DIR (a game\'s packed spv folder) not set')
    def test_game_modules(self):
        d = Path(os.environ['DM_SPV_DIR']); n = full = part = 0; left = {}; bad = []
        for p in sorted(d.glob('*.spv')):
            data = p.read_bytes()
            if len(data) < 20 or not self.lib.wanted((ctypes.c_uint32 * (len(data) // 4)).from_buffer_copy(data), len(data) // 4): continue
            if data.find(struct.pack('<I', 241)) < 0 and not any(op == 241 for op, x in ops(data)): pass
            n += 1; out, k_, v_, f_, why = self.run_on(data)
            if out is None: left[why] = left.get(why, 0) + 1; continue
            if sum(op == 345 for op, x in ops(out)) == 0: full += 1
            else: part += 1
            (self.tmp / 'g.spv').write_bytes(out)
            r = subprocess.run([self.spv_val, '--target-env', ENV.get(struct.unpack_from('<I', data, 4)[0], 'vulkan1.1'), self.tmp / 'g.spv'], capture_output=True, text=True)
            if r.returncode: bad.append(f'{p.name}: {(r.stdout + r.stderr).strip()[:200]}')
        print(f'\n{n} compute modules with shuffles and a ballot in {d}: {full} with no shuffle left, {part} with some left, left as they are {left} (1: none in the form), invalid {len(bad)}')
        self.assertFalse(bad, '\n'.join(bad[:10]))


if __name__ == '__main__':
    unittest.main()
