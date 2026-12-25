"""dm/android/spv_relax.h (a listed fragment shader's float arithmetic decorated RelaxedPrecision, DM_SPV_RELAX_FS, with whatever reaches a sample's coordinate, a
derivative, FragDepth, memory or an integer path kept 32-bit), built for the PC and run on modules assembled with the NDK's spirv-as; spirv-val checks each
result. Skipped without the NDK. With DM_SPV_DIR=<a game's packed spv folder>, also run over every fragment shader there (each result must pass spirv-val)."""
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

# A fragment shader: a texture coordinate made by arithmetic and passed through a Function variable (kept), colour arithmetic (relaxed), a derivative's input
# (kept), a depth written (kept), a bit cast (kept), a helper function whose result is a coordinate (kept through the call), and one result the module already
# decorates RelaxedPrecision (not decorated again)
FS = '''OpCapability Shader
%glsl = OpExtInstImport "GLSL.std.450"
OpMemoryModel Logical GLSL450
OpEntryPoint Fragment %main "main" %col %in %dep
OpExecutionMode %main OriginUpperLeft
OpExecutionMode %main DepthReplacing
OpDecorate %col Location 0
OpDecorate %in Location 0
OpDecorate %dep BuiltIn FragDepth
OpDecorate %tex DescriptorSet 0
OpDecorate %tex Binding 0
OpDecorate %had RelaxedPrecision
%void = OpTypeVoid
%fn = OpTypeFunction %void
%float = OpTypeFloat 32
%uint = OpTypeInt 32 0
%v2 = OpTypeVector %float 2
%v4 = OpTypeVector %float 4
%fnv2 = OpTypeFunction %v2 %v2
%ov4 = OpTypePointer Output %v4
%iv4 = OpTypePointer Input %v4
%of = OpTypePointer Output %float
%fv2 = OpTypePointer Function %v2
%ff = OpTypePointer Function %float
%img = OpTypeImage %float 2D 0 0 0 1 Unknown
%simg = OpTypeSampledImage %img
%psimg = OpTypePointer UniformConstant %simg
%col = OpVariable %ov4 Output
%in = OpVariable %iv4 Input
%dep = OpVariable %of Output
%tex = OpVariable %psimg UniformConstant
%half = OpConstant %float 0.5
%two = OpConstant %float 2
%main = OpFunction %void None %fn
%l = OpLabel
%tmp = OpVariable %fv2 Function
%tmpf = OpVariable %ff Function
%v = OpLoad %v4 %in
%xy = OpVectorShuffle %v2 %v %v 0 1
%uvs = OpVectorTimesScalar %v2 %xy %half
%uvb = OpFAdd %v2 %uvs %uvs
OpStore %tmp %uvb
%uv = OpLoad %v2 %tmp
%uvf = OpFunctionCall %v2 %helper %uv
%si = OpLoad %simg %tex
%t = OpImageSampleImplicitLod %v4 %si %uvf
%c1 = OpVectorTimesScalar %v4 %t %two
%c2 = OpFMul %v4 %c1 %v
%had = OpFAdd %v4 %c2 %c2
%c3 = OpExtInst %v4 %glsl FClamp %had %c1 %c2
%z = OpCompositeExtract %float %v 2
%dz = OpFMul %float %z %half
%ddx = OpDPdx %float %dz
%dzz = OpFAdd %float %dz %ddx
OpStore %dep %dzz
%w = OpCompositeExtract %float %v 3
%wm = OpFMul %float %w %two
%wa = OpFAdd %float %wm %wm
OpStore %tmpf %wa
%wl = OpLoad %float %tmpf
%bits = OpBitcast %uint %wl
OpStore %col %c3
OpReturn
OpFunctionEnd
%helper = OpFunction %v2 None %fnv2
%p = OpFunctionParameter %v2
%hl = OpLabel
%hs = OpFSub %v2 %p %p
%hr = OpFAdd %v2 %hs %p
OpReturnValue %hr
OpFunctionEnd
'''
VS = FS.replace('OpEntryPoint Fragment %main "main" %col %in %dep\nOpExecutionMode %main OriginUpperLeft\nOpExecutionMode %main DepthReplacing',
                'OpEntryPoint Vertex %main "main" %col %in %dep')


