"""dm/android/spv_tlocal.h (a compute shader's Workgroup array used as one slot per invocation made a Private array), built for the PC and run on compute shaders
assembled with the NDK's spirv-as in the translator's form (DebugMode locals; the slot's byte address ((lid.y * X + lid.x) * 4S + 4k) >> 2, or LocalInvocationIndex
* S + k in SSA; SPIR-V 1.3 and 1.4, whose entry point lists the variable); spirv-val checks each result for Vulkan 1.1 and 1.3. Left: a barrier, an index of another
invocation's slot, an offset not under the slot (a constant past it, or one loaded from memory), another use of the array. Skipped without the NDK.
With DM_SPV_TLOCAL_MODULE=<a translated module> (Kirby Air Riders' dc18d866b6690050.spv: 42 accesses to 19-word slots), also checks that module: rewritten, valid,
no Workgroup variable left. With DM_SPV_DIR=<a game's packed spv folder>, every compute module there with a Workgroup variable: each result must pass spirv-val."""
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

FORM, BARRIER, USE, ROOM = 1, 2, 3, 4   # spv_tlocal.h's reasons
ENV = {0x10300: 'vulkan1.1', 0x10400: 'vulkan1.1spv1.4', 0x10500: 'vulkan1.2', 0x10600: 'vulkan1.3'}


