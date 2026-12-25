"""dm/android/spv_loopcount.h (each compute loop counts its trips; at each power of two and each multiple of 4096 trips an atomic max of the count into a counters'
buffer when it holds less, in guarded blocks of a function the pass adds; the loop's own branches and merges unchanged), built for the PC and run on compute shaders
assembled with the NDK's spirv-as: a simple loop, the header's
OpBranchConditional either way, a header that only branches on (the exit in the body, and in the continue block), nested loops, a loop holding OpControlBarrier, a merge
block with OpPhi, loops in a called function, SPIR-V 1.5 (the buffer in the interface) and the Vulkan memory model. spirv-val checks each result for Vulkan 1.1 and 1.3
(1.2 and 1.3 past SPIR-V 1.3); every original instruction of each function is still there in order and every branch, merge and OpPhi is the same instruction; each
header loads its count, adds 1, stores it and passes it with its site to the added function, its merge block stores 0, and the added function, run here on counts and
counter values (fn_run), writes exactly where and what it should (buf[site], max at the write points, an atomic only when the counter holds less). Also
over Kirby Air Riders' 1927ff971edb3600 (the shader DM_VK_BC named in a City Trial hang) and its play1 folder, with and after spv_loopcap. DM_SPV_LOOPCOUNT_MODULES=
<a folder of .spv> overrides that folder; DM_SPV_DIR=<a game's packed spv folder> also runs every compute module there. Skipped without the NDK."""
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

ENV = {0x10300: 'vulkan1.1', 0x10400: 'vulkan1.1spv1.4', 0x10500: 'vulkan1.2', 0x10600: 'vulkan1.3'}
SET, BINDING, MAX, EVERY = 6, 0, 256, 4096
KIRBY = Path(os.environ.get('DM_SPV_LOOPCOUNT_MODULES', 'D:/Switch 2/Kirby Air Riders/runs/play1/spv'))
HUNG = '1927ff971edb3600'
CTRL = {245, 246, 247, 249, 250, 251, 252, 253, 254, 255, 4416}   # OpPhi, the merges, the branches and every terminator


