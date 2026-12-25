"""dm/android/spv_u16.h (the translator's 16-bit stores to a storage buffer, compare-and-swap loops on the word, made one store through a 16-bit view of the buffer), built
for the PC and run on compute shaders assembled with the NDK's spirv-as in the translator's form (GlobalToStorage.GenerateAtomicCasLoop: a helper with DebugMode locals
and an inline SSA loop; a BufferBlock in the Uniform class, as SPIR-V 1.3 modules declare it, and a Block in StorageBuffer for 1.4); spirv-val checks each result. An 8-bit
store (count 8), a loop whose compare-and-swap's value is not the insert, and a float add loop are left. Skipped without the NDK.
With DM_SPV_U16_MODULE=<a translated module with such stores> (Kirby Air Riders' d8d294963dce6750.spv: 48 calls of one helper), also checks that module: valid for
Vulkan 1.1 and 1.3, no compare-and-swap left in the helper, every call still made. With DM_SPV_DIR=<a game's packed spv folder>, every module there with such a loop:
each result must pass spirv-val."""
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
from test_spv_fsum import cs as fadd_cs   # noqa: E402

FORM, ROOM = 1, 2   # spv_u16.h's reasons
ENV = {0x10300: 'vulkan1.1', 0x10400: 'vulkan1.1spv1.4', 0x10500: 'vulkan1.2', 0x10600: 'vulkan1.3'}