def cs(S=5, X=8, Y=4, offs=(0, 1, 4), ssa=False, v14=False, barrier=False, other=False, past=False, dyn=False, whole=False):
    """A compute shader with a Workgroup uint[S * X * Y] that each invocation stores to and loads from at words k of its own slot (offs), the address as the
    translator writes it: byte (lid.y * X + lid.x) * 4S + 4k, shifted right by 2, through Function locals (or LocalInvocationIndex * S + k, SSA). barrier: an
    OpControlBarrier; other: one access at the next invocation's slot; past: one at k = S; dyn: one at k loaded from a buffer; whole: the array loaded whole"""
    iface = ' %lid %lix %sh %buf' if v14 else ' %lid %lix'
    body = []
    if ssa:
        body += ['%li = OpLoad %uint %lix', '%bw = OpIMul %uint %li %uS']
    else:
        body += ['%px = OpAccessChain %pin %lid %i0', '%lx = OpLoad %uint %px', '%fx = OpBitcast %float %lx', 'OpStore %l0 %fx',
                 '%py = OpAccessChain %pin %lid %i1', '%ly = OpLoad %uint %py', '%fy = OpBitcast %float %ly', 'OpStore %l1 %fy',
                 '%gy = OpLoad %float %l1', '%iy = OpBitcast %int %gy', '%my = OpIMul %int %iy %iX', 'OpStore %l2 %my',
                 '%ga = OpLoad %int %l2', '%gx = OpLoad %float %l0', '%ix = OpBitcast %int %gx', '%sm = OpIAdd %int %ga %ix', 'OpStore %l3 %sm',
                 '%gb = OpLoad %int %l3', '%base = OpIMul %int %gb %i4S', 'OpStore %lb %base']
    acc = list(offs) + (['next'] if other else []) + (['past'] if past else []) + (['dyn'] if dyn else [])
    for n, k in enumerate(acc):
        if k == 'next':   # lid.x * S alone: the slot of every invocation with that x, whatever its y
            body += [f'%ox{n}p = OpAccessChain %pin %lid %i0', f'%ox{n} = OpLoad %uint %ox{n}p', f'%e{n} = OpIMul %uint %ox{n} %uS']
        elif ssa:
            kk = {'past': '%uS'}.get(k, f'%u{k}' if isinstance(k, int) else '%dk')
            body += [f'%e{n} = OpIAdd %uint %bw {kk}']
        else:
            kb = {'past': '%i4S'}.get(k, f'%i{4 * k}' if isinstance(k, int) else '%dk4')
            body += [f'%gb{n} = OpLoad %int %lb', f'%ad{n} = OpIAdd %int %gb{n} {kb}', f'OpStore %la{n} %ad{n}', f'%g{n} = OpLoad %int %la{n}',
                     f'%sr{n} = OpShiftRightLogical %int %g{n} %i2', f'%e{n}u = OpBitcast %uint %sr{n}', f'OpStore %lu{n} %e{n}u', f'%e{n}l = OpLoad %uint %lu{n}', f'%e{n} = OpBitcast %int %e{n}l']
        body += [f'%p{n} = OpAccessChain %pwu %sh %e{n}', f'OpStore %p{n} %u{n % 3}', f'%v{n} = OpLoad %uint %p{n}']
    if barrier: body += ['OpControlBarrier %u2 %u2 %u264']
    if whole: body += ['%all = OpLoad %arr %sh']
    locs = [] if ssa else ['%l0 = OpVariable %pff Function', '%l1 = OpVariable %pff Function', '%l2 = OpVariable %pfi Function', '%l3 = OpVariable %pfi Function',
                           '%lb = OpVariable %pfi Function'] + [f'%la{n} = OpVariable %pfi Function\n%lu{n} = OpVariable %pfu Function' for n in range(len(acc))]
    pre = ['%bp = OpAccessChain %pbu %buf %i0 %i0', '%dk = OpLoad %uint %bp', '%dk4i = OpBitcast %int %dk', '%dk4 = OpShiftLeftLogical %int %dk4i %i2'] if dyn else []
    consts = sorted({4 * k for k in offs} | {0, 1, 2, 4})
    return f'''OpCapability Shader
OpMemoryModel Logical GLSL450
OpEntryPoint GLCompute %main "main"{iface}
OpExecutionMode %main LocalSize {X} {Y} 1
OpName %sh "shared"
OpDecorate %lid BuiltIn LocalInvocationId
OpDecorate %lix BuiltIn LocalInvocationIndex
OpDecorate %ra ArrayStride 4
OpMemberDecorate %bb 0 Offset 0
OpDecorate %bb Block
OpDecorate %buf DescriptorSet 0
OpDecorate %buf Binding 1
%void = OpTypeVoid
%fn = OpTypeFunction %void
%uint = OpTypeInt 32 0
%int = OpTypeInt 32 1
%float = OpTypeFloat 32
%vec3 = OpTypeVector %uint 3
%pv3 = OpTypePointer Input %vec3
%pin = OpTypePointer Input %uint
%lid = OpVariable %pv3 Input
%lix = OpVariable %pin Input
%uN = OpConstant %uint {S * X * Y}
%arr = OpTypeArray %uint %uN
%pwa = OpTypePointer Workgroup %arr
%pwu = OpTypePointer Workgroup %uint
%sh = OpVariable %pwa Workgroup
%ra = OpTypeRuntimeArray %uint
%bb = OpTypeStruct %ra
%pbb = OpTypePointer StorageBuffer %bb
%pbu = OpTypePointer StorageBuffer %uint
%buf = OpVariable %pbb StorageBuffer
%pff = OpTypePointer Function %float
%pfi = OpTypePointer Function %int
%pfu = OpTypePointer Function %uint
{chr(10).join(f"%i{c} = OpConstant %int {c}" for c in consts)}
%iX = OpConstant %int {X}
%i4S = OpConstant %int {4 * S}
%uS = OpConstant %uint {S}
{chr(10).join(f"%u{c} = OpConstant %uint {c}" for c in sorted(set(offs) | {0, 1, 2}))}
%u264 = OpConstant %uint 264
%main = OpFunction %void None %fn
%ml = OpLabel
{chr(10).join(locs)}
{chr(10).join(pre)}
{chr(10).join(body)}
OpReturn
OpFunctionEnd
'''