def ops(data):
    w = struct.unpack('<%dI' % (len(data) // 4), data); i = 5; out = []
    while i < len(w): n = w[i] >> 16; out.append((w[i] & 0xffff, tuple(w[i + 1:i + n]))); i += max(n, 1)
    return out


def functions(o):   # → [[instructions of one function, OpFunction to OpFunctionEnd]]
    fs, cur = [], None
    for op, x in o:
        if op == 54: cur = []
        if cur is not None: cur.append((op, x))
        if op == 56: fs.append(cur); cur = None
    return fs


def extra(a, b):   # → b's instructions past a's, a matched in b in order; None when a is not a subsequence of b
    out, j = [], 0
    for x in b:
        if j < len(a) and x == a[j]: j += 1
        else: out.append(x)
    return out if j == len(a) else None


HEAD = '''OpCapability Shader
OpMemoryModel Logical GLSL450
OpEntryPoint GLCompute %main "main" %lid
OpExecutionMode %main LocalSize 64 1 1
OpDecorate %lid BuiltIn LocalInvocationIndex
OpDecorate %rta ArrayStride 4
OpMemberDecorate %sbb 0 Offset 0
OpDecorate %sbb BufferBlock
OpDecorate %buf DescriptorSet 0
OpDecorate %buf Binding 0
%void = OpTypeVoid
%fn = OpTypeFunction %void
%bool = OpTypeBool
%uint = OpTypeInt 32 0
%pin = OpTypePointer Input %uint
%lid = OpVariable %pin Input
%rta = OpTypeRuntimeArray %uint
%sbb = OpTypeStruct %rta
%pbb = OpTypePointer Uniform %sbb
%pbu = OpTypePointer Uniform %uint
%buf = OpVariable %pbb Uniform
%u0 = OpConstant %uint 0
%u1 = OpConstant %uint 1
%u2 = OpConstant %uint 2
%u10 = OpConstant %uint 10
%u264 = OpConstant %uint 264
'''

MAIN = '''%main = OpFunction %void None %fn
%entry = OpLabel
%i = OpLoad %uint %lid
'''


def loop(tag, form='cond', body='', before='OpBranch %h{t}', phi_merge=False, after='OpReturn'):
    """A loop of 10 trips over %x{t}: form 'cond' (header: c ? body : merge), 'flip' (!c ? merge : body), 'branch' (header branches on; the body breaks or continues),
    'dowhile' (header branches on; the continue block goes back or leaves). body: more of the body block. → the instructions from the branch into it to after it"""
    t = tag
    hdr = {'cond': f'%c{t} = OpULessThan %bool %x{t} %u10\nOpLoopMerge %m{t} %k{t} None\nOpBranchConditional %c{t} %b{t} %m{t}',
           'flip': f'%c{t} = OpUGreaterThanEqual %bool %x{t} %u10\nOpLoopMerge %m{t} %k{t} None\nOpBranchConditional %c{t} %m{t} %b{t}',
           'branch': f'OpLoopMerge %m{t} %k{t} None\nOpBranch %b{t}',
           'dowhile': f'OpLoopMerge %m{t} %k{t} None\nOpBranch %b{t}'}[form]
    bend = f'%c{t} = OpULessThan %bool %x{t} %u10\nOpBranchConditional %c{t} %k{t} %m{t}' if form == 'branch' else f'OpBranch %k{t}'
    cont = (f'%x2{t} = OpIAdd %uint %x{t} %u1\n%d{t} = OpULessThan %bool %x2{t} %u10\nOpBranchConditional %d{t} %h{t} %m{t}' if form == 'dowhile'
            else f'%x2{t} = OpIAdd %uint %x{t} %u1\nOpBranch %h{t}')
    pre = before.format(t=t)
    merge_phi = f'\n%r{t} = OpPhi %uint %x{t} %{"k" if form == "dowhile" else "b" if form == "branch" else "h"}{t}\n%pr{t} = OpAccessChain %pbu %buf %u0 %u1\nOpStore %pr{t} %r{t}' if phi_merge else ''
    parent = 'entry' if before == 'OpBranch %h{t}' else None
    return pre, t, hdr, bend, cont, merge_phi, after, parent, body


def module(blocks, head=HEAD, main=MAIN, extra_fn=''):
    """blocks: loop() tuples, chained in main: each loop's preheader is the block before it"""
    b, prev = [], 'entry'
    for pre, t, hdr, bend, cont, merge_phi, after, parent, body in blocks:
        b.append(pre)
        b.append(f'%h{t} = OpLabel\n%x{t} = OpPhi %uint %u0 %{prev} %x2{t} %k{t}\n{hdr}')
        b.append(f'%b{t} = OpLabel\n%p{t} = OpAccessChain %pbu %buf %u0 %x{t}\nOpStore %p{t} %i\n{body}\n{bend}')
        b.append(f'%k{t} = OpLabel\n{cont}')
        b.append(f'%m{t} = OpLabel{merge_phi}')
        prev = f'm{t}'
    b.append('OpReturn\nOpFunctionEnd')
    return head + main + '\n'.join(b) + '\n' + extra_fn


NESTED = HEAD + MAIN + '''OpBranch %ho
%ho = OpLabel
%xo = OpPhi %uint %u0 %entry %xo2 %ko
%co = OpULessThan %bool %xo %u10
OpLoopMerge %mo %ko None
OpBranchConditional %co %bo %mo
%bo = OpLabel
OpBranch %hi
%hi = OpLabel
%xi = OpPhi %uint %u0 %bo %xi2 %ki
%ci = OpULessThan %bool %xi %u10
OpLoopMerge %mi %ki None
OpBranchConditional %ci %bi %mi
%bi = OpLabel
%pi = OpAccessChain %pbu %buf %u0 %xi
OpStore %pi %xo
OpBranch %ki
%ki = OpLabel
%xi2 = OpIAdd %uint %xi %u1
OpBranch %hi
%mi = OpLabel
OpBranch %ko
%ko = OpLabel
%xo2 = OpIAdd %uint %xo %u1
OpBranch %ho
%mo = OpLabel
OpReturn
OpFunctionEnd
'''

# loops in a function main calls twice (its count variables are its own, made 0 at each call); main has one of its own
CALLED = HEAD.replace('%uint = OpTypeInt 32 0', '%uint = OpTypeInt 32 0\n%fnu = OpTypeFunction %void %uint') + '''%walk = OpFunction %void None %fnu
%arg = OpFunctionParameter %uint
%we = OpLabel
OpBranch %hw
%hw = OpLabel
%xw = OpPhi %uint %u0 %we %xw2 %kw
%cw = OpULessThan %bool %xw %arg
OpLoopMerge %mw %kw None
OpBranchConditional %cw %bw %mw
%bw = OpLabel
%pw = OpAccessChain %pbu %buf %u0 %xw
OpStore %pw %arg
OpBranch %kw
%kw = OpLabel
%xw2 = OpIAdd %uint %xw %u1
OpBranch %hw
%mw = OpLabel
OpReturn
OpFunctionEnd
''' + MAIN + '''%r1 = OpFunctionCall %void %walk %u10
%r2 = OpFunctionCall %void %walk %i
OpBranch %ha
%ha = OpLabel
%xa = OpPhi %uint %u0 %entry %xa2 %ka
%ca = OpULessThan %bool %xa %u10
OpLoopMerge %ma %ka None
OpBranchConditional %ca %ba %ma
%ba = OpLabel
OpBranch %ka
%ka = OpLabel
%xa2 = OpIAdd %uint %xa %u1
OpBranch %ha
%ma = OpLabel
OpReturn
OpFunctionEnd
'''

# SPIR-V 1.5: a StorageBuffer variable, every global in the entry point's interface
HEAD15 = HEAD.replace('OpEntryPoint GLCompute %main "main" %lid', 'OpEntryPoint GLCompute %main "main" %lid %buf').replace('OpDecorate %sbb BufferBlock', 'OpDecorate %sbb Block') \
             .replace('Uniform %sbb', 'StorageBuffer %sbb').replace('Uniform %uint', 'StorageBuffer %uint').replace('%pbb Uniform', '%pbb StorageBuffer')
HEADVK = HEAD15.replace('OpCapability Shader', 'OpCapability Shader\nOpCapability VulkanMemoryModel').replace('Logical GLSL450', 'Logical Vulkan')

FRAG = '''OpCapability Shader
OpMemoryModel Logical GLSL450
OpEntryPoint Fragment %main "main"
OpExecutionMode %main OriginUpperLeft
%void = OpTypeVoid
%fn = OpTypeFunction %void
%bool = OpTypeBool
%uint = OpTypeInt 32 0
%u0 = OpConstant %uint 0
%u1 = OpConstant %uint 1
%u10 = OpConstant %uint 10
%main = OpFunction %void None %fn
%entry = OpLabel
OpBranch %h
%h = OpLabel
%x = OpPhi %uint %u0 %entry %x2 %k
%c = OpULessThan %bool %x %u10
OpLoopMerge %m %k None
OpBranchConditional %c %k %m
%k = OpLabel
%x2 = OpIAdd %uint %x %u1
OpBranch %h
%m = OpLabel
OpReturn
OpFunctionEnd
'''


@unittest.skipIf(NDK is None, 'no Android NDK')
class SpvLoopCount(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        assert NDK is not None
        cls.tmp = Path(tempfile.mkdtemp())
        tools = NDK / 'shader-tools' / HOST; cls.spv_as, cls.spv_val, cls.spv_dis = tools / f'spirv-as{EXE}', tools / f'spirv-val{EXE}', tools / f'spirv-dis{EXE}'
        cls.bin = NDK / 'toolchains/llvm/prebuilt' / HOST / 'bin'
        src = cls.tmp / 't.c'
        export = '__declspec(dllexport)' if os.name == 'nt' else '__attribute__((visibility("default")))'
        src.write_text(f'#include "spv_loopcount.h"\n#include "spv_loopcap.h"\n#include "spv_u16.h"\n'
                       f'{export} size_t run(const uint32_t *w, size_t n, uint32_t set, uint32_t b, uint32_t *s, uint32_t *o, size_t cap, spv_lcnt_site *site, int *nl, int *left) '
                       f'{{ return spv_loopcount(w, n, set, b, s, o, cap, site, nl, left); }}\n'
                       f'{export} int wanted(const uint32_t *w, size_t n) {{ return spv_loopcount_wanted(w, n); }}\n'
                       f'{export} size_t cap(const uint32_t *w, size_t n, uint32_t *s, uint32_t *o, size_t c, uint32_t lim, int *nl) {{ return spv_loopcap(w, n, s, o, c, lim, nl); }}\n'
                       f'{export} size_t u16(const uint32_t *w, size_t n, uint32_t *s, uint32_t *o, size_t c, int *ns, int *why) '
                       f'{{ return spv_u16_wanted(w, n) ? spv_u16(w, n, s, o, c, ns, why) : 0; }}\n')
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
        cls.lib.run.restype = ctypes.c_size_t; cls.lib.cap.restype = ctypes.c_size_t
        cls.lib.run.argtypes = [ctypes.c_void_p, ctypes.c_size_t, ctypes.c_uint32, ctypes.c_uint32, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_size_t, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_void_p]
        cls.lib.wanted.argtypes = [ctypes.c_void_p, ctypes.c_size_t]
        cls.lib.cap.argtypes = [ctypes.c_void_p, ctypes.c_size_t, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_size_t, ctypes.c_uint32, ctypes.c_void_p]
        cls.lib.u16.restype = ctypes.c_size_t
        cls.lib.u16.argtypes = [ctypes.c_void_p, ctypes.c_size_t, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_size_t, ctypes.c_void_p, ctypes.c_void_p]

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

    def run_on(self, data, cap=None):
        n = len(data) // 4; w = (ctypes.c_uint32 * n).from_buffer_copy(data); cap = cap or n + 256 + 32 * MAX; o = (ctypes.c_uint32 * cap)()
        s = (ctypes.c_uint32 * (2 * w[3]))(); site = (ctypes.c_uint32 * (2 * MAX))(); nl, left = ctypes.c_int(-1), ctypes.c_int(-1)
        k = self.lib.run(w, n, SET, BINDING, s, o, cap, site, ctypes.byref(nl), ctypes.byref(left))
        return (bytes(o)[:4 * k] if k else None), nl.value, left.value, [(site[2 * q], site[2 * q + 1]) for q in range(max(nl.value, 0))]

    def loopcap(self, data, lim=4096):
        n = len(data) // 4; w = (ctypes.c_uint32 * n).from_buffer_copy(data); cap = n + 32 + 24 * 256; o = (ctypes.c_uint32 * cap)(); s = (ctypes.c_uint32 * (2 * w[3]))(); nl = ctypes.c_int()
        k = self.lib.cap(w, n, s, o, cap, lim, ctypes.byref(nl)); return bytes(o)[:4 * k] if k else None

    def check(self, data, name, nloops, envs=None):
        """the rewrite: valid; the loops counted and named; every original instruction of each function kept in order, its branches, merges and OpPhi the same; the counting
        function as designed. → the output's instructions"""
        out, nl, left, sites = self.run_on(data); self.assertIsNotNone(out, name); assert out is not None
        self.assertEqual((nl, left), (nloops, 0), name)
        self.assertEqual(self.val(out, name, envs or self.envs(data)), [])
        self.structure(data, out, sites, name)
        return ops(out)

    def structure(self, data, out, sites, name):
        i_ops, o_ops = ops(data), ops(out); fi, fo = functions(i_ops), functions(o_ops)
        self.assertEqual(len(fo), len(fi) + 1, name)
        for a, b in zip(fi, fo):
            added = extra(a, b); self.assertIsNotNone(added, f'{name}: an original instruction of function %{a[0][1][1]} went or moved'); assert added is not None
            self.assertEqual([x for x in a if x[0] in CTRL], [x for x in b if x[0] in CTRL], f'{name}: a branch, merge or OpPhi changed')
            # what the pass put in: Function variables, the counts, the calls and the resets only
            self.assertTrue(all(op in (59, 61, 128, 62, 57) for op, x in added), f'{name}: {sorted({op for op, x in added})}')
        f = fo[-1]; fops = [op for op, x in f]   # the counting function: one guarded atomic load and max, no barrier, no loop
        self.assertEqual((fops.count(239), fops.count(227), fops.count(224), fops.count(225), fops.count(246)), (1, 1, 0, 0, 0), name)
        fid = f[0][1][1]
        # each site: its header calls the function before its OpLoopMerge; its merge block sets the count back to 0; the site names that header and its function
        hdr = {}; cur = None; fn = None
        for op, x in i_ops:
            if op == 54: fn = x[1]
            if op == 248: cur = x[0]
            if op == 246: hdr.setdefault('list', []).append((fn, cur, x[0]))
        self.assertEqual([(a, b) for a, b, m in hdr['list']][:len(sites)], sites, name)
        dec = {(x[0], x[1]): x[2] for op, x in o_ops if op == 71 and len(x) == 3}
        bufs = [x[1] for op, x in o_ops if op == 59 and len(x) == 3 and dec.get((x[1], 34)) == SET and dec.get((x[1], 33)) == BINDING]
        self.assertEqual(len(bufs), 1, name)
        blocks = {}; cur = None; fvars = {}   # fvars: the Function variables of each function's first block, id → initializer
        for b in fo[:-1]:
            first = None
            for op, x in b:
                if op == 248: cur = x[0]; blocks[cur] = []; first = cur if first is None else first
                elif cur is not None: blocks[cur].append((op, x))
                if op == 59 and cur is not None and cur == first and len(x) == 4 and x[2] == 7: fvars[x[1]] = x[3]
        cnst = {x[1]: x[2] for op, x in o_ops if op == 43 and len(x) == 3}
        for q, (fnid, h, m) in enumerate(hdr['list'][:len(sites)]):
            bl = blocks[h]; at = [op for op, x in bl].index(246)
            # right before the OpLoopMerge: %a = OpLoad %v; %b = OpIAdd %a 1; OpStore %v %b; OpFunctionCall fnc(%b, site)
            self.assertGreaterEqual(at, 4, f'{name}: header %{h}')
            (o1, ld), (o2, ad), (o3, st), (o4, cl) = bl[at - 4:at]
            self.assertEqual((o1, o2, o3, o4), (61, 128, 62, 57), f'{name}: header %{h} does not load, add, store and call before its OpLoopMerge')
            var = ld[2]
            self.assertTrue(var in fvars and cnst.get(fvars[var]) == 0, f'{name}: header %{h}: %{var} is no Function variable of its function set to 0')
            self.assertEqual(ad[2], ld[1], f'{name}: header %{h}: the add is not of the loaded count')
            self.assertEqual(cnst.get(ad[3]), 1, f'{name}: header %{h}: the count does not go up by 1')
            self.assertEqual(st, (var, ad[1]), f'{name}: header %{h}: the count stored back is not the added one')
            self.assertEqual((len(cl), cl[2], cl[3]), (5, fid, ad[1]), f'{name}: header %{h}: the call is not of the counting function with the new count')
            self.assertEqual(cnst.get(cl[4]), q, f'{name}: header %{h}: not site {q}')
            self.assertEqual(sum(op == 57 and x[2] == fid for op, x in bl), 1, f'{name}: header %{h}')
            self.assertTrue(any(op == 62 and x[0] == var and cnst.get(x[1]) == 0 for op, x in blocks[m]), f'{name}: merge %{m} does not set the count back to 0')
        self.fn_check(f, cnst, bufs[0], name)

    # counts the added function is run on: the first trips, powers of two and multiples of 4096 with their neighbours, and the largest
    POINTS = (1, 2, 3, 4, 5, 6, 7, 8, 9, 63, 64, 65, 100, 4095, 4096, 4097, 6000, 8191, 8192, 8193, 12288, 12289, 65535, 65536, 65537, 1 << 31, 0xffffffff)

    @staticmethod
    def wants(c): return c != 0 and ((c & (c - 1)) == 0 or c % EVERY == 0)   # a write point: a power of two or a multiple of 4096

    def fn_check(self, f, cnst, buf, name):
        """the counting function as designed, by what it does: on each count and counter value, an atomic max of the count into buf[site] exactly at the write points
        and only when the counter holds less; nothing else written, whichever the site"""
        for site in (0, 1, 37):
            for c in self.POINTS:
                for held in (0, c - 1, c, c + 1):
                    held &= 0xffffffff; mem = {site: held}
                    n = self.fn_run(f, cnst, buf, c, site, mem, name)
                    want = self.wants(c) and held < c
                    self.assertEqual((n, mem), (1 if want else 0, {site: c if want else held}), f'{name}: count {c}, site {site}, the counter {held}')

    def fn_run(self, f, cnst, buf, count, site, mem, name):
        """f (OpFunction to OpFunctionEnd) run on (count, site) over mem (word → value of buf's runtime array) → the atomic writes it made"""
        U = 0xffffffff
        par = [x[1] for op, x in f if op == 55]; self.assertEqual(len(par), 2, name)
        val = {par[0]: count, par[1]: site}; blocks = {}; order = []; cur = None
        for op, x in f:
            if op == 248: cur = x[0]; blocks[cur] = []; order.append(cur)
            elif cur is not None: blocks[cur].append((op, x))

        def v(i):
            self.assertTrue(i in val or i in cnst, f'{name}: %{i} is neither a value of the function nor a constant')
            return val[i] if i in val else cnst[i]

        def word(p, x):   # an atomic's pointer: buf.0[site], at Device scope (QueueFamily under the Vulkan memory model), Relaxed
            self.assertEqual(val.get(p), (buf, (0, site)), f'{name}: an atomic not on buf.0[site]')
            self.assertIn(v(x[0]), (1, 5), f"{name}: an atomic's scope"); self.assertEqual(v(x[1]), 0, f"{name}: an atomic's semantics")
            return site
        binop = {128: lambda a, b: (a + b) & U, 130: lambda a, b: (a - b) & U, 199: lambda a, b: a & b, 197: lambda a, b: a | b, 198: lambda a, b: a ^ b,
                 170: lambda a, b: a == b, 171: lambda a, b: a != b, 172: lambda a, b: a > b, 174: lambda a, b: a >= b, 176: lambda a, b: a < b, 178: lambda a, b: a <= b,
                 164: lambda a, b: a == b, 165: lambda a, b: a != b, 166: lambda a, b: a or b, 167: lambda a, b: a and b}
        b = order[0]; writes = 0
        for _ in range(64):
            for op, x in blocks[b]:
                if op in binop: val[x[1]] = binop[op](v(x[2]), v(x[3]))
                elif op == 168: val[x[1]] = not v(x[2])
                elif op == 169: val[x[1]] = v(x[3]) if v(x[2]) else v(x[4])
                elif op == 65: val[x[1]] = (x[2], tuple(v(i) for i in x[3:]))
                elif op == 227: val[x[1]] = mem.get(word(x[2], x[3:5]), 0)
                elif op == 239: w = word(x[2], x[3:5]); val[x[1]] = mem.get(w, 0); mem[w] = max(mem.get(w, 0), v(x[5])); writes += 1
                elif op == 247: pass
                elif op == 249: b = x[0]; break
                elif op == 250: b = x[1] if v(x[0]) else x[2]; break
                elif op == 253: return writes
                else: self.fail(f'{name}: the counting function holds op {op}, which fn_run does not know')
            else: self.fail(f'{name}: block %{b} has no terminator')
        self.fail(f'{name}: the counting function did not return')

    def test_simple(self): self.check(self.asm(module([loop('a')]), 'simple'), 'simple', 1)

    def test_header_either_way(self):
        self.check(self.asm(module([loop('a', 'flip')]), 'flip'), 'flip', 1)
        self.check(self.asm(module([loop('a', 'branch')]), 'branch'), 'branch', 1)
        self.check(self.asm(module([loop('a', 'dowhile')]), 'dowhile'), 'dowhile', 1)

    def test_two_in_a_row(self): self.check(self.asm(module([loop('a'), loop('b', 'flip')]), 'two'), 'two', 2)

    def test_nested(self): self.check(self.asm(NESTED, 'nested'), 'nested', 2)

    def test_barrier_in_loop(self):   # a loop that holds OpControlBarrier (its exit uniform): the barrier and the loop's exit stay as they are, the counting function has none
        o = self.check(self.asm(module([loop('a', body='OpControlBarrier %u2 %u2 %u264')]), 'barrier'), 'barrier', 1)
        self.assertEqual(sum(op == 224 for op, x in o), 1)

    def test_merge_phi(self):
        for form in ('cond', 'flip', 'branch', 'dowhile'): self.check(self.asm(module([loop('a', form, phi_merge=True)]), f'phi_{form}'), f'phi_{form}', 1)

    def test_called_function(self):
        out, nl, left, sites = self.run_on(self.asm(CALLED, 'called')); self.assertEqual(nl, 2)
        self.check(self.asm(CALLED, 'called'), 'called', 2)
        self.assertNotEqual(sites[0][0], sites[1][0])   # two functions

    def test_spirv15(self):   # StorageBuffer and Block, the buffer in the interface
        data = self.asm(module([loop('a')], head=HEAD15), 'v15', 'vulkan1.2'); o = self.check(data, 'v15', 1)
        ep = [x for op, x in o if op == 15][0]; self.assertEqual(len(ep), len([x for op, x in ops(data) if op == 15][0]) + 1)

    def test_vulkan_memory_model(self):   # QueueFamily scope (Device needs vulkanMemoryModelDeviceScope)
        o = self.check(self.asm(module([loop('a')], head=HEADVK), 'vkmm', 'vulkan1.2'), 'vkmm', 1)
        cnst = {x[1]: x[2] for op, x in o if op == 43 and len(x) == 3}; at = [x for op, x in o if op == 239][0]
        self.assertEqual(cnst[at[3]], 5)

    def test_left_alone(self):
        self.assertIsNone(self.run_on(self.asm(FRAG, 'frag'))[0])   # not compute
        self.assertIsNone(self.run_on(self.asm(module([]), 'noloop'))[0])   # no loop
        data = self.asm(module([loop('a')]), 'room'); self.assertIsNone(self.run_on(data, cap=len(data) // 4 + 8)[0])   # no room

    def test_after_loopcap(self):   # both switches pick a module: loopcap first (its capped exits), then the counts. The translator's headers end in OpBranch (every one of
        # play1's), which spv_loopcap makes an OpBranchConditional on the cap; one ending in OpBranchConditional (either way) gets its new condition before the OpLoopMerge
        # (test_spv_loopcap.py), and a merge block with OpPhi keeps its loop uncapped: all four counted
        data = self.asm(module([loop('a', 'branch'), loop('b', 'dowhile', phi_merge=True), loop('c', 'cond'), loop('d', 'flip')]), 'cap4')
        capped = self.loopcap(data); self.assertIsNotNone(capped); assert capped is not None
        self.assertEqual(self.val(capped, 'cap4_cap', ('vulkan1.1', 'vulkan1.3')), [])
        self.check(capped, 'cap4_count', 4)

    def kirby(self):
        if not KIRBY.is_dir(): self.skipTest(f'{KIRBY} not here')
        return KIRBY

    def test_hung_shader(self):   # 1927ff971edb3600: 3 loops, 4 barriers
        p = self.kirby() / f'{HUNG}.spv'
        if not p.is_file(): self.skipTest(f'{p} not here')
        data = p.read_bytes(); o = self.check(data, HUNG, 3)
        self.assertEqual(sum(op == 224 for op, x in o), sum(op == 224 for op, x in ops(data)))
        capped = self.loopcap(data); self.assertIsNotNone(capped); assert capped is not None
        self.check(capped, HUNG + '_cap', 3)
        u, ns = self.u16(capped)   # lm_code's order: the caps, the 16-bit stores (when the module has them), then the counts
        if u is not None: self.assertEqual(self.val(u, HUNG + '_u16', self.envs(data)), []); self.check(u, HUNG + '_cap_u16', 3)

    def u16(self, data):   # spv_u16 as lm_code runs it before the counts → (the module or None, stores rewritten)
        n = len(data) // 4; w = (ctypes.c_uint32 * n).from_buffer_copy(data); cap = n + 64 + 8 * 24 + 64 * 24; o = (ctypes.c_uint32 * cap)(); s = (ctypes.c_uint32 * (3 * w[3]))()
        ns, why = ctypes.c_int(), ctypes.c_int(); k = self.lib.u16(w, n, s, o, cap, ctypes.byref(ns), ctypes.byref(why))
        return (bytes(o)[:4 * k] if k else None), ns.value

    def one(self, p):   # → (name, loops or None, failures)
        data = p.read_bytes()
        if len(data) < 20 or not self.lib.wanted((ctypes.c_uint32 * (len(data) // 4)).from_buffer_copy(data), len(data) // 4): return p.name, None, []
        out, nl, left, sites = self.run_on(data)
        if out is None: return p.name, 0, [f'{p.name}: not rewritten']
        bad = self.val(out, p.stem, self.envs(data))
        try: self.structure(data, out, sites, p.stem)
        except AssertionError as e: bad.append(f'{p.name}: {e}')
        if left: bad.append(f'{p.name}: {left} loops left')
        return p.name, nl, bad

    def folder(self, d):
        with ThreadPoolExecutor(max_workers=os.cpu_count() or 4) as ex: res = list(ex.map(self.one, sorted(d.glob('*.spv'))))
        done = [r for r in res if r[1] is not None]; bad = [b for r in res for b in r[2]]
        hist = {}
        for r in done: hist[r[1]] = hist.get(r[1], 0) + 1
        print(f'\n{len(res)} modules in {d}: {len(done)} compute with loops rewritten (loops: modules {dict(sorted(hist.items()))}), invalid or changed {len(bad)}')
        self.assertFalse(bad, '\n'.join(bad[:10]))
        return done

    def test_play1_folder(self): self.assertTrue(self.folder(self.kirby()))

    @unittest.skipUnless(os.environ.get('DM_SPV_DIR'), 'DM_SPV_DIR (a game\'s packed spv folder) not set')
    def test_game_modules(self): self.folder(Path(os.environ['DM_SPV_DIR']))


if __name__ == '__main__':
    unittest.main()