def cs(calls=3, count=16, ssa=False, sb=False, value_bfi=True):
    """A compute shader that writes a 16-bit value (the low half of each invocation's index) at byte address 2 * index + 2 * call of a storage buffer through the
    translator's loop: load the word, BitFieldInsert at (address & 3) << 3 with `count` bits, OpAtomicCompareExchange, again while the word changed. ssa: the loop inline
    in main without locals, else a helper called `calls` times with every value through a Function local, as DebugMode writes it; sb: the buffer a Block in the
    StorageBuffer class (SPIR-V 1.4), else a BufferBlock in Uniform; value_bfi: False makes the compare-and-swap's value the word plus the value (an IAdd) instead"""
    cls = 'StorageBuffer' if sb else 'Uniform'
    iface = ' %buf %buf2' if sb else ''
    merge = (lambda o, v, off: f'OpBitFieldInsert %uint {o} {v} {off} %u{count}') if value_bfi else (lambda o, v, off: f'OpIAdd %uint {o} {v}')
    head = f'''OpCapability Shader
OpMemoryModel Logical GLSL450
OpEntryPoint GLCompute %main "main" %lid{iface}
OpExecutionMode %main LocalSize 16 16 1
OpDecorate %lid BuiltIn LocalInvocationId
OpDecorate %ra ArrayStride 4
OpDecorate %bb {"Block" if sb else "BufferBlock"}
OpMemberDecorate %bb 0 Offset 0
OpDecorate %buf DescriptorSet 0
OpDecorate %buf Binding 6
OpDecorate %buf2 DescriptorSet 0
OpDecorate %buf2 Binding 5
%void = OpTypeVoid
%fn = OpTypeFunction %void
%uint = OpTypeInt 32 0
%int = OpTypeInt 32 1
%float = OpTypeFloat 32
%bool = OpTypeBool
%v3uint = OpTypeVector %uint 3
%ra = OpTypeRuntimeArray %uint
%bb = OpTypeStruct %ra
%pbb = OpTypePointer {cls} %bb
%psu = OpTypePointer {cls} %uint
%buf = OpVariable %pbb {cls}
%buf2 = OpVariable %pbb {cls}
%pv3 = OpTypePointer Input %v3uint
%lid = OpVariable %pv3 Input
%pfi = OpTypePointer Function %int
%pfu = OpTypePointer Function %uint
%pff = OpTypePointer Function %float
%pfb = OpTypePointer Function %bool
%hfn = OpTypeFunction %void %pfi %pfi
%i0 = OpConstant %int 0
%i1 = OpConstant %int 1
%i2 = OpConstant %int 2
%i3 = OpConstant %int 3
%u0 = OpConstant %uint 0
%u1 = OpConstant %uint 1
%u8 = OpConstant %uint 8
%u16 = OpConstant %uint 16
'''
    if ssa:
        body = '''%main = OpFunction %void None %fn
%ml = OpLabel
%lv = OpLoad %v3uint %lid
%x = OpCompositeExtract %uint %lv 0
%xi = OpBitcast %int %x
%ad = OpShiftLeftLogical %int %xi %i1
%wi = OpShiftRightLogical %int %ad %i2
%bo = OpBitwiseAnd %int %ad %i3
%bs = OpShiftLeftLogical %int %bo %i3
%bsu = OpBitcast %uint %bs
%p2 = OpAccessChain %psu %buf2 %i0 %xi
OpStore %p2 %x
OpBranch %h
%h = OpLabel
OpLoopMerge %m %c None
OpBranch %b
%b = OpLabel
%p = OpAccessChain %psu %buf %i0 %wi
%o = OpLoad %uint %p
%nv = ''' + merge('%o', '%x', '%bsu') + '''
%q = OpAccessChain %psu %buf %i0 %wi
%r = OpAtomicCompareExchange %uint %q %u1 %u0 %u0 %nv %o
%ne = OpINotEqual %bool %r %o
OpBranch %c
%c = OpLabel
OpBranchConditional %ne %h %m
%m = OpLabel
OpReturn
OpFunctionEnd
'''
        return head + body
    main = ['%main = OpFunction %void None %fn', '%ml = OpLabel'] + [f'%a{n} = OpVariable %pfi Function\n%vv{n} = OpVariable %pfi Function' for n in range(calls)] + [
        '%lv = OpLoad %v3uint %lid', '%x = OpCompositeExtract %uint %lv 0', '%xi = OpBitcast %int %x', '%ad = OpShiftLeftLogical %int %xi %i1',
        '%p2 = OpAccessChain %psu %buf2 %i0 %xi', 'OpStore %p2 %x']
    for n in range(calls):
        main += [f'%e{n} = OpIAdd %int %ad %i{2 * n}' if 2 * n <= 3 else f'%e{n} = OpIAdd %int %ad %ad', f'OpStore %a{n} %e{n}', f'OpStore %vv{n} %xi', f'%fc{n} = OpFunctionCall %void %st %a{n} %vv{n}']
    main += ['OpReturn', 'OpFunctionEnd']
    helper = '''%st = OpFunction %void None %hfn
%pa = OpFunctionParameter %pfi
%pv = OpFunctionParameter %pfi
%hl = OpLabel
%lw = OpVariable %pfu Function
%lb = OpVariable %pfi Function
%ls = OpVariable %pfi Function
%lc = OpVariable %pfb Function
%lo = OpVariable %pff Function
%ln = OpVariable %pfi Function
%lr = OpVariable %pfu Function
%a0_ = OpLoad %int %pa
%a1_ = OpShiftRightLogical %int %a0_ %i2
%a2_ = OpBitcast %uint %a1_
OpStore %lw %a2_
%a3_ = OpLoad %int %pa
%a4_ = OpBitwiseAnd %int %a3_ %i3
OpStore %lb %a4_
%a5_ = OpLoad %int %lb
%a6_ = OpShiftLeftLogical %int %a5_ %i3
OpStore %ls %a6_
OpBranch %h
%h = OpLabel
OpLoopMerge %m %c None
OpBranch %b
%b = OpLabel
%w1 = OpLoad %uint %lw
%w2 = OpBitcast %int %w1
%p = OpAccessChain %psu %buf %i0 %w2
%o = OpLoad %uint %p
%of = OpBitcast %float %o
OpStore %lo %of
%o2 = OpLoad %float %lo
%o3 = OpBitcast %uint %o2
%vl1 = OpLoad %int %pv
%vl2 = OpBitcast %uint %vl1
%s1 = OpLoad %int %ls
%s2 = OpBitcast %uint %s1
%nv = ''' + merge('%o3', '%vl2', '%s2') + '''
%nvi = OpBitcast %int %nv
OpStore %ln %nvi
%w3 = OpLoad %uint %lw
%w4 = OpBitcast %int %w3
%q = OpAccessChain %psu %buf %i0 %w4
%o4 = OpLoad %float %lo
%o5 = OpBitcast %uint %o4
%n1 = OpLoad %int %ln
%n2 = OpBitcast %uint %n1
%r = OpAtomicCompareExchange %uint %q %u1 %u0 %u0 %n2 %o5
OpStore %lr %r
%r1 = OpLoad %uint %lr
%r2 = OpBitcast %int %r1
%o6 = OpLoad %float %lo
%o7 = OpBitcast %int %o6
%ne = OpINotEqual %bool %r2 %o7
OpStore %lc %ne
OpBranch %c
%c = OpLabel
%cc = OpLoad %bool %lc
OpBranchConditional %cc %h %m
%m = OpLabel
OpReturn
OpFunctionEnd
'''
    return head + '\n'.join(main) + '\n' + helper


