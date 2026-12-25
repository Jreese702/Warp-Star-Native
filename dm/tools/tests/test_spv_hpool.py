"""dm/android/spv_hpool.h (texture arrays whose handles sit in a uniform buffer read through the texture and sampler pools by ID), built for the PC with the Android
NDK's clang and run on modules assembled with its spirv-as; spirv-val checks the result, and again after spv_pool.h has moved the pools into the replay's pool set, as
lm_code runs the two. Skipped without the NDK.
With DM_SPV_DIR=<a game's packed spv folder>, also run over every shader there with such arrays, picked as gfx_vk_draw.inc sh_load picks them (a bank of c3..c17, 64
elements or more, no buffer texture, handle type 0 to 2; a bank with no uniform block in res.json gets one at 0x7100 + its slot, as hp_pick gives it), each array tried
alone first as sh_load's dry run does; every module rewritten must pass spirv-val before and after spv_pool. DM_SPV_HPOOL_MAX caps how many shaders, DM_SPV_HPOOL_VAL=0 skips the spirv-val runs there."""
import collections
import ctypes
import faulthandler
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest

from test_spv_readonly import NDK, HOST, EXE   # noqa: E402

REPO = Path(__file__).resolve().parents[3]
N = 65536
faulthandler.enable()
WHY = {1: 'shape', 2: 'block', 3: 'array used other than by a chain', 4: 'chain', 5: 'pointer used other than by a load', 6: 'element used other than by an image instruction',
       7: 'no uint type', 8: 'type 2 sampler ID', 9: 'unreadable'}

FS = '''OpCapability Shader
OpCapability ImageQuery
%glsl = OpExtInstImport "GLSL.std.450"
OpMemoryModel Logical GLSL450
OpEntryPoint Fragment %main "main" %uv %out %idx%EPX%
OpExecutionMode %main OriginUpperLeft
OpName %ta "fp_t2d_cb7_0"
OpDecorate %uv Location 0
OpDecorate %idx Location 1
OpDecorate %idx Flat
OpDecorate %out Location 0
OpDecorate %arrv4 ArrayStride 16
OpMemberDecorate %blk 0 Offset 0
OpDecorate %blk Block
OpDecorate %c7 DescriptorSet 1
OpDecorate %c7 Binding 3
OpDecorate %c2 DescriptorSet 1
OpDecorate %c2 Binding 1
OpDecorate %ta DescriptorSet 1
OpDecorate %ta Binding 10
OpDecorate %tb DescriptorSet 1
OpDecorate %tb Binding 8202
OpDecorate %tc DescriptorSet 1
OpDecorate %tc Binding 20
OpDecorate %td DescriptorSet 1
OpDecorate %td Binding 30
OpDecorate %smp DescriptorSet 1
OpDecorate %smp Binding 40
%void = OpTypeVoid
%fn = OpTypeFunction %void
%f32 = OpTypeFloat 32
%v2 = OpTypeVector %f32 2
%v4 = OpTypeVector %f32 4
%u32 = OpTypeInt 32 0
%i32 = OpTypeInt 32 1
%v2i = OpTypeVector %i32 2
%bool = OpTypeBool
%u4096 = OpConstant %u32 4096
%u8192 = OpConstant %u32 8192
%i0 = OpConstant %i32 0
%f0 = OpConstant %f32 0
%f05 = OpConstant %f32 0.5
%arrv4 = OpTypeArray %v4 %u4096
%blk = OpTypeStruct %arrv4
%pblk = OpTypePointer Uniform %blk
%c7 = OpVariable %pblk Uniform
%c2 = OpVariable %pblk Uniform
%img = OpTypeImage %f32 2D 0 0 0 1 Unknown
%imgd = OpTypeImage %f32 2D 1 0 0 1 Unknown
%simg = OpTypeSampledImage %img
%simgd = OpTypeSampledImage %imgd
%sam = OpTypeSampler
%aa = OpTypeArray %simg %u8192
%ab = OpTypeArray %simgd %u8192
%ac = OpTypeArray %img %u8192
%paa = OpTypePointer UniformConstant %aa
%pab = OpTypePointer UniformConstant %ab
%pac = OpTypePointer UniformConstant %ac
%psimg = OpTypePointer UniformConstant %simg
%psimgd = OpTypePointer UniformConstant %simgd
%pimg = OpTypePointer UniformConstant %img
%psam = OpTypePointer UniformConstant %sam
%ta = OpVariable %paa UniformConstant
%tb = OpVariable %pab UniformConstant
%tc = OpVariable %pac UniformConstant
%td = OpVariable %paa UniformConstant
%smp = OpVariable %psam UniformConstant
%pin2 = OpTypePointer Input %v2
%pini = OpTypePointer Input %i32
%pout = OpTypePointer Output %v4
%uv = OpVariable %pin2 Input
%idx = OpVariable %pini Input
%out = OpVariable %pout Output
%main = OpFunction %void None %fn
%l0 = OpLabel
%c = OpLoad %v2 %uv
%i = OpLoad %i32 %idx
%u = OpBitcast %u32 %i
%pa = OpAccessChain %psimg %ta %i
%sa = OpLoad %simg %pa
%r1 = OpImageSampleImplicitLod %v4 %sa %c
%EXTRA%
%pb = OpAccessChain %psimgd %tb %u
%sb = OpLoad %simgd %pb
%r2 = OpImageSampleDrefExplicitLod %f32 %sb %c %f05 Lod %f0
%pc = OpAccessChain %pimg %tc %i
%ic = OpLoad %img %pc
%vi = OpConvertFToS %v2i %c
%r3 = OpImageFetch %v4 %ic %vi Lod %i0
%sm = OpLoad %sam %smp
%sc = OpSampledImage %simg %ic %sm
%r4 = OpImageSampleImplicitLod %v4 %sc %c
%pd = OpAccessChain %psimg %td %u
%sd = OpLoad %simg %pd
%imd = OpImage %img %sd
%sz = OpImageQuerySizeLod %v2i %imd %i0
%cond = OpFOrdLessThan %bool %r2 %f05
OpSelectionMerge %l2 None
OpBranchConditional %cond %l1 %l2
%l1 = OpLabel
%r5 = OpImageSampleImplicitLod %v4 %sd %c
OpBranch %l2
%l2 = OpLabel
%r6 = OpPhi %v4 %r1 %l0 %r5 %l1
%s1 = OpFAdd %v4 %r6 %r3
%s2 = OpFAdd %v4 %s1 %r4
%szf = OpConvertSToF %v2 %sz
%e0 = OpCompositeExtract %f32 %szf 0
%s3 = OpVectorTimesScalar %v4 %s2 %e0
OpStore %out %s3
OpReturn
OpFunctionEnd
'''
# bind, cb_bind, w0, ty, w1, sb_bind: a type 0 array, a type 1 depth array with its sampler word in c2 (word 348), an image array at word 2, a type 2 array at word 4
SPEC = [(10, 3, 0, 0, 0, 0), (8202, 3, 0, 1, 348, 1), (20, 3, 2, 0, 0, 0), (30, 3, 4, 2, 5, 0)]


