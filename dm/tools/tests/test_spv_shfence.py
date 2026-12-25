"""dm/android/spv_shfence.h (a compute shader's shared memory load fenced from the same invocation's earlier shared memory store where no barrier lies between them,
nxnative's SharedMemoryFence for Vulkan), built for the PC with the NDK's clang and run on compute shaders assembled with its spirv-as; spirv-val checks every result
for Vulkan 1.1 and 1.3. Fenced: a store then a load (one fence before the load), a run of stores (one), a barrier without WorkgroupMemory between, a store at the bottom
of a loop body reaching the load in its header over the back edge, atomics (an atomic after a store, a load after an atomic, an atomic load), a store on one branch
reaching a load after the merge, an OpSwitch case; a store in the block that ends in the branch carried over each edge (OpBranchConditional's true edge, its false
edge, OpSwitch's cases and default), calls (a callee that loads shared memory, directly or through a parameter, after the caller's store; a load after a callee that
stores; a store pending over a callee that touches no shared memory, fenced at the load after the call, not before it), Modf and Frexp on a Workgroup pointer (a load
and a store each), a module with neither the scope nor the semantics constant (nor a 32-bit integer type); and spv_tgspill after it, as lm_code runs them: the fence
takes UniformMemory with the module's barrier. Every fence is the only instruction added in its place, OpMemoryBarrier Workgroup 0x108, and no OpControlBarrier is
added. Left as they are: a barrier or a memory barrier between, stores at the end, a loop whose body ends with a barrier, a store after the loop, a call with nothing
pending, no Workgroup memory, a fragment shader; out too small (ROOM, with the fences needed for the retry). With DM_SPV_SHFENCE_MODULES=<translated modules,
separated by ;, each <path> or <path>=<fences>> (Kirby Air Riders' 1927ff971edb3600.spv), those: fences counted, valid, and as many as given (0: left as it is), else as
KNOWN has for the shaders named in hangs, else at least one. With DM_SPV_DIR=<a game's packed spv folder>, every compute module with a Workgroup variable there, in
DM_SPV_SHFENCE_JOBS processes (default: the CPUs): every rewritten one valid, KNOWN's counts for those it has, counts of modules rewritten and fences added (and of
Kirby's list kernel family: storage through c0 words 196, 220, 228 and 232). Skipped without the NDK."""
import ctypes
import json
import multiprocessing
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

NONE, FNS, ROOM, FORM = 0, 1, 2, 3   # spv_shfence.h's reasons
ENV = {0x10300: 'vulkan1.1', 0x10400: 'vulkan1.1spv1.4', 0x10500: 'vulkan1.2', 0x10600: 'vulkan1.3'}
FAMILY = {196, 220, 228, 232}   # gfx_vk_draw.inc lc_family
# The fences Kirby Air Riders' shaders that DM_VK_BC named in City Trial GPU hangs take, as translated on 2026-11-23 (040077201BE50000_build/spv): 1927ff971edb3600 and
# 58943cd07344d995 are of the list kernel family, 6eb4a59cfe57e6d4 is not (c0 words 196, 200, 204 only: DM_SPV_SHFENCE takes it by its key), and 6735f3e5928792b5 and
# 0cadc08613e7657d have no Workgroup variable (nothing for the pass to do). A count that changes with the same translation is the pass fencing more or less than it did
KNOWN = {'1927ff971edb3600': 12, '58943cd07344d995': 14, '6eb4a59cfe57e6d4': 2, '6735f3e5928792b5': 0, '0cadc08613e7657d': 0}