# DM_SPV_RELAX_FS_REGS (spv_relax_x regs): the translator's shape, every value through a Function variable (a Maxwell register). %cin (Location 2) feeds relaxed
# arithmetic only, through a register (16-bit); %uvin (Location 1) is a sample coordinate and %pin (Location 3) goes straight to an output (both 32-bit); %fin is
# flat (never). %sel picks between two 16-bit values (decorated), %sel2 between a 16-bit value and 0.1, not exact in fp16 (not); %cmp compares two 16-bit values
# (decorated); %col0 is stored a select of 16-bit values only (decorated), %col1 the passthrough (not), FragDepth never. %rk is stored once 16-bit and once from
# the coordinate (32-bit), and %col2 from it (not)
RS = '''OpCapability Shader
%glsl = OpExtInstImport "GLSL.std.450"
OpMemoryModel Logical GLSL450
OpEntryPoint Fragment %main "main" %col0 %col1 %col2 %uvin %cin %pin %fin %dep
OpExecutionMode %main OriginUpperLeft
OpExecutionMode %main DepthReplacing
OpDecorate %col0 Location 0
OpDecorate %col1 Location 1
OpDecorate %col2 Location 2
OpDecorate %uvin Location 1
OpDecorate %cin Location 2
OpDecorate %pin Location 3
OpDecorate %fin Location 4
OpDecorate %fin Flat
OpDecorate %dep BuiltIn FragDepth
OpDecorate %tex DescriptorSet 0
OpDecorate %tex Binding 0
%void = OpTypeVoid
%fn = OpTypeFunction %void
%float = OpTypeFloat 32
%bool = OpTypeBool
%v2 = OpTypeVector %float 2
%v4 = OpTypeVector %float 4
%ov4 = OpTypePointer Output %v4
%of = OpTypePointer Output %float
%iv2 = OpTypePointer Input %v2
%if = OpTypePointer Input %float
%ff = OpTypePointer Function %float
%img = OpTypeImage %float 2D 0 0 0 1 Unknown
%simg = OpTypeSampledImage %img
%psimg = OpTypePointer UniformConstant %simg
%col0 = OpVariable %ov4 Output
%col1 = OpVariable %of Output
%col2 = OpVariable %of Output
%dep = OpVariable %of Output
%uvin = OpVariable %iv2 Input
%cin = OpVariable %if Input
%pin = OpVariable %if Input
%fin = OpVariable %if Input
%tex = OpVariable %psimg UniformConstant
%half = OpConstant %float 0.5
%two = OpConstant %float 2
%tenth = OpConstant %float 0.1
%main = OpFunction %void None %fn
%l = OpLabel
%r0 = OpVariable %ff Function
%r1 = OpVariable %ff Function
%r2 = OpVariable %ff Function
%rk = OpVariable %ff Function
%uv = OpLoad %v2 %uvin
%si = OpLoad %simg %tex
%t = OpImageSampleImplicitLod %v4 %si %uv
%tx = OpCompositeExtract %float %t 0
%cl = OpLoad %float %cin
OpStore %r0 %cl
%c0 = OpLoad %float %r0
%m1 = OpFMul %float %c0 %two
OpStore %r1 %m1
%m1a = OpLoad %float %r1
%m2 = OpFMul %float %tx %half
OpStore %r2 %m2
%m2a = OpLoad %float %r2
%cmp = OpFOrdLessThan %bool %m1a %m2a
%sel = OpSelect %float %cmp %m1a %m2a
%sel2 = OpSelect %float %cmp %m1a %tenth
%fl = OpLoad %float %fin
%fm = OpFMul %float %fl %sel2
%col = OpCompositeConstruct %v4 %sel %sel %sel %sel
OpStore %col0 %col
%pl = OpLoad %float %pin
OpStore %col1 %pl
OpStore %rk %m1
%ux = OpCompositeExtract %float %uv 0
OpStore %rk %ux
%rkl = OpLoad %float %rk
OpStore %col2 %rkl
%dz = OpFMul %float %fl %half
OpStore %dep %dz
OpReturn
OpFunctionEnd
'''


class Regs(ctypes.Structure):
    _fields_ = [(f, ctypes.c_int) for f in ('regs16', 'regs32', 'sel', 'cmp', 'in_', 'in_all', 'out', 'out_all')]