def ops(data):
    w = struct.unpack('<%dI' % (len(data) // 4), data); i = 5; out = []
    while i < len(w): n = w[i] >> 16; out.append((w[i] & 0xffff, w[i + 1:i + n])); i += max(n, 1)
    return out


def functions(o):
    """{function id: its instructions}"""
    fs, cur = {}, None
    for op, x in o:
        if op == 54: cur = x[1]; fs[cur] = []
        if cur is not None: fs[cur].append((op, x))
        if op == 56: cur = None
    return fs


@unittest.skipIf(NDK is None, 'no Android NDK')
class SpvU16(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        assert NDK is not None
        cls.tmp = Path(tempfile.mkdtemp())
        tools = NDK / 'shader-tools' / HOST; cls.spv_as, cls.spv_val = tools / f'spirv-as{EXE}', tools / f'spirv-val{EXE}'
        cls.bin = NDK / 'toolchains/llvm/prebuilt' / HOST / 'bin'
        src = cls.tmp / 't.c'
        export = '__declspec(dllexport)' if os.name == 'nt' else '__attribute__((visibility("default")))'
        src.write_text(f'#include "spv_u16.h"\n{export} size_t run(const uint32_t *w, size_t n, uint32_t *sc, uint32_t *o, size_t cap, int *ns, int *why) {{ return spv_u16(w, n, sc, o, cap, ns, why); }}\n'
                       f'{export} int wanted(const uint32_t *w, size_t n) {{ return spv_u16_wanted(w, n); }}\n')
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
        cls.lib.run.argtypes = [ctypes.c_void_p, ctypes.c_size_t, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_size_t, ctypes.c_void_p, ctypes.c_void_p]
        cls.lib.wanted.argtypes = [ctypes.c_void_p, ctypes.c_size_t]

    @classmethod
    def tearDownClass(cls): shutil.rmtree(cls.tmp, ignore_errors=True)

    def asm(self, text, name, env='vulkan1.1'):
        (self.tmp / f'{name}.spvasm').write_text(text)
        subprocess.run([self.spv_as, '--target-env', env, self.tmp / f'{name}.spvasm', '-o', self.tmp / f'{name}.spv'], check=True)
        return (self.tmp / f'{name}.spv').read_bytes()

    def valid(self, data, name, env='vulkan1.1'):
        (self.tmp / f'{name}.out.spv').write_bytes(data)
        r = subprocess.run([self.spv_val, '--target-env', env, self.tmp / f'{name}.out.spv'], capture_output=True, text=True)
        self.assertEqual(r.returncode, 0, f'{env}: ' + r.stdout + r.stderr)

    def run_on(self, data, cap=None):
        n = len(data) // 4; w = (ctypes.c_uint32 * n).from_buffer_copy(data); cap = cap or 2 * n + 4096; o = (ctypes.c_uint32 * cap)()
        sc = (ctypes.c_uint32 * (3 * struct.unpack_from('<I', data, 12)[0]))(); why = ctypes.c_int(-1); ns = ctypes.c_int(-1)
        k = self.lib.run(w, n, sc, o, cap, ctypes.byref(ns), ctypes.byref(why))
        return (bytes(o)[:4 * k] if k else None), ns.value, why.value

    def check(self, data, name, stores, envs=('vulkan1.1', 'vulkan1.3')):
        self.assertTrue(self.lib.wanted((ctypes.c_uint32 * (len(data) // 4)).from_buffer_copy(data), len(data) // 4))
        out, ns, why = self.run_on(data); self.assertIsNotNone(out, why); assert out is not None
        self.assertEqual(ns, stores)
        for env in envs: self.valid(out, name, env)
        o, oi = ops(out), ops(data)
        caps = {x[0] for op, x in o if op == 17}; self.assertTrue({4433, 22} <= caps)   # StorageBuffer16BitAccess (StorageUniformBufferBlock16), Int16
        self.assertEqual(len([x for op, x in o if op == 230]), len([x for op, x in oi if op == 230]) - stores)   # the loops' compare-and-swaps gone
        u16 = {x[0] for op, x in o if op == 21 and x[1] == 16 and x[2] == 0}; self.assertEqual(len(u16), 1)
        conv = {x[1] for op, x in o if op == 113 and x[0] in u16}; self.assertEqual(len(conv), stores)   # OpUConvert to 16 bits
        self.assertEqual(len([x for op, x in o if op == 62 and x[1] in conv]), stores)   # each stored
        # the view: a variable with the buffer's set and binding, both Aliased
        dec = {}
        for op, x in o:
            if op == 71: dec.setdefault(x[0], []).append(tuple(x[1:]))
        old = {x[1] for op, x in oi if op == 59}; new = [x[1] for op, x in o if op == 59 and x[1] not in old]
        self.assertEqual(len(new), 1)
        b = [d for d in dec[new[0]] if d[0] == 33]; s = [d for d in dec[new[0]] if d[0] == 34]
        self.assertEqual((b, s), ([(33, 6)], [(34, 0)]))
        orig = next(v for v, d in dec.items() if v in old and (33, 6) in d)
        self.assertIn((20,), dec[new[0]]); self.assertIn((20,), dec[orig])
        return o

    def test_debug_helper(self): self.check(self.asm(cs(), 'dbg'), 'dbg', 1)

    def test_ssa_inline(self): self.check(self.asm(cs(ssa=True), 'ssa'), 'ssa', 1)

    def test_spirv_14_storage_buffer(self):
        data = self.asm(cs(sb=True), 'v14', 'vulkan1.1spv1.4'); o = self.check(data, 'v14', 1, envs=('vulkan1.1spv1.4', 'vulkan1.3'))
        ep0, ep = next(x for op, x in ops(data) if op == 15), next(x for op, x in o if op == 15)
        old = {x[1] for op, x in ops(data) if op == 59}; view = next(x[1] for op, x in o if op == 59 and x[1] not in old)
        self.assertEqual(ep, ep0 + (view,))   # the view in the entry point's interface, as SPIR-V 1.4 wants every global it uses

    def test_byte_store_left(self):   # count 8: no 8-bit storage capability for a Uniform BufferBlock
        out, ns, why = self.run_on(self.asm(cs(count=8), 'u8')); self.assertIsNone(out); self.assertEqual((ns, why), (0, FORM))

    def test_other_value_left(self):   # the compare-and-swap's value an add of the word: an atomic of another kind
        out, ns, why = self.run_on(self.asm(cs(value_bfi=False), 'add')); self.assertIsNone(out); self.assertEqual(why, FORM)

    def test_float_add_loop_left(self):
        data = self.asm(fadd_cs(), 'fadd'); out, ns, why = self.run_on(data); self.assertIsNone(out); self.assertIn(why, (0, FORM))

    def test_room(self):
        data = self.asm(cs(), 'room'); out, ns, why = self.run_on(data, cap=len(data) // 4 + 4); self.assertIsNone(out); self.assertEqual(why, ROOM)

    @unittest.skipUnless(os.environ.get('DM_SPV_U16_MODULE'), 'DM_SPV_U16_MODULE (a translated module with 16-bit compare-and-swap stores) not set')
    def test_game_module(self):
        p = Path(os.environ['DM_SPV_U16_MODULE']); data = p.read_bytes(); oi = ops(data)
        fi = functions(oi); cas_fn = [f for f, body in fi.items() if any(op == 230 for op, _ in body)]
        calls = {f: len([x for op, x in oi if op == 57 and x[2] == f]) for f in cas_fn}
        o = self.check(data, 'game', sum(len([1 for op, _ in fi[f] if op == 230]) for f in cas_fn))
        fo = functions(o)
        for f in cas_fn:
            self.assertFalse(any(op == 230 for op, _ in fo[f]), f'function %{f} keeps a compare-and-swap')
            self.assertEqual(len([x for op, x in o if op == 57 and x[2] == f]), calls[f])   # every call still made, to the same function
        print(f'\n{p.name}: helpers {[(f, calls[f]) for f in cas_fn]} rewritten')

    @unittest.skipUnless(os.environ.get('DM_SPV_DIR'), 'DM_SPV_DIR (a game\'s packed spv folder) not set')
    def test_game_modules(self):
        d = Path(os.environ['DM_SPV_DIR']); n = done = stores = 0; bad = []
        for p in sorted(d.glob('*.spv')):
            data = p.read_bytes()
            if len(data) < 20 or not self.lib.wanted((ctypes.c_uint32 * (len(data) // 4)).from_buffer_copy(data), len(data) // 4): continue
            n += 1; out, ns, why = self.run_on(data)
            if out is None: continue
            done += 1; stores += ns; (self.tmp / 'g.spv').write_bytes(out)
            r = subprocess.run([self.spv_val, '--target-env', ENV.get(struct.unpack_from('<I', data, 4)[0], 'vulkan1.1'), self.tmp / 'g.spv'], capture_output=True, text=True)
            if r.returncode: bad.append(f'{p.name}: {(r.stdout + r.stderr).strip()[:200]}')
        print(f'\n{n} modules with a compare-and-swap, an insert and a loop in {d}: {done} rewritten ({stores} stores), invalid {len(bad)}')
        self.assertFalse(bad, '\n'.join(bad[:10]))


if __name__ == '__main__':
    unittest.main()