HEAD = '''OpCapability Shader
OpMemoryModel Logical GLSL450
OpEntryPoint GLCompute %main "main" %lid
OpExecutionMode %main LocalSize 64 1 1
OpDecorate %lid BuiltIn LocalInvocationId
OpDecorate %ra ArrayStride 4
OpMemberDecorate %bb 0 Offset 0
OpDecorate %bb Block
OpDecorate %buf DescriptorSet 0
OpDecorate %buf Binding 0
%void = OpTypeVoid
%fn = OpTypeFunction %void
%bool = OpTypeBool
%uint = OpTypeInt 32 0
%v3 = OpTypeVector %uint 3
%pin = OpTypePointer Input %v3
%lid = OpVariable %pin Input
%pinu = OpTypePointer Input %uint
%u0 = OpConstant %uint 0
%u1 = OpConstant %uint 1
%u2 = OpConstant %uint 2
%u3 = OpConstant %uint 3
%u264 = OpConstant %uint 264
%u64 = OpConstant %uint 64
%arr = OpTypeArray %uint %u64
%pwa = OpTypePointer Workgroup %arr
%pwu = OpTypePointer Workgroup %uint
%sh = OpVariable %pwa Workgroup
%ra = OpTypeRuntimeArray %uint
%bb = OpTypeStruct %ra
%pbb = OpTypePointer StorageBuffer %bb
%pbu = OpTypePointer StorageBuffer %uint
%buf = OpVariable %pbb StorageBuffer
%pfu = OpTypePointer Function %uint
%fnu = OpTypeFunction %uint
%fnp = OpTypeFunction %uint %pwa
%EXTRA%
%main = OpFunction %void None %fn
%entry = OpLabel
%cv = OpVariable %pfu Function
OpStore %cv %u0
%x = OpAccessChain %pinu %lid %u0
%i = OpLoad %uint %x
%j = OpBitwiseXor %uint %i %u1
%ps = OpAccessChain %pwu %sh %i
%pl = OpAccessChain %pwu %sh %j
%po = OpAccessChain %pbu %buf %u0 %i
%BODY%
OpReturn
OpFunctionEnd
%FUNCS%
'''


def module(body, extra='', funcs=''):
    return HEAD.replace('%EXTRA%', extra).replace('%BODY%', body).replace('%FUNCS%', funcs)


LOOP = '''OpBranch %hdr
%hdr = OpLabel
%v = OpLoad %uint %pl
%n = OpLoad %uint %cv
%cnd = OpULessThan %bool %n %u64
OpLoopMerge %merge %cont None
OpBranchConditional %cnd %body %merge
%body = OpLabel
OpStore %ps %v
%BAR%
OpBranch %cont
%cont = OpLabel
%n1 = OpIAdd %uint %n %u1
OpStore %cv %n1
OpBranch %hdr
%merge = OpLabel
OpStore %po %v'''

PLAIN = '%h = OpFunction %uint None %fnu\n%hl = OpLabel\nOpReturnValue %u1\nOpFunctionEnd'   # a callee that touches no shared memory