def words(data): return struct.unpack('<%dI' % (len(data) // 4), data)


def names(text):   # {result name: its id} in the order spirv-as numbers them (first mention)
    import re
    out = {}
    for m in re.finditer(r'%(\w+)', text):
        if m.group(1) not in out: out[m.group(1)] = len(out) + 1
    return out


def ops(data):   # [(opcode, operands)]
    w = words(data); i = 5; out = []
    while i < len(w):
        n = w[i] >> 16; out.append((w[i] & 0xffff, w[i + 1:i + n])); i += max(n, 1)
    return out


@unittest.skipIf(NDK is None, 'no Android NDK')
class SpvRelax(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        assert NDK is not None
        cls.tmp = Path(tempfile.mkdtemp())
        tools = NDK / 'shader-tools' / HOST; cls.spv_as, cls.spv_val = tools / f'spirv-as{EXE}', tools / f'spirv-val{EXE}'
        cls.bin = NDK / 'toolchains/llvm/prebuilt' / HOST / 'bin'
        src = cls.tmp / 'r.c'
        export = '__declspec(dllexport)' if os.name == 'nt' else '__attribute__((visibility("default")))'
        src.write_text('#include "spv_relax.h"\n'
                       f'{export} size_t run(const uint32_t *w, size_t n, uint32_t *s, uint32_t *o, size_t cap, int loose, int *r, int *k) {{ return spv_relax(w, n, s, o, cap, loose, r, k); }}\n'
                       f'{export} int wanted(const uint32_t *w, size_t n) {{ return spv_relax_wanted(w, n); }}\n'
                       f'{export} size_t run_x(const uint32_t *w, size_t n, uint32_t *s, uint32_t *o, size_t cap, int loose, int regs, int *r, int *k, struct spv_relax_regs *g) '
                       f'{{ return spv_relax_x(w, n, s, o, cap, loose, regs, r, k, g); }}\n')
        env = dict(os.environ, MSYS_NO_PATHCONV='1')
        if os.name == 'nt':   # no C library: a DLL linked by lld alone
            subprocess.run([cls.bin / 'clang.exe', '--target=x86_64-pc-windows-msvc', '-ffreestanding', '-nostdlib', '-O1', '-Wall', '-Werror', '-I', REPO / 'dm/android', '-c', src,
                            '-o', cls.tmp / 'r.obj'], check=True)
            subprocess.run([cls.bin / 'ld.lld.exe', '-flavor', 'link', '-dll', '-noentry', f'-out:{cls.tmp / "r.dll"}', str(cls.tmp / 'r.obj')], check=True, env=env)
            cls.lib = ctypes.CDLL(str(cls.tmp / 'r.dll'))
        else:
            cc = ['xcrun', 'clang'] if sys.platform == 'darwin' else [shutil.which('clang') or cls.bin / 'clang']
            subprocess.run([*cc, '-shared', '-fPIC', '-O1', '-Wall', '-Wextra', '-Werror', '-I', REPO / 'dm/android', src, '-o', cls.tmp / 'r.so'], check=True)
            cls.lib = ctypes.CDLL(str(cls.tmp / 'r.so'))
        cls.lib.run.restype = ctypes.c_size_t; cls.lib.run_x.restype = ctypes.c_size_t

    @classmethod
    def tearDownClass(cls): shutil.rmtree(cls.tmp, ignore_errors=True)

    def asm(self, text, name):
        (self.tmp / f'{name}.spvasm').write_text(text)
        subprocess.run([self.spv_as, '--target-env', 'vulkan1.1', self.tmp / f'{name}.spvasm', '-o', self.tmp / f'{name}.spv'], check=True)
        return (self.tmp / f'{name}.spv').read_bytes()

    def valid(self, data, name):
        (self.tmp / f'{name}.out.spv').write_bytes(data)
        r = subprocess.run([self.spv_val, '--target-env', 'vulkan1.1', self.tmp / f'{name}.out.spv'], capture_output=True, text=True)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)

    def run_on(self, data, loose=0):   # -> (the rewritten module or None, relaxed, kept)
        n = len(data) // 4; b = words(data)[3]
        w = (ctypes.c_uint32 * n).from_buffer_copy(data); s = (ctypes.c_uint32 * (3 * b + n + 1))(); cap = n + 3 * b; o = (ctypes.c_uint32 * cap)()
        r, k = ctypes.c_int(), ctypes.c_int()
        q = self.lib.run(w, n, s, o, cap, loose, ctypes.byref(r), ctypes.byref(k))
        return (bytes(o)[:4 * q] if q else None), r.value, k.value

    def run_regs(self, data, regs, loose=0):   # -> (the rewritten module or None, relaxed, kept, {regs' counts})
        n = len(data) // 4; b = words(data)[3]
        w = (ctypes.c_uint32 * n).from_buffer_copy(data); s = (ctypes.c_uint32 * (3 * b + n + 1))(); cap = n + 3 * b; o = (ctypes.c_uint32 * cap)()
        r, k, g = ctypes.c_int(), ctypes.c_int(), Regs()
        q = self.lib.run_x(w, n, s, o, cap, loose, regs, ctypes.byref(r), ctypes.byref(k), ctypes.byref(g))
        return (bytes(o)[:4 * q] if q else None), r.value, k.value, {f: getattr(g, f) for f, _ in Regs._fields_}

    def wanted(self, data): n = len(data) // 4; return self.lib.wanted((ctypes.c_uint32 * n).from_buffer_copy(data), n)

    def relaxed_ops(self, out):   # the results decorated RelaxedPrecision
        return [x[0] for op, x in ops(out) if op == 71 and len(x) == 2 and x[1] == 0]

    def test_colour_arithmetic_relaxed_coordinates_depth_derivatives_and_bitcasts_kept(self):
        data = self.asm(FS, 'fs'); self.assertTrue(self.wanted(data))
        out, relaxed, kept = self.run_on(data); self.assertIsNotNone(out); assert out is not None
        self.valid(out, 'fs')
        o = ops(out); before = ops(data)
        res = {x[1]: (op, x) for op, x in o if op in (127, 129, 131, 133, 142, 12) and len(x) >= 2}
        rp = [r for r in self.relaxed_ops(out) if r not in self.relaxed_ops(data)]   # the pass's own, not the module's
        got = sorted(res[r][0] for r in rp if r in res)
        # relaxed: %c1 (VectorTimesScalar), %c2 (FMul), %c3 (FClamp, OpExtInst); %had already decorated; %wm feeds a bitcast: kept
        self.assertEqual(got, [12, 133, 142])
        self.assertEqual(relaxed, 3)
        # kept: %uvs, %uvb (the coordinate through a Function variable and the helper's parameter), %hs, %hr (the helper's returned coordinate), %dz (a derivative's
        # input, then FragDepth), %dzz (FragDepth), %wa and %wm (a bit cast's, through a Function variable)
        self.assertEqual(kept, 8)
        self.assertEqual([x for x in o if x[0] != 71], [x for x in before if x[0] != 71])   # nothing but decorations added

    def test_loose_keeps_only_what_a_cast_converts(self):   # %wa (stored, loaded, bit-cast) kept; %wm, which computed it, relaxed
        data = self.asm(FS, 'fsl'); out, relaxed, kept = self.run_on(data, 1); assert out is not None
        self.valid(out, 'fsl')
        self.assertEqual((relaxed, kept), (4, 7))

    def test_loose_keeps_a_coordinate_through_a_sign_flip_on_its_bits(self):   # uv = bitcast(float, xor(bitcast(uint, %m), sign)), %m = %m0 + %m0, samples: %m0 kept, loose or not
        # (loose keeps a seed cast's own operand %m either way; %m0, behind it, is what a cast on a coordinate's path must not let go)
        src = FS.replace('%uvf = OpFunctionCall %v2 %helper %uv\n',
                         '%uvf0 = OpFunctionCall %v2 %helper %uv\n%ux = OpCompositeExtract %float %uvf0 0\n%m0 = OpFMul %float %ux %two\n%m = OpFAdd %float %m0 %m0\n'
                         '%mb = OpBitcast %uint %m\n%mx = OpBitwiseXor %uint %mb %sign\n%mf = OpBitcast %float %mx\n%uvf = OpCompositeConstruct %v2 %mf %mf\n')
        src = src.replace('%two = OpConstant %float 2\n', '%two = OpConstant %float 2\n%sign = OpConstant %uint 2147483648\n')
        for loose in (0, 1):
            data = self.asm(src, f'fsx{loose}'); out, _, _ = self.run_on(data, loose); assert out is not None
            self.valid(out, f'fsx{loose}')
            o = ops(out)
            casts = {x[2] for op, x in o if op == 124 and len(x) == 3}            # what the bit casts convert
            adds = {x[2] for op, x in o if op == 129 and len(x) == 4 and x[1] in casts}   # %m's operand
            m = [x[1] for op, x in o if op == 133 and len(x) == 4 and x[1] in adds]   # %m0
            self.assertEqual(len(m), 1)
            relaxed = set(self.relaxed_ops(out))
            self.assertNotIn(m[0], relaxed, f'loose={loose}: the coordinate\'s fmul (behind a sign flip on its bits) relaxed')
            self.assertTrue(relaxed)   # the colour arithmetic still relaxed

    def test_the_decorations_go_with_the_annotations(self):
        out, _, _ = self.run_on(self.asm(FS, 'fs2')); assert out is not None
        seq = [op for op, _ in ops(out)]
        last_ann = max(i for i, op in enumerate(seq) if op == 71); first_type = seq.index(19)   # OpTypeVoid
        self.assertLess(last_ann, first_type)

    def test_a_vertex_shader_is_left_alone(self):
        data = self.asm(VS, 'vs'); self.assertFalse(self.wanted(data)); self.assertIsNone(self.run_on(data)[0])

    def test_a_relaxed_module_is_not_relaxed_again(self):
        out, _, _ = self.run_on(self.asm(FS, 'fs3')); assert out is not None
        again, relaxed, _ = self.run_on(out); self.assertIsNone(again); self.assertEqual(relaxed, 0)

    def test_regs_off_is_byte_for_byte_the_old_pass(self):
        for src, nm in ((FS, 'r0a'), (RS, 'r0b')):
            data = self.asm(src, nm)
            for loose in (0, 1):
                a = self.run_on(data, loose); b = self.run_regs(data, 0, loose)
                self.assertEqual(a, b[:3])
                self.assertEqual(sum(b[3].values()), 0)

    def test_regs_selects_compares_inputs_outputs(self):
        data = self.asm(RS, 'rs'); nm = names(RS)
        base, _, _ = self.run_on(data); assert base is not None
        out, relaxed, kept, g = self.run_regs(data, 7); assert out is not None
        self.valid(out, 'rs')
        dec = set(self.relaxed_ops(out)) - set(self.relaxed_ops(base))
        # %sel (a select of two 16-bit values) counted but not decorated: Mesa's vtn_handle_select ignores RelaxedPrecision, a bcsel stays 32-bit
        self.assertEqual(dec, {nm['cmp'], nm['cin'], nm['col0']})
        self.assertEqual([x for x in ops(out) if x[0] != 71], [x for x in ops(data) if x[0] != 71])   # nothing but decorations added
        # registers: r0 (the input), r1, r2 16-bit; rk (one store from the coordinate) 32-bit
        self.assertEqual(g, {'regs16': 3, 'regs32': 1, 'sel': 1, 'cmp': 1, 'in_': 1, 'in_all': 3, 'out': 1, 'out_all': 3})
        self.assertEqual((relaxed, kept), self.run_on(data)[1:])   # the arithmetic's own decisions unchanged

    def test_regs_a_select_is_never_decorated(self):   # Mesa routes OpSelect to vtn_handle_select, which never reads RelaxedPrecision
        data = self.asm(RS, 'rs5'); nm = names(RS)
        for regs in (1, 3, 5, 7):
            out, _, _, g = self.run_regs(data, regs); assert out is not None
            sels = {x[1] for op, x in ops(out) if op == 169 and len(x) >= 2}
            self.assertFalse(sels & set(self.relaxed_ops(out)), regs); self.assertEqual(g['sel'], 1, regs)
        self.assertIn(nm['sel'], set().union(*[{x[1]} for op, x in ops(data) if op == 169]))

    def test_regs_one_step_at_a_time(self):
        data = self.asm(RS, 'rs1'); nm = names(RS)
        base = set(self.relaxed_ops(self.run_on(data)[0]))
        # (outputs alone: %col0's select is not 16-bit without SPV_REGS_SEL)
        for regs, want in ((1, {'cmp'}), (2, {'cin'}), (4, set()), (5, {'cmp', 'col0'})):
            out, _, _, _ = self.run_regs(data, regs); assert out is not None
            self.valid(out, f'rs1_{regs}')
            self.assertEqual(set(self.relaxed_ops(out)) - base, {nm[x] for x in want}, regs)

    def test_regs_an_input_reaching_a_coordinate_or_a_select_stays_32_bit(self):
        nm = names(RS)
        # %cin's register also read by the select: a select does not consume narrow, so the input stays 32-bit (the select itself still may be 16-bit)
        src = RS.replace('%sel2 = OpSelect %float %cmp %m1a %tenth', '%sel2 = OpSelect %float %cmp %c0 %tenth')
        out, _, _, g = self.run_regs(self.asm(src, 'rs2'), 7); assert out is not None
        self.valid(out, 'rs2'); self.assertNotIn(nm['cin'], self.relaxed_ops(out)); self.assertEqual(g['in_'], 0)
        # %cin used as a sample coordinate too: kept, and so is its register
        src = RS.replace('%t = OpImageSampleImplicitLod %v4 %si %uv', '%cl0 = OpLoad %float %cin\n%uvc = OpCompositeConstruct %v2 %cl0 %cl0\n%t = OpImageSampleImplicitLod %v4 %si %uvc')
        out, _, _, g = self.run_regs(self.asm(src, 'rs3'), 7); assert out is not None
        self.valid(out, 'rs3'); self.assertNotIn(nm['cin'], self.relaxed_ops(out)); self.assertEqual(g['in_'], 0)

    def test_regs_a_loop_register_stored_from_itself_stays_16_bit(self):   # the greatest fixed point: acc = acc * 0.5 in a loop, its select of 16-bit values
        src = RS.replace('OpStore %rk %m1\n', 'OpStore %rk %m1\nOpBranch %lh\n%lh = OpLabel\nOpLoopMerge %lm %lc None\nOpBranch %lb\n%lb = OpLabel\n'
                         '%acc = OpLoad %float %r1\n%acc2 = OpFMul %float %acc %half\n%accs = OpSelect %float %cmp %acc2 %acc\nOpStore %r1 %accs\nOpBranchConditional %cmp %lm %lc\n'
                         '%lc = OpLabel\nOpBranch %lh\n%lm = OpLabel\n')
        nm = names(src)
        out, _, _, g = self.run_regs(self.asm(src, 'rs4'), 7); assert out is not None
        self.valid(out, 'rs4')
        self.assertNotIn(nm['accs'], self.relaxed_ops(out)); self.assertEqual((g['regs16'], g['sel']), (3, 2))   # counted, never decorated

    @unittest.skipUnless(os.environ.get('DM_SPV_DIR'), 'DM_SPV_DIR (a game\'s packed spv folder) not set')
    def test_a_games_shaders_regs(self):   # DM_SPV_RELAX_FS_REGS on every fragment shader: each result must pass spirv-val; the listed ones' counts printed
        d = Path(os.environ['DM_SPV_DIR']); n = 0; tot = {}
        lim = int(os.environ.get('DM_SPV_RELAX_TEST_MAX', '0') or 0); loose = int(os.environ.get('DM_SPV_RELAX_TEST_LOOSE', '0') or 0)
        keys = [k for k in os.environ.get('DM_SPV_RELAX_TEST_KEYS', '').split(',') if k]
        files = [d / f'{k}.spv' for k in keys] if keys else sorted(d.glob('*.spv'))
        for f in files:
            if f.name.endswith('.z.spv'): continue
            data = f.read_bytes()
            if not self.wanted(data): continue
            out, a, b, g = self.run_regs(data, 7, loose)
            if out is None: continue
            self.valid(out, f.stem + '.regs'); n += 1
            for kk, v in g.items(): tot[kk] = tot.get(kk, 0) + v
            if keys: print(f'{f.stem}: {a} relaxed, {b} kept; {g}')
            if lim and n >= lim: break
        print(f'{n} fragment shaders rewritten with regs in {d} (loose={loose}): {tot}')

    def old_pass(self):   # spv_relax.h as it was before regs (commit ca1681e3), built alone; None without git or that commit
        if getattr(self, '_old', 0) != 0: return self._old
        type(self)._old = None
        git = shutil.which('git')
        r = subprocess.run([git, '-C', REPO, 'show', 'ca1681e3:dm/android/spv_relax.h'], capture_output=True) if git else None
        if not r or r.returncode: return None
        od = self.tmp / 'old'; od.mkdir(exist_ok=True); (od / 'spv_relax.h').write_bytes(r.stdout)
        export = '__declspec(dllexport)' if os.name == 'nt' else '__attribute__((visibility("default")))'
        src = od / 'o.c'
        src.write_text('#include "spv_relax.h"\n'
                       f'{export} size_t run(const uint32_t *w, size_t n, uint32_t *s, uint32_t *o, size_t cap, int loose, int *r, int *k) {{ return spv_relax(w, n, s, o, cap, loose, r, k); }}\n')
        if os.name == 'nt':
            subprocess.run([self.bin / 'clang.exe', '--target=x86_64-pc-windows-msvc', '-ffreestanding', '-nostdlib', '-O1', '-I', od, '-c', src, '-o', od / 'o.obj'], check=True)
            subprocess.run([self.bin / 'ld.lld.exe', '-flavor', 'link', '-dll', '-noentry', f'-out:{od / "o.dll"}', str(od / 'o.obj')], check=True,
                           env=dict(os.environ, MSYS_NO_PATHCONV='1'))
            lib = ctypes.CDLL(str(od / 'o.dll'))
        else:
            cc = ['xcrun', 'clang'] if sys.platform == 'darwin' else [shutil.which('clang') or self.bin / 'clang']
            subprocess.run([*cc, '-shared', '-fPIC', '-O1', '-I', od, src, '-o', od / 'o.so'], check=True)
            lib = ctypes.CDLL(str(od / 'o.so'))
        lib.run.restype = ctypes.c_size_t; type(self)._old = lib
        return lib

    def run_old(self, lib, data, loose):
        n = len(data) // 4; b = words(data)[3]
        w = (ctypes.c_uint32 * n).from_buffer_copy(data); s = (ctypes.c_uint32 * (3 * b + n + 1))(); cap = n + 3 * b; o = (ctypes.c_uint32 * cap)()
        r, k = ctypes.c_int(), ctypes.c_int()
        q = lib.run(w, n, s, o, cap, loose, ctypes.byref(r), ctypes.byref(k))
        return (bytes(o)[:4 * q] if q else None), r.value, k.value

    # The perf3 black screen after the title (12-13, DM_SPV_RELAX_FS=<7 keys>, no REGS): regs off must be the pass the earlier build ran, byte for byte, on every module
    # (each variant: the .z files too), so a regression there is told apart from one elsewhere. Against the header of commit ca1681e3 (skipped without git)
    def test_regs_off_matches_the_pass_before_regs(self):
        lib = self.old_pass()
        if lib is None: self.skipTest('git or commit ca1681e3 not available')
        mods = [self.asm(FS, 'ob0'), self.asm(RS, 'ob1')]
        d = os.environ.get('DM_SPV_DIR')
        if d:
            keys = [k for k in os.environ.get('DM_SPV_RELAX_TEST_KEYS', '').split(',') if k]
            files = [f for k in keys for f in (Path(d) / f'{k}.spv', Path(d) / f'{k}.z.spv') if f.exists()] if keys else sorted(Path(d).glob('*.spv'))
            lim = int(os.environ.get('DM_SPV_RELAX_TEST_MAX', '0') or 0)
            mods += [m for m in (f.read_bytes() for f in (files[:lim] if lim else files)) if len(m) >= 20 and self.wanted(m)]
        for i, data in enumerate(mods):
            for loose in (0, 1):
                self.assertEqual(self.run_old(lib, data, loose), self.run_regs(data, 0, loose)[:3], f'module {i}, loose {loose}')

    @unittest.skipUnless(os.environ.get('DM_SPV_DIR'), 'DM_SPV_DIR (a game\'s packed spv folder) not set')
    def test_a_games_shaders(self):   # each rewritten module must pass spirv-val
        d = Path(os.environ['DM_SPV_DIR']); n = r = k = 0
        lim = int(os.environ.get('DM_SPV_RELAX_TEST_MAX', '0') or 0)
        for f in sorted(d.glob('*.spv')):
            data = f.read_bytes()
            if not self.wanted(data): continue
            out, a, b = self.run_on(data, int(os.environ.get('DM_SPV_RELAX_TEST_LOOSE', '0') or 0))   # DM_SPV_RELAX_TEST_LOOSE=1: the loose form
            if out is None: continue
            self.valid(out, f.stem); n += 1; r += a; k += b
            if lim and n >= lim: break
        print(f'{n} fragment shaders rewritten in {d}: {r} results relaxed, {k} kept')


if __name__ == '__main__':
    unittest.main()