def words(data) -> list[int]:
    return list(struct.unpack(f'<{len(data) // 4}I', data))


def instrs(data):
    w = words(data); i = 5
    while i < len(w):
        n = w[i] >> 16; yield w[i] & 0xffff, w[i:i + n]; i += n


@unittest.skipIf(NDK is None, 'no Android NDK')
class SpvHpool(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        assert NDK is not None
        cls.tmp = Path(tempfile.mkdtemp())
        tools = NDK / 'shader-tools' / HOST; cls.spv_as, cls.spv_val = tools / f'spirv-as{EXE}', tools / f'spirv-val{EXE}'
        bin_ = NDK / 'toolchains/llvm/prebuilt' / HOST / 'bin'
        src = cls.tmp / 'h.c'
        export = '__declspec(dllexport)' if os.name == 'nt' else '__attribute__((visibility("default")))'
        src.write_text('#include "spv_hpool.h"\n#include "spv_pool.h"\n'
                       f'{export} size_t hp(const uint32_t *w, size_t n, const uint32_t *a, int na, uint32_t *s, uint32_t *o, size_t cap, size_t *need, int *info) {{\n'
                       '    return spv_hpool(w, n, (const struct spv_hpool_arr *)a, na, s, o, cap, need, info); }\n'
                       f'{export} size_t pool(const uint32_t *w, size_t n, uint32_t nn, uint32_t *s, uint32_t *o, size_t cap, size_t *need, int *info) {{\n'
                       '    struct spv_pool_cfg c = {nn, 4, 0, 1, 2, 3, 1, 1}; return spv_pool(w, n, &c, s, o, cap, need, info); }\n')
        env = dict(os.environ, MSYS_NO_PATHCONV='1')
        if os.name == 'nt':   # no C library: a DLL linked by lld alone
            subprocess.run([bin_ / 'clang.exe', '--target=x86_64-pc-windows-msvc', '-ffreestanding', '-nostdlib', '-O1', '-Wall', '-Wextra', '-Werror', '-I', REPO / 'dm/android', '-c', src, '-o', cls.tmp / 'h.obj'], check=True)
            subprocess.run([bin_ / 'ld.lld.exe', '-flavor', 'link', '-dll', '-noentry', f'-out:{cls.tmp / "h.dll"}', str(cls.tmp / 'h.obj')], check=True, env=env)
            cls.lib = ctypes.CDLL(str(cls.tmp / 'h.dll'))
        else:
            cc = ['xcrun', 'clang'] if sys.platform == 'darwin' else [shutil.which('clang') or bin_ / 'clang']
            subprocess.run([*cc, '-shared', '-fPIC', '-O1', '-Wall', '-Wextra', '-Werror', '-I', REPO / 'dm/android', src, '-o', cls.tmp / 'h.so'], check=True)
            cls.lib = ctypes.CDLL(str(cls.tmp / 'h.so'))
        u32p, szp, ip = ctypes.POINTER(ctypes.c_uint32), ctypes.POINTER(ctypes.c_size_t), ctypes.POINTER(ctypes.c_int)
        cls.lib.hp.argtypes = [u32p, ctypes.c_size_t, u32p, ctypes.c_int, u32p, u32p, ctypes.c_size_t, szp, ip]; cls.lib.hp.restype = ctypes.c_size_t
        cls.lib.pool.argtypes = [u32p, ctypes.c_size_t, ctypes.c_uint32, u32p, u32p, ctypes.c_size_t, szp, ip]; cls.lib.pool.restype = ctypes.c_size_t

    @classmethod
    def hpool(cls, data, spec, dry=False):
        """→ (the rewritten module or None, info); dry: (whether it applies, info), as sh_load asks"""
        n = len(data) // 4; w = (ctypes.c_uint32 * n).from_buffer_copy(data); bound = w[3]
        a = (ctypes.c_uint32 * (6 * max(1, len(spec))))(*[x for e in spec for x in e])
        s = (ctypes.c_uint32 * (9 * bound))(); need = ctypes.c_size_t(); info = ctypes.c_int()
        cls.lib.hp(w, n, a, len(spec), s, None, 0, ctypes.byref(need), ctypes.byref(info))
        if dry: return need.value > 0, info.value
        if not need.value: return None, info.value
        o = (ctypes.c_uint32 * need.value)()
        k = cls.lib.hp(w, n, a, len(spec), s, o, need.value, ctypes.byref(need), ctypes.byref(info))
        return (bytes(o)[:4 * k] if k else None), info.value

    @classmethod
    def pool(cls, data):
        n = len(data) // 4; w = (ctypes.c_uint32 * n).from_buffer_copy(data); bound = w[3]
        s = (ctypes.c_uint32 * (9 * bound))(); need = ctypes.c_size_t(); info = ctypes.c_int()
        cls.lib.pool(w, n, N, s, None, 0, ctypes.byref(need), ctypes.byref(info))
        if not need.value: return None, info.value
        o = (ctypes.c_uint32 * need.value)()
        k = cls.lib.pool(w, n, N, s, o, need.value, ctypes.byref(need), ctypes.byref(info))
        return (bytes(o)[:4 * k] if k else None), info.value

    def val(self, data, name):
        p = self.tmp / name; p.write_bytes(data)
        env = 'vulkan1.1spv1.4' if words(data)[1] >= 0x10400 else 'vulkan1.1'
        r = subprocess.run([self.spv_val, '--target-env', env, p], capture_output=True, text=True)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)

    def asm(self, text, name, env='vulkan1.1'):
        p = self.tmp / f'{name}.spvasm'; p.write_text(text)
        subprocess.run([self.spv_as, '--target-env', env, p, '-o', self.tmp / f'{name}.spv'], check=True)
        return (self.tmp / f'{name}.spv').read_bytes()

    def decor(self, data):   # id → {decoration: operand}
        out = {}
        for op, ins in instrs(data):
            if op == 71: out.setdefault(ins[1], {})[ins[2]] = ins[3] if len(ins) > 3 else True
        return out

    def module(self, extra='', epx=''):
        return FS.replace('%EXTRA%\n', extra).replace('%EPX%', epx)

    def check(self, data, name):
        self.val(data, f'{name}_in.spv')
        out, info = self.hpool(data, SPEC)
        self.assertIsNotNone(out, f'info {info:#x}'); self.assertEqual(info, 1)
        self.val(out, f'{name}_hp.spv')
        d = self.decor(out)
        self.assertFalse([v for v in d.values() if v.get(33) in (10, 8202, 20, 30)], 'the arrays are gone')
        pools = sorted(v[33] for v in d.values() if v.get(34) == 0 and 33 in v)
        self.assertEqual(pools, [0x7000, 0x7001, 0x7002], 'two image types and the samplers')
        ops = collections.Counter(op for op, _ in instrs(out))
        self.assertEqual(ops[86], 4, 'a sampled image before each of the 3 combined uses, and the shader\'s own')
        self.assertEqual(ops[100], 0, 'OpImage of a pool element is the image')
        pout, pinfo = self.pool(out)
        self.assertIsNotNone(pout, f'spv_pool info {pinfo:#x}')
        self.assertEqual(pinfo & 15, 1 | 2 | 4 | 8, 'images, samplers, comparison samplers, marks')
        self.val(pout, f'{name}_pool.spv')
        d = self.decor(pout)
        self.assertEqual({(v[34], v[33]) for v in d.values() if 34 in v and 33 in v and v[34] == 4}, {(4, 0), (4, 1), (4, 2), (4, 3)})
        return out, pout

    def test_hand_module(self):
        self.check(self.asm(self.module(), 'fs'), 'fs')

    def test_spirv_1_4_interface(self):   # the arrays leave the entry point's interface, the pools and the uniform blocks join it
        out, _ = self.check(self.asm(self.module(epx=' %ta %tb %tc %td %smp'), 'fs14', 'vulkan1.1spv1.4'), 'fs14')
        ep = next(ins for op, ins in instrs(out) if op == 15)
        self.assertEqual(len(ep), 3 + 2 + 3 + 1 + 3 + 2, 'model, function, "main", 3 inputs and outputs, the sampler, 3 pools, 2 blocks')

    def test_alone_and_absent(self):
        data = self.asm(self.module(), 'fsa')
        for e in SPEC: self.assertEqual(self.hpool(data, [e], dry=True), (True, 0))
        self.assertEqual(self.hpool(data, [(99, 3, 0, 0, 0, 0)]), (None, 0), 'an array the module does not have')
        out, info = self.hpool(data, [SPEC[1]]); self.assertEqual(info, 1); self.val(out, 'fsa_one.spv')
        self.val(self.pool(out)[0], 'fsa_one_pool.spv')

    def test_block_declared(self):   # banks the module has no block for (the shader read them only through the handles): declared at the array's set
        data = self.asm(self.module(), 'fsn')
        spec = [(10, 50, 0, 0, 0, 0), (8202, 50, 0, 1, 348, 51), (30, 3, 4, 2, 5, 0)]
        out, info = self.hpool(data, spec); self.assertEqual(info, 1)
        self.val(out, 'fsn_hp.spv')
        d = self.decor(out)
        self.assertEqual(sorted(v[33] for v in d.values() if v.get(34) == 1 and v.get(33) in (50, 51)), [50, 51], 'one block per new binding, at set 1')
        pout, pinfo = self.pool(out); self.assertEqual(pinfo & 15, 15); self.val(pout, 'fsn_pool.spv')
        out, _ = self.hpool(self.asm(self.module(epx=' %ta %tb %tc %td %smp'), 'fsn14', 'vulkan1.1spv1.4'), spec)
        self.val(out, 'fsn14_hp.spv'); self.val(self.pool(out)[0], 'fsn14_pool.spv')

    def test_refused(self):
        data = self.asm(self.module('%all = OpLoad %aa %ta\n'), 'fsw')
        self.assertEqual(self.hpool(data, SPEC), (None, 2 | 3 << 8), 'the whole array loaded')
        data = self.asm(self.module('%cp = OpCopyObject %simg %sa\n'), 'fsc')
        self.assertEqual(self.hpool(data, SPEC), (None, 2 | 6 << 8), 'an element copied')
        data = self.asm(self.module('%pp = OpCopyObject %psimg %pa\n'), 'fsp')
        self.assertEqual(self.hpool(data, SPEC), (None, 2 | 5 << 8), 'an element pointer copied')
        data = self.asm(self.module(), 'fsb')
        self.assertEqual(self.hpool(data, [(10, 40, 0, 0, 0, 0)]), (None, 2 | 2 << 8), 'binding 40 is a sampler, not a block')
        self.assertEqual(self.hpool(data, [(30, 3, 4, 2, 4096, 0)]), (None, 2 | 8 << 8), 'a type 2 sampler ID past the pool')
        self.assertEqual(self.hpool(data, [SPEC[0], (40, 3, 0, 0, 0, 0)]), (None, 2 | 1 << 8), 'a lone sampler is no texture array')

    @unittest.skipUnless(os.environ.get('DM_SPV_DIR'), 'DM_SPV_DIR not set')
    def test_a_games_shaders(self):
        d = Path(os.environ['DM_SPV_DIR']); cap = int(os.environ.get('DM_SPV_HPOOL_MAX', '0') or 0); dov = os.environ.get('DM_SPV_HPOOL_VAL', '1') != '0'
        sh = arrs = arrs_ok = sh_all = sh_part = sh_none = mods = mods_ok = 0; why = collections.Counter(); ex = {}; bad = []
        for rj in sorted(d.glob('*.res.json')):
            r = json.loads(rj.read_text(encoding='utf-8'))
            cb = {c.get('slot'): c.get('binding') for c in r.get('cbufs', [])}
            cand = []; used = set(cb.values()) | {t.get('binding') for t in r.get('textures', []) + r.get('images', [])} | {b.get('binding') for b in r.get('sbufs', [])}
            for t in r.get('textures', []):   # sh_load's candidates (gfx_vk_draw.inc hp_pick)
                cs = t.get('cbuf_slot', 2)
                if cs < 0: continue
                ts, ss = cs & 0xffff, ((cs >> 16) - 1 if cs >> 16 else cs & 0xffff)
                h = t.get('handle', 0); ty = (h >> 28) & 15
                if not 3 <= ts <= 17 or t.get('array', 1) < 64 or (t.get('type', 3) & 0xff) == 2 or ty > 2: continue
                for bk in (ts, ss) if ty == 1 else (ts,):   # a bank with no block: one at 0x7100 + its slot (hp_pick)
                    if bk not in cb and 0 <= bk < 18 and 0x7100 + bk not in used: cb[bk] = 0x7100 + bk
                if ts not in cb or (ty == 1 and ss not in cb): continue
                cand.append((t['binding'], cb[ts], h & 0x3fff, ty, (h >> 14) & 0x3fff, cb[ss] if ty == 1 else 0))
            if not cand: continue
            sh += 1; arrs += len(cand)
            sp = d / (rj.name[:-9] + '.spv'); data = sp.read_bytes()
            spec = []
            for e in cand:
                ok, info = self.hpool(data, [e], dry=True)
                if ok: spec.append(e)
                else: why[WHY.get(info >> 8, f'info {info:#x}') if info else 'not in the module'] += 1; ex.setdefault(info, sp.name)
            arrs_ok += len(spec)
            if not spec: sh_none += 1; continue
            if len(spec) == len(cand): sh_all += 1
            else: sh_part += 1
            for m in (sp, d / (rj.name[:-9] + '.z.spv'), d / (rj.name[:-9] + '.tf.spv')):
                if not m.is_file(): continue
                mods += 1; out, info = self.hpool(m.read_bytes(), spec)
                if not out: bad.append((m.name, info)); continue
                pout, pinfo = self.pool(out)
                if not pout or not pinfo & 1: bad.append((m.name, f'spv_pool {pinfo:#x}')); continue
                mods_ok += 1
                if dov:
                    with self.subTest(module=m.name): self.val(out, 'game_hp.spv'); self.val(pout, 'game_pool.spv')
            if cap and sh >= cap: break
        print(f'\n{sh} shaders with candidate arrays ({arrs} arrays): {arrs_ok} arrays convert; {sh_all} shaders wholly, {sh_part} in part, {sh_none} not at all; '
              f'{mods_ok} of {mods} modules rewritten and through spv_pool{" (spirv-val on each)" if dov else ""}')
        print(f'arrays left, by why: {dict(why)}; examples: {dict(list(ex.items())[:6])}; modules failed: {bad[:8]}')
        self.assertTrue(sh); self.assertFalse(bad)


if __name__ == '__main__':
    unittest.main()