def ops(data):
    w = struct.unpack('<%dI' % (len(data) // 4), data); i = 5; out = []
    while i < len(w): n = w[i] >> 16; out.append((w[i] & 0xffff, w[i + 1:i + n])); i += max(n, 1)
    return out


def fences(out, data):
    """[(the next instruction's opcode, the function's block it is in, scope, semantics)] for each OpMemoryBarrier of out that data, the module it was made from,
    lacks: the pass only adds instructions, so out's instructions in order are data's with some put between (a fence never goes right before a barrier)"""
    a, o = ops(data), ops(out); k = {x[1]: x[2] for op, x in o if op == 43 and len(x) == 3}; res = []; blk = -1; i = 0
    for q, (op, x) in enumerate(o):
        if op == 54: blk = -1
        if op == 248: blk += 1
        if i < len(a) and a[i] == (op, x): i += 1; continue
        if op == 225: res.append((o[q + 1][0], blk, k.get(x[0]), k.get(x[1])))
    assert i == len(a), 'an instruction of the module was changed or dropped'
    return res


def build(tmp):
    """the pass as a DLL (Windows) or shared object, with its macros as functions → its path"""
    bin_ = NDK / 'toolchains/llvm/prebuilt' / HOST / 'bin'
    src = tmp / 'f.c'
    export = '__declspec(dllexport)' if os.name == 'nt' else '__attribute__((visibility("default")))'
    src.write_text(f'#include "spv_shfence.h"\n#include "spv_tgspill.h"\n'
                   f'{export} size_t run(const uint32_t *w, size_t n, uint32_t *sc, uint32_t *o, size_t cap, int *nf, int *why) {{ return spv_shfence(w, n, sc, o, cap, nf, why); }}\n'
                   f'{export} int wanted(const uint32_t *w, size_t n) {{ return spv_shfence_wanted(w, n); }}\n'
                   f'{export} size_t scratch(uint32_t bound) {{ return SPV_SHFENCE_SCRATCH(bound); }}\n'
                   f'{export} size_t extra(size_t nf) {{ return SPV_SHFENCE_EXTRA(nf); }}\n'
                   f'{export} size_t tgs(const uint32_t *w, size_t n, uint32_t *sc, uint32_t *o, size_t cap) {{ return spv_tgs_bytes(w, n, sc) > 0 ? spv_tgspill(w, n, 110, sc, o, cap) : 0; }}\n')
    env = dict(os.environ, MSYS_NO_PATHCONV='1')
    if os.name == 'nt':   # no C library: a DLL linked by lld alone
        subprocess.run([bin_ / 'clang.exe', '--target=x86_64-pc-windows-msvc', '-ffreestanding', '-nostdlib', '-O1', '-Wall', '-Wextra', '-Werror', '-I', REPO / 'dm/android', '-c', src,
                        '-o', tmp / 'f.obj'], check=True)
        subprocess.run([bin_ / 'ld.lld.exe', '-flavor', 'link', '-dll', '-noentry', f'-out:{tmp / "f.dll"}', str(tmp / 'f.obj')], check=True, env=env)
        return tmp / 'f.dll'
    cc = ['xcrun', 'clang'] if sys.platform == 'darwin' else [shutil.which('clang') or bin_ / 'clang']   # the system's clang, as test_spv_limits.py explains
    subprocess.run([*cc, '-shared', '-fPIC', '-O1', '-Wall', '-Wextra', '-Werror', '-I', REPO / 'dm/android', src, '-o', tmp / 'f.so'], check=True)
    return tmp / 'f.so'


def load(path):
    lib = ctypes.CDLL(str(path))
    lib.run.restype = ctypes.c_size_t; lib.scratch.restype = ctypes.c_size_t; lib.extra.restype = ctypes.c_size_t
    lib.run.argtypes = [ctypes.c_void_p, ctypes.c_size_t, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_size_t, ctypes.c_void_p, ctypes.c_void_p]
    lib.wanted.argtypes = [ctypes.c_void_p, ctypes.c_size_t]; lib.scratch.argtypes = [ctypes.c_uint32]; lib.extra.argtypes = [ctypes.c_size_t]
    lib.tgs.restype = ctypes.c_size_t; lib.tgs.argtypes = [ctypes.c_void_p, ctypes.c_size_t, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_size_t]
    return lib


def run_on(lib, data, cap=None):
    """→ (the rewritten module or None, fences, why), with the caller's retry when out was too small (as spv_fit_shfence does)"""
    n = len(data) // 4; w = (ctypes.c_uint32 * n).from_buffer_copy(data); bound = w[3]
    sc = (ctypes.c_uint32 * lib.scratch(bound))(); nf, why = ctypes.c_int(-1), ctypes.c_int(-1)
    first = cap or n + n // 16 + lib.extra(0)
    o = (ctypes.c_uint32 * first)(); k = lib.run(w, n, sc, o, first, ctypes.byref(nf), ctypes.byref(why))
    if not k and why.value == ROOM and cap is None:
        cap2 = n + lib.extra(nf.value); o = (ctypes.c_uint32 * cap2)(); k = lib.run(w, n, sc, o, cap2, ctypes.byref(nf), ctypes.byref(why))
    return (bytes(o)[:4 * k] if k else None), nf.value, why.value


# ---- the folder run, in worker processes (spawned: each loads the library itself) ----
_W = {}


def _winit(lib_path, spv_val, tmp):
    _W['lib'] = load(lib_path); _W['val'] = spv_val; _W['tmp'] = Path(tmp)


def _wone(p):
    """one module → (name, family, wanted, fences, why, error or None)"""
    p = Path(p); lib = _W['lib']
    rj = p.with_name(p.name.split('.')[0] + '.res.json'); fam = False
    try:
        r = json.loads(rj.read_text(encoding='utf-8'))
        if r.get('stage') != 'cs': return p.name, False, 0, 0, NONE, None
        fam = FAMILY <= {s.get('cb_offset') for s in r.get('sbufs', []) if s.get('cb_slot') == 0}
    except (OSError, ValueError): pass
    data = p.read_bytes()
    if len(data) < 20 or not lib.wanted((ctypes.c_uint32 * (len(data) // 4)).from_buffer_copy(data), len(data) // 4): return p.name, fam, 0, 0, NONE, None
    out, nf, why = run_on(lib, data)
    err = None
    if out:
        q = _W['tmp'] / f'{os.getpid()}.spv'; q.write_bytes(out)
        for env in (ENV.get(struct.unpack_from('<I', data, 4)[0], 'vulkan1.1'), 'vulkan1.3'):
            r = subprocess.run([_W['val'], '--target-env', env, q], capture_output=True, text=True)
            if r.returncode: err = f'{env}: {(r.stdout + r.stderr).strip()[:300]}'; break
        f = fences(out, data)
        if len(f) != nf or not all(c == 2 and d == 0x108 for a, b, c, d in f): err = (err or '') + f' fences differ ({len(f)} added, {nf} counted)'
    return p.name, fam, 1, nf if out else 0, why, err


@unittest.skipIf(NDK is None, 'no Android NDK')
class SpvShfence(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        assert NDK is not None
        cls.tmp = Path(tempfile.mkdtemp())
        tools = NDK / 'shader-tools' / HOST; cls.spv_as, cls.spv_val = tools / f'spirv-as{EXE}', tools / f'spirv-val{EXE}'
        cls.lib_path = build(cls.tmp); cls.lib = load(cls.lib_path)

    @classmethod
    def tearDownClass(cls):
        cls.lib = None
        shutil.rmtree(cls.tmp, ignore_errors=True)

    def asm(self, text, name):
        (self.tmp / f'{name}.spvasm').write_text(text)
        subprocess.run([self.spv_as, '--target-env', 'vulkan1.1', self.tmp / f'{name}.spvasm', '-o', self.tmp / f'{name}.spv'], check=True)
        data = (self.tmp / f'{name}.spv').read_bytes(); self.valid(data, f'{name}_in')
        return data

    def valid(self, data, name, envs=('vulkan1.1', 'vulkan1.3')):
        (self.tmp / f'{name}.out.spv').write_bytes(data)
        for env in envs:
            r = subprocess.run([self.spv_val, '--target-env', env, self.tmp / f'{name}.out.spv'], capture_output=True, text=True)
            self.assertEqual(r.returncode, 0, f'{name} {env}: ' + r.stdout + r.stderr)

    def fenced(self, text, name, want):
        """the module through the pass: want fences [(next opcode, block)], each Workgroup 0x108, the result valid → the fences"""
        data = self.asm(text, name); out, nf, why = run_on(self.lib, data)
        self.assertIsNotNone(out, f'why {why}'); assert out is not None
        self.valid(out, name)
        f = fences(out, data)
        self.assertEqual(nf, len(f)); self.assertEqual([(a, b) for a, b, c, d in f], want)
        self.assertTrue(all(c == 2 and d == 0x108 for a, b, c, d in f), f)
        self.assertEqual(sum(op == 224 for op, x in ops(out)), sum(op == 224 for op, x in ops(data)))   # no OpControlBarrier added
        return out

    def left(self, text, name, why=NONE):
        data = self.asm(text, name); out, nf, w = run_on(self.lib, data)
        self.assertIsNone(out); self.assertEqual(w, why)

    # ---- fenced ----
    def test_store_then_load(self):
        self.fenced(module('OpStore %ps %i\n%v = OpLoad %uint %pl\nOpStore %po %v'), 'sl', [(61, 0)])

    def test_run_of_stores_one_fence(self):
        self.fenced(module('OpStore %ps %i\nOpStore %pl %i\nOpStore %ps %j\n%v = OpLoad %uint %pl\n%v2 = OpLoad %uint %ps\n%s = OpIAdd %uint %v %v2\nOpStore %po %s'), 'run', [(61, 0)])

    def test_store_load_store_load(self):   # Unreal's downsweep: STS / LDS / STS / LDS, a fence before each load
        self.fenced(module('OpStore %ps %i\n%v = OpLoad %uint %pl\nOpStore %ps %v\n%v2 = OpLoad %uint %pl\nOpStore %po %v2'), 'slsl', [(61, 0), (61, 0)])

    def test_barrier_without_workgroup_memory(self):   # an execution barrier alone orders no memory
        self.fenced(module('OpStore %ps %i\nOpControlBarrier %u2 %u2 %u0\n%v = OpLoad %uint %pl\nOpStore %po %v'), 'bar0', [(61, 0)])

    def test_subgroup_scope_memory_barrier(self):   # a memory barrier at subgroup scope does not order the workgroup's shared memory
        self.fenced(module('OpStore %ps %i\nOpMemoryBarrier %u3 %u264\n%v = OpLoad %uint %pl\nOpStore %po %v'), 'sgbar', [(61, 0)])

    def test_loop_back_edge(self):   # the body's store reaches the header's load on the next trip
        self.fenced(module(LOOP.replace('%BAR%', '')), 'loop', [(61, 1)])

    def test_atomics(self):   # an atomic after a store; a load after an atomic; an atomic load, after which nothing is pending
        self.fenced(module('OpStore %ps %i\n%a = OpAtomicIAdd %uint %pl %u2 %u0 %u1\n%v = OpLoad %uint %ps\nOpStore %pl %v\n%b = OpAtomicLoad %uint %ps %u2 %u0\n'
                           '%v2 = OpLoad %uint %pl\n%s = OpIAdd %uint %a %b\n%s2 = OpIAdd %uint %s %v2\nOpStore %po %s2'), 'atom', [(234, 0), (61, 0), (227, 0)])

    def test_atomic_or_then_load(self):   # Kirby's list kernels: atomic ORs on shared memory, then a load
        self.fenced(module('%a = OpAtomicOr %uint %ps %u1 %u0 %i\n%v = OpLoad %uint %pl\n%s = OpIAdd %uint %a %v\nOpStore %po %s'), 'aor', [(61, 0)])

    def test_branch_store_reaches_merge(self):   # stored on one branch only: the fence is at the load after the merge
        body = ('%cnd = OpULessThan %bool %i %u1\nOpSelectionMerge %m None\nOpBranchConditional %cnd %t %m\n%t = OpLabel\nOpStore %ps %i\nOpBranch %m\n'
                '%m = OpLabel\n%v = OpLoad %uint %pl\nOpStore %po %v')
        self.fenced(module(body), 'br', [(61, 2)])

    def test_switch_case_store(self):
        body = ('OpSelectionMerge %m None\nOpSwitch %i %d 1 %c1 2 %c2\n%c1 = OpLabel\nOpStore %ps %i\nOpBranch %m\n%c2 = OpLabel\nOpBranch %m\n%d = OpLabel\nOpBranch %m\n'
                '%m = OpLabel\n%v = OpLoad %uint %pl\nOpStore %po %v')
        self.fenced(module(body), 'sw', [(61, 4)])

    # a store pending where a block ends in OpBranchConditional or OpSwitch: carried over each of its edges (the other cases only ever carry one over an OpBranch)
    def test_store_before_a_branch_true_edge(self):   # the load on the true edge is fenced; the false edge's merge loads nothing
        body = ('OpStore %ps %i\n%cnd = OpULessThan %bool %i %u1\nOpSelectionMerge %m None\nOpBranchConditional %cnd %t %m\n%t = OpLabel\n%v = OpLoad %uint %pl\n'
                'OpStore %po %v\nOpBranch %m\n%m = OpLabel')
        self.fenced(module(body), 'brt', [(61, 1)])

    def test_store_before_a_branch_false_edge(self):   # the true edge's block orders it (a memory barrier), so only the false edge carries it to the merge's load
        body = ('OpStore %ps %i\n%cnd = OpULessThan %bool %i %u1\nOpSelectionMerge %m None\nOpBranchConditional %cnd %t %m\n%t = OpLabel\nOpMemoryBarrier %u2 %u264\n'
                'OpBranch %m\n%m = OpLabel\n%v = OpLoad %uint %pl\nOpStore %po %v')
        self.fenced(module(body), 'brf', [(61, 2)])

    def test_store_before_a_switch(self):   # a case's load and the default's load are fenced; a case that loads nothing passes it on to the merge, which loads nothing
        body = ('OpStore %ps %i\nOpSelectionMerge %m None\nOpSwitch %i %d 1 %c1 2 %c2\n%c1 = OpLabel\n%v = OpLoad %uint %pl\nOpStore %po %v\nOpBranch %m\n'
                '%c2 = OpLabel\nOpBranch %m\n%d = OpLabel\n%v2 = OpLoad %uint %pl\nOpStore %po %v2\nOpBranch %m\n%m = OpLabel')
        self.fenced(module(body), 'sws', [(61, 1), (61, 3)])

    def test_call_of_a_loading_callee(self):   # the caller's store, then a callee that loads: the fence before the call, none in the callee
        funcs = '%g = OpFunction %uint None %fnu\n%gl = OpLabel\n%gp = OpAccessChain %pwu %sh %u0\n%gv = OpLoad %uint %gp\nOpReturnValue %gv\nOpFunctionEnd'
        self.fenced(module('OpStore %ps %i\n%r = OpFunctionCall %uint %g\nOpStore %po %r', funcs=funcs), 'call', [(57, 0)])

    def test_call_through_a_parameter(self):   # the callee loads the shared array it is handed: a Workgroup pointer by its type
        funcs = ('%g = OpFunction %uint None %fnp\n%gp0 = OpFunctionParameter %pwa\n%gl = OpLabel\n%gp = OpAccessChain %pwu %gp0 %u0\n%gv = OpLoad %uint %gp\nOpReturnValue %gv\n'
                 'OpFunctionEnd')
        self.fenced(module('OpStore %ps %i\n%r = OpFunctionCall %uint %g %sh\nOpStore %po %r', funcs=funcs), 'param', [(57, 0)])

    def test_load_after_a_storing_callee(self):   # the callee returns with a store pending: the caller's load is fenced
        funcs = '%g = OpFunction %uint None %fnu\n%gl = OpLabel\n%gp = OpAccessChain %pwu %sh %u0\nOpStore %gp %u1\nOpReturnValue %u1\nOpFunctionEnd'
        self.fenced(module('%r = OpFunctionCall %uint %g\n%v = OpLoad %uint %pl\n%s = OpIAdd %uint %r %v\nOpStore %po %s', funcs=funcs), 'cst', [(61, 0)])

    def test_callee_fenced_inside(self):   # a callee that stores and loads itself: its fence is its own, and its caller needs none
        funcs = ('%g = OpFunction %uint None %fnu\n%gl = OpLabel\n%gp = OpAccessChain %pwu %sh %u0\nOpStore %gp %u1\n%gq = OpAccessChain %pwu %sh %u1\n%gv = OpLoad %uint %gq\n'
                 'OpMemoryBarrier %u2 %u264\nOpReturnValue %gv\nOpFunctionEnd')
        out = self.fenced(module('%r = OpFunctionCall %uint %g\n%v = OpLoad %uint %pl\n%s = OpIAdd %uint %r %v\nOpStore %po %s', funcs=funcs), 'cin', [(61, 0)])
        self.assertEqual(sum(op == 225 for op, x in ops(out)), 2)   # the callee's own barrier and the new fence

    def test_store_over_a_call_that_touches_no_shared_memory(self):   # no fence before the call (its callee reads none); the store stays pending to the load after it
        self.fenced(module('OpStore %ps %i\n%r = OpFunctionCall %uint %h\n%v = OpLoad %uint %pl\n%s = OpIAdd %uint %r %v\nOpStore %po %s', funcs=PLAIN), 'cpass', [(61, 0)])

    def test_call_with_nothing_pending(self):   # the store is ordered before the call; a callee that touches no shared memory leaves nothing pending for the load
        self.left(module('OpStore %ps %i\nOpControlBarrier %u2 %u2 %u264\n%r = OpFunctionCall %uint %h\n%v = OpLoad %uint %pl\n%s = OpIAdd %uint %r %v\nOpStore %po %s',
                         funcs=PLAIN), 'cclean')

    def test_ext_inst_on_shared_memory(self):   # Modf and Frexp write through a Workgroup pointer: each a load and a store, so each is fenced, and so is the load after them
        extra = '%float = OpTypeFloat 32\n%pwf = OpTypePointer Workgroup %float\n%shf = OpVariable %pwf Workgroup\n%f15 = OpConstant %float 1.5'
        body = ('OpStore %ps %i\n%fr = OpExtInst %float %glsl Modf %f15 %shf\n%fe = OpExtInst %float %glsl Frexp %fr %pl\n%v = OpLoad %uint %ps\n'
                '%fu = OpConvertFToU %uint %fe\n%s = OpIAdd %uint %v %fu\nOpStore %po %s')
        text = module(body, extra).replace('OpMemoryModel', '%glsl = OpExtInstImport "GLSL.std.450"\nOpMemoryModel', 1)
        self.fenced(text, 'ext', [(12, 0), (12, 0), (61, 0)])

    def test_constants_made(self):   # no 32-bit integer type, no scope or semantics constant: made before the first function
        text = '''OpCapability Shader
OpMemoryModel Logical GLSL450
OpEntryPoint GLCompute %main "main"
OpExecutionMode %main LocalSize 64 1 1
%void = OpTypeVoid
%fn = OpTypeFunction %void
%float = OpTypeFloat 32
%pwf = OpTypePointer Workgroup %float
%a = OpVariable %pwf Workgroup
%b = OpVariable %pwf Workgroup
%f1 = OpConstant %float 1
%main = OpFunction %void None %fn
%l = OpLabel
OpStore %a %f1
%v = OpLoad %float %b
OpStore %b %v
OpReturn
OpFunctionEnd
'''
        self.fenced(text, 'mk', [(61, 0)])

    def test_then_tgspill(self):   # lm_code's order: spv_tgspill after it moves the array into a storage buffer and gives the fence UniformMemory, as the module's barrier
        out = self.fenced(module('OpStore %ps %i\n%v = OpLoad %uint %pl\nOpControlBarrier %u2 %u2 %u264\nOpStore %po %v'), 'tgs', [(61, 0)])
        n = len(out) // 4; w = (ctypes.c_uint32 * n).from_buffer_copy(out); sc = (ctypes.c_uint32 * (4 * w[3]))(); cap = 4 * n + 1024; o = (ctypes.c_uint32 * cap)()
        k = self.lib.tgs(w, n, sc, o, cap); self.assertTrue(k)
        sp = bytes(o)[:4 * k]; self.valid(sp, 'tgs_spilled'); so = ops(sp); kc = {x[1]: x[2] for op, x in so if op == 43 and len(x) == 3}
        self.assertFalse(any(op == 59 and x[2] == 4 for op, x in so))   # no Workgroup variable left
        sem = [kc.get(x[1]) for op, x in so if op == 225] + [kc.get(x[2]) for op, x in so if op == 224]
        self.assertEqual(len(sem), 2); self.assertTrue(all(v is not None and v & 0x140 == 0x140 for v in sem), sem)   # WorkgroupMemory and UniformMemory

    # ---- left as they are ----
    def test_barrier_between(self): self.left(module('OpStore %ps %i\nOpControlBarrier %u2 %u2 %u264\n%v = OpLoad %uint %pl\nOpStore %po %v'), 'bar')

    def test_memory_barrier_between(self): self.left(module('OpStore %ps %i\nOpMemoryBarrier %u2 %u264\n%v = OpLoad %uint %pl\nOpStore %po %v'), 'mbar')

    def test_load_then_store(self): self.left(module('%v = OpLoad %uint %pl\nOpStore %ps %v\nOpStore %pl %i'), 'ls')   # stores at the end: none

    def test_loop_with_a_barrier(self): self.left(module(LOOP.replace('%BAR%', 'OpControlBarrier %u2 %u2 %u264')), 'loopbar')

    def test_store_after_the_loop(self):   # no back edge carries it: the header's load sees nothing pending
        self.left(module(LOOP.replace('%BAR%', '').replace('OpStore %ps %v\n', '') + '\nOpStore %ps %i'), 'loopafter')

    def test_no_workgroup_memory(self):   # storage buffer accesses only: the module is not taken
        text = module('OpStore %po %i\n%q = OpAccessChain %pbu %buf %u0 %j\n%v = OpLoad %uint %q\nOpStore %po %v').replace('%sh = OpVariable %pwa Workgroup\n', '')
        text = text.replace('%ps = OpAccessChain %pwu %sh %i\n%pl = OpAccessChain %pwu %sh %j\n', '')
        data = self.asm(text, 'nowg'); self.assertFalse(self.lib.wanted((ctypes.c_uint32 * (len(data) // 4)).from_buffer_copy(data), len(data) // 4))
        self.assertEqual(run_on(self.lib, data), (None, 0, NONE))

    def test_fragment_shader_left(self):
        text = '''OpCapability Shader
OpMemoryModel Logical GLSL450
OpEntryPoint Fragment %main "main" %o
OpExecutionMode %main OriginUpperLeft
OpDecorate %o Location 0
%void = OpTypeVoid
%fn = OpTypeFunction %void
%float = OpTypeFloat 32
%v4 = OpTypeVector %float 4
%po = OpTypePointer Output %v4
%o = OpVariable %po Output
%f1 = OpConstant %float 1
%c = OpConstantComposite %v4 %f1 %f1 %f1 %f1
%main = OpFunction %void None %fn
%l = OpLabel
OpStore %o %c
OpReturn
OpFunctionEnd
'''
        self.assertEqual(run_on(self.lib, self.asm(text, 'fs')), (None, 0, NONE))

    def test_room(self):   # out too small: ROOM with the fences needed, the retry with SPV_SHFENCE_EXTRA of them takes it
        data = self.asm(module('OpStore %ps %i\n%v = OpLoad %uint %pl\nOpStore %po %v'), 'room')
        out, nf, why = run_on(self.lib, data, cap=len(data) // 4 + 2); self.assertIsNone(out); self.assertEqual((nf, why), (1, ROOM))
        out, nf, why = run_on(self.lib, data, cap=len(data) // 4 + self.lib.extra(1)); self.assertIsNotNone(out); self.assertEqual(nf, 1)

    # ---- a game's modules ----
    @unittest.skipUnless(os.environ.get('DM_SPV_SHFENCE_MODULES'), 'DM_SPV_SHFENCE_MODULES (translated modules, separated by ;) not set')
    def test_game_modules_named(self):
        for item in os.environ['DM_SPV_SHFENCE_MODULES'].split(';'):
            p, _, n = item.rpartition('=')
            if not (p and n.isdigit()): p, n = item, ''
            want = int(n) if n else KNOWN.get(Path(p).name.split('.')[0])   # the fences it must get: =<n>, else KNOWN's, else at least one
            data = Path(p).read_bytes(); o = ops(data)
            out, nf, why = run_on(self.lib, data)
            if want == 0:   # left as it is: no shared memory, or nothing to fence
                self.assertTrue(out is None and why == NONE, f'{p}: {nf} fences (why {why}), 0 expected')   # (not the module's bytes in the message)
                print(f'\n{Path(p).name}: left as it is ({"nothing to fence" if self.lib.wanted((ctypes.c_uint32 * (len(data) // 4)).from_buffer_copy(data), len(data) // 4) else "not a compute module with a Workgroup variable"})')
                continue
            self.assertIsNotNone(out, f'{p}: why {why}'); assert out is not None
            env = ENV.get(struct.unpack_from('<I', data, 4)[0], 'vulkan1.1'); self.valid(out, Path(p).stem, (env, 'vulkan1.3'))
            f = fences(out, data); nxt = {}
            for a, b, c, d in f: nxt[a] = nxt.get(a, 0) + 1
            print(f'\n{Path(p).name}: {nf} shared-memory fences ({", ".join(f"{v} before opcode {k}" for k, v in sorted(nxt.items()))}); '
                  f'{sum(op == 224 for op, x in o)} control barriers, {sum(op == 225 for op, x in o)} memory barriers as translated, '
                  f'{sum(op == 54 for op, x in o)} functions; {len(data) // 4} -> {len(out) // 4} words')
            self.assertEqual(nf, len(f)); self.assertTrue(nf)
            if want is not None: self.assertEqual(nf, want, f'{p}: {nf} fences, {want} expected')

    @unittest.skipUnless(os.environ.get('DM_SPV_DIR'), 'DM_SPV_DIR (a game\'s packed spv folder) not set')
    def test_game_modules(self):
        d = Path(os.environ['DM_SPV_DIR']); files = sorted(str(p) for p in d.glob('*.spv') if p.name.count('.') == 1)
        jobs = int(os.environ.get('DM_SPV_SHFENCE_JOBS') or os.cpu_count() or 1)
        vt = self.tmp / 'val'; vt.mkdir(exist_ok=True)
        with multiprocessing.get_context('spawn').Pool(jobs, _winit, (str(self.lib_path), str(self.spv_val), str(vt))) as pool:
            res = pool.map(_wone, files, chunksize=16)
        taken = [r for r in res if r[2]]; done = [r for r in taken if r[3]]; bad = [f'{r[0]}: {r[5]}' for r in res if r[5]]
        whys = {}
        for r in taken:
            if not r[3]: whys[r[4]] = whys.get(r[4], 0) + 1
        fam = [r for r in taken if r[1]]; famd = [r for r in fam if r[3]]
        top = sorted(done, key=lambda r: -r[3])[:5]
        print(f'\n{len(files)} modules in {d}: {len(taken)} compute modules with a Workgroup variable, {len(done)} rewritten with {sum(r[3] for r in done)} fences '
              f'(most: {", ".join(f"{r[0]} {r[3]}" for r in top)}), left {whys} (0: nothing to fence, 1: functions, 2: room, 3: layout); '
              f'the list kernel family: {len(fam)} modules, {len(famd)} rewritten with {sum(r[3] for r in famd)} fences; invalid {len(bad)}')
        self.assertFalse(bad, '\n'.join(bad[:10]))
        self.assertTrue(taken)
        got = {r[0].split('.')[0]: r[3] for r in res if r[0].split('.')[0] in KNOWN}
        self.assertEqual(got, {k: v for k, v in KNOWN.items() if k in got})   # the hung shaders' fences, where the folder has them


if __name__ == '__main__':
    unittest.main()