def ops(data):
    w = struct.unpack('<%dI' % (len(data) // 4), data); i = 5; out = []
    while i < len(w): n = w[i] >> 16; out.append((w[i] & 0xffff, w[i + 1:i + n])); i += max(n, 1)
    return out


@unittest.skipIf(NDK is None, 'no Android NDK')
class SpvTlocal(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        assert NDK is not None
        cls.tmp = Path(tempfile.mkdtemp())
        tools = NDK / 'shader-tools' / HOST; cls.spv_as, cls.spv_val = tools / f'spirv-as{EXE}', tools / f'spirv-val{EXE}'
        cls.bin = NDK / 'toolchains/llvm/prebuilt' / HOST / 'bin'
        src = cls.tmp / 't.c'
        export = '__declspec(dllexport)' if os.name == 'nt' else '__attribute__((visibility("default")))'
        src.write_text(f'#include "spv_tlocal.h"\n{export} size_t run(const uint32_t *w, size_t n, uint32_t *sc, uint32_t *o, size_t cap, int *na, uint32_t *slot, int *why) '
                       f'{{ return spv_tlocal(w, n, sc, o, cap, na, slot, why); }}\n'
                       f'{export} int wanted(const uint32_t *w, size_t n) {{ return spv_tlocal_wanted(w, n); }}\n')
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
        cls.lib.run.restype = ctypes.c_size_t
        cls.lib.run.argtypes = [ctypes.c_void_p, ctypes.c_size_t, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_size_t, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_void_p]
        cls.lib.wanted.argtypes = [ctypes.c_void_p, ctypes.c_size_t]

    @classmethod
    def tearDownClass(cls): shutil.rmtree(cls.tmp, ignore_errors=True)

    def asm(self, text, name, env='vulkan1.1'):
        (self.tmp / f'{name}.spvasm').write_text(text)
        subprocess.run([self.spv_as, '--target-env', env, self.tmp / f'{name}.spvasm', '-o', self.tmp / f'{name}.spv'], check=True)
        data = (self.tmp / f'{name}.spv').read_bytes()
        r = subprocess.run([self.spv_val, '--target-env', env, self.tmp / f'{name}.spv'], capture_output=True, text=True); self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        return data

    def valid(self, data, name, envs):
        (self.tmp / f'{name}.out.spv').write_bytes(data)
        for env in envs:
            r = subprocess.run([self.spv_val, '--target-env', env, self.tmp / f'{name}.out.spv'], capture_output=True, text=True)
            self.assertEqual(r.returncode, 0, f'{env}: ' + r.stdout + r.stderr)

    def run_on(self, data, cap=None):
        n = len(data) // 4; w = (ctypes.c_uint32 * n).from_buffer_copy(data); cap = cap or 2 * n + 8192; o = (ctypes.c_uint32 * cap)()
        sc = (ctypes.c_uint32 * (3 * struct.unpack_from('<I', data, 12)[0]))(); why = ctypes.c_int(-1); na = ctypes.c_int(-1); slot = ctypes.c_uint32(0)
        k = self.lib.run(w, n, sc, o, cap, ctypes.byref(na), ctypes.byref(slot), ctypes.byref(why))
        return (bytes(o)[:4 * k] if k else None), na.value, slot.value, why.value

    def check(self, data, name, accesses, slot, envs=('vulkan1.1', 'vulkan1.3')):
        self.assertTrue(self.lib.wanted((ctypes.c_uint32 * (len(data) // 4)).from_buffer_copy(data), len(data) // 4))
        out, na, s, why = self.run_on(data); self.assertIsNotNone(out, why); assert out is not None
        self.assertEqual((na, s), (accesses, slot))
        self.valid(out, name, envs)
        o = ops(out)
        self.assertEqual([x for op, x in o if op == 59 and x[2] == 4], [])   # no Workgroup variable left
        old = {x[1] for op, x in ops(data) if op == 59}
        priv = [x[1] for op, x in o if op == 59 and x[2] == 6 and x[1] not in old]; self.assertEqual(len(priv), 1)
        const = {x[1]: x[2] for op, x in o if op == 43}
        chains = [x for op, x in o if op in (65, 66) and x[2] == priv[0]]
        self.assertEqual(len(chains), accesses)
        self.assertTrue(all(len(x) == 4 and const.get(x[3], 99) < slot for x in chains))   # each into its own slot by a constant word
        return o

    def test_debug_form(self): self.check(self.asm(cs(), 'dbg'), 'dbg', 3, 5)

    def test_ssa_index(self): self.check(self.asm(cs(ssa=True), 'ssa'), 'ssa', 3, 5)

    def test_kirby_shape(self): self.check(self.asm(cs(S=19, X=64, Y=4, offs=(0, 11, 18)), 'kar'), 'kar', 3, 19)   # dc18d866b6690050's slots

    def test_spirv_14(self):
        o = self.check(self.asm(cs(v14=True), 'v14', 'vulkan1.1spv1.4'), 'v14', 3, 5, envs=('vulkan1.1spv1.4', 'vulkan1.3'))
        priv = next(x[1] for op, x in o if op == 59 and x[2] == 6); self.assertIn(priv, next(x for op, x in o if op == 15))   # in the interface

    def test_barrier_left(self):
        out, na, s, why = self.run_on(self.asm(cs(barrier=True), 'bar')); self.assertIsNone(out); self.assertEqual(why, BARRIER)

    def test_other_invocations_slot_left(self):
        for ssa in (False, True):
            out, na, s, why = self.run_on(self.asm(cs(other=True, ssa=ssa), f'oth{ssa}')); self.assertIsNone(out); self.assertEqual(why, FORM)

    def test_offset_past_slot_left(self):
        out, na, s, why = self.run_on(self.asm(cs(past=True), 'past')); self.assertIsNone(out); self.assertEqual(why, FORM)

    def test_dynamic_offset_left(self):
        out, na, s, why = self.run_on(self.asm(cs(dyn=True), 'dyn')); self.assertIsNone(out); self.assertEqual(why, FORM)

    def test_whole_array_use_left(self):
        out, na, s, why = self.run_on(self.asm(cs(whole=True), 'whole')); self.assertIsNone(out); self.assertEqual(why, USE)

    def test_room(self):
        data = self.asm(cs(), 'room'); out, na, s, why = self.run_on(data, cap=len(data) // 4 + 4); self.assertIsNone(out); self.assertEqual(why, ROOM)

    @unittest.skipUnless(os.environ.get('DM_SPV_TLOCAL_MODULE'), 'DM_SPV_TLOCAL_MODULE (a translated module with per-invocation shared slots) not set')
    def test_game_module(self):
        p = Path(os.environ['DM_SPV_TLOCAL_MODULE']); data = p.read_bytes()
        n = len([1 for op, x in ops(data) if op in (65, 66) and x[2] in {y[1] for o2, y in ops(data) if o2 == 59 and y[2] == 4}])
        out, na, s, why = self.run_on(data); self.assertIsNotNone(out, why)
        self.check(data, 'game', n, s, envs=(ENV.get(struct.unpack_from('<I', data, 4)[0], 'vulkan1.1'), 'vulkan1.3'))
        print(f'\n{p.name}: {na} accesses to slots of {s} words made private')

    @unittest.skipUnless(os.environ.get('DM_SPV_DIR'), 'DM_SPV_DIR (a game\'s packed spv folder) not set')
    def test_game_modules(self):
        d = Path(os.environ['DM_SPV_DIR']); n = done = 0; bad = []; whys = {}
        for p in sorted(d.glob('*.spv')):
            data = p.read_bytes()
            if len(data) < 20 or not self.lib.wanted((ctypes.c_uint32 * (len(data) // 4)).from_buffer_copy(data), len(data) // 4): continue
            n += 1; out, na, s, why = self.run_on(data)
            if out is None: whys[why] = whys.get(why, 0) + 1; continue
            done += 1; (self.tmp / 'g.spv').write_bytes(out)
            r = subprocess.run([self.spv_val, '--target-env', ENV.get(struct.unpack_from('<I', data, 4)[0], 'vulkan1.1'), self.tmp / 'g.spv'], capture_output=True, text=True)
            if r.returncode: bad.append(f'{p.name}: {(r.stdout + r.stderr).strip()[:200]}')
            print(f'\n  {p.name}: {na} accesses, slots of {s} words')
        print(f'\n{n} compute modules with a Workgroup variable in {d}: {done} rewritten, left {whys} (1 form, 2 barrier, 3 other use), invalid {len(bad)}')
        self.assertFalse(bad, '\n'.join(bad[:10]))


if __name__ == '__main__':
    unittest.main()
