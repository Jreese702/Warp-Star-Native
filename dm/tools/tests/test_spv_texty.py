"""dm/android/spv_texty.h (the numeric class, float / int / uint, each image or texel buffer of a module is read as, by Binding: gfx_vk_draw.inc texel_check compares it
with the format of the view bound there), built for the PC with the Android NDK's clang and run on modules assembled with its spirv-as (spirv-val checks them first).
Skipped without the NDK. With DM_SPV_DIR=<a game's packed spv folder>, also run over every shader there whose res.json has a buffer texture or an image, and every
compute shader with a sampled texture (texel_check's default scope): each of those bindings must be found in its module, with the class its declared format gives
(float when it has none; a sampled texture float, the translator having no integer texture type)."""
import ctypes
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

REPO = Path(__file__).resolve().parents[3]


def ndk():
    for c in (os.environ.get('ANDROID_NDK_ROOT'), *(Path(s) / 'ndk' for s in (os.environ.get('ANDROID_HOME'), os.environ.get('ANDROID_SDK_ROOT'),
              Path(os.environ.get('LOCALAPPDATA', '')) / 'Android' / 'Sdk') if s)):
        if c and Path(c).is_dir():
            vs = sorted(Path(c).iterdir()) if not (Path(c) / 'shader-tools').is_dir() else [Path(c)]
            for v in reversed(vs):
                if (v / 'shader-tools').is_dir(): return v
    return None


NDK = ndk()
HOST = 'windows-x86_64' if os.name == 'nt' else 'linux-x86_64' if os.uname().sysname == 'Linux' else 'darwin-x86_64'
EXE = '.exe' if os.name == 'nt' else ''

# float, uint and int texel buffers (uniform and storage), an array of float storage images, a sampled texture, a storage buffer (not an image) and an image without a Binding
CS = '''OpCapability Shader
OpCapability SampledBuffer
OpCapability ImageBuffer
OpMemoryModel Logical GLSL450
OpEntryPoint GLCompute %main "main"
OpExecutionMode %main LocalSize 64 1 1
OpDecorate %tbf DescriptorSet 0
OpDecorate %tbf Binding 1
OpDecorate %tbu DescriptorSet 0
OpDecorate %tbu Binding 2
OpDecorate %sbi DescriptorSet 0
OpDecorate %sbi Binding 3
OpDecorate %imf DescriptorSet 0
OpDecorate %imf Binding 4
OpDecorate %tex DescriptorSet 0
OpDecorate %tex Binding 5
OpDecorate %ssbo DescriptorSet 0
OpDecorate %ssbo Binding 6
OpDecorate %blk BufferBlock
OpMemberDecorate %blk 0 Offset 0
OpDecorate %ra ArrayStride 4
%void = OpTypeVoid
%fn = OpTypeFunction %void
%f32 = OpTypeFloat 32
%u32 = OpTypeInt 32 0
%i32 = OpTypeInt 32 1
%c4 = OpConstant %u32 4
%itbf = OpTypeImage %f32 Buffer 0 0 0 1 Unknown
%stbf = OpTypeSampledImage %itbf
%ptbf = OpTypePointer UniformConstant %stbf
%tbf = OpVariable %ptbf UniformConstant
%itbu = OpTypeImage %u32 Buffer 0 0 0 1 Unknown
%stbu = OpTypeSampledImage %itbu
%ptbu = OpTypePointer UniformConstant %stbu
%tbu = OpVariable %ptbu UniformConstant
%isbi = OpTypeImage %i32 Buffer 0 0 0 2 R32i
%psbi = OpTypePointer UniformConstant %isbi
%sbi = OpVariable %psbi UniformConstant
%iimf = OpTypeImage %f32 2D 0 0 0 2 Rgba8
%aimf = OpTypeArray %iimf %c4
%pimf = OpTypePointer UniformConstant %aimf
%imf = OpVariable %pimf UniformConstant
%itex = OpTypeImage %f32 2D 0 0 0 1 Unknown
%stex = OpTypeSampledImage %itex
%ptex = OpTypePointer UniformConstant %stex
%tex = OpVariable %ptex UniformConstant
%nob = OpVariable %psbi UniformConstant
%ra = OpTypeRuntimeArray %u32
%blk = OpTypeStruct %ra
%pblk = OpTypePointer Uniform %blk
%ssbo = OpVariable %pblk Uniform
%main = OpFunction %void None %fn
%l = OpLabel
OpReturn
OpFunctionEnd
'''


@unittest.skipIf(NDK is None, 'no Android NDK')
class SpvTexty(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        assert NDK is not None
        cls.tmp = Path(tempfile.mkdtemp())
        tools = NDK / 'shader-tools' / HOST; cls.spv_as, cls.spv_val = tools / f'spirv-as{EXE}', tools / f'spirv-val{EXE}'
        bin_ = NDK / 'toolchains/llvm/prebuilt' / HOST / 'bin'
        src = cls.tmp / 't.c'
        export = '__declspec(dllexport)' if os.name == 'nt' else '__attribute__((visibility("default")))'
        src.write_text(f'#include "spv_texty.h"\n{export} int run(const uint32_t *w, size_t n, uint32_t *s, uint32_t *b, char *c, int cap) {{ return spv_texty(w, n, s, b, c, cap); }}\n')
        env = dict(os.environ, MSYS_NO_PATHCONV='1')
        if os.name == 'nt':   # no C library: a DLL linked by lld alone
            subprocess.run([bin_ / 'clang.exe', '--target=x86_64-pc-windows-msvc', '-ffreestanding', '-nostdlib', '-O1', '-Wall', '-Werror', '-I', REPO / 'dm/android', '-c', src, '-o', cls.tmp / 't.obj'], check=True)
            subprocess.run([bin_ / 'ld.lld.exe', '-flavor', 'link', '-dll', '-noentry', f'-out:{cls.tmp / "t.dll"}', str(cls.tmp / 't.obj')], check=True, env=env)
            cls.lib = ctypes.CDLL(str(cls.tmp / 't.dll'))
        else:
            subprocess.run([bin_ / 'clang', '-shared', '-fPIC', '-O1', '-Wall', '-Werror', '-I', REPO / 'dm/android', src, '-o', cls.tmp / 't.so'], check=True)
            cls.lib = ctypes.CDLL(str(cls.tmp / 't.so'))
        cls.lib.run.restype = ctypes.c_int

    def run_on(self, data, cap=96):   # -> {binding: class} (None: not read), and the count
        n = len(data) // 4; w = (ctypes.c_uint32 * n).from_buffer_copy(data); bound = w[3] if n > 3 else 0
        s = (ctypes.c_uint32 * max(2 * bound, 1))(); b = (ctypes.c_uint32 * cap)(); c = (ctypes.c_char * cap)()
        k = self.lib.run(w, n, s, b, c, cap)
        return (None if k < 0 else {b[i]: c[i].decode() for i in range(k)}), k

    def asm(self, text, name):
        p = self.tmp / f'{name}.spvasm'; p.write_text(text)
        subprocess.run([self.spv_as, '--target-env', 'vulkan1.1', p, '-o', self.tmp / f'{name}.spv'], check=True)
        r = subprocess.run([self.spv_val, '--target-env', 'vulkan1.1', self.tmp / f'{name}.spv'], capture_output=True, text=True)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        return (self.tmp / f'{name}.spv').read_bytes()

    def test_classes_by_binding(self):
        got, k = self.run_on(self.asm(CS, 'cs'))
        self.assertEqual(got, {1: 'f', 2: 'u', 3: 's', 4: 'f', 5: 'f'})   # not the storage buffer (6), not the image without a Binding
        self.assertEqual(k, 5)

    def test_cap_and_broken_modules(self):
        data = self.asm(CS, 'cs_cap')
        got, k = self.run_on(data, cap=2)
        self.assertEqual((got, k), ({1: 'f', 2: 'u'}, 2))
        self.assertEqual(self.run_on(data[:16])[1], -1)   # no instructions past the header: not a module
        self.assertEqual(self.run_on(b'\0' * 64)[1], -1)   # no magic number
        broken = bytearray(data); broken[20:24] = (0xffff0011).to_bytes(4, 'little')   # an instruction longer than the module
        self.assertEqual(self.run_on(bytes(broken))[1], -1)

    def test_no_images(self):
        cs = '\n'.join(l for l in CS.split('\n') if not any(x in l for x in ('%tbf', '%tbu', '%sbi', '%imf', '%tex', '%nob', '%itb', '%stb', '%ptb', '%isbi', '%psbi', '%iimf', '%aimf', '%pimf', '%itex', '%stex', '%ptex', 'Buffer\n', 'SampledBuffer', 'ImageBuffer')))
        got, k = self.run_on(self.asm(cs, 'cs_none'))
        self.assertEqual((got, k), ({}, 0))

    @unittest.skipUnless(os.environ.get('DM_SPV_DIR'), 'DM_SPV_DIR not set')
    def test_a_games_shaders(self):
        import json
        d = Path(os.environ['DM_SPV_DIR']); n = found = 0; seen = {}
        for rj in sorted(d.glob('*.res.json')):
            r = json.loads(rj.read_text(encoding='utf-8'))
            cs = r.get('stage') == 'cs'
            want = {t['binding']: ('u' if t.get('format', '').endswith('Uint') else 's' if t.get('format', '').endswith('Sint') else 'f')
                    for t in r.get('images', []) + [t for t in r.get('textures', []) if cs or t.get('type', 0) & 0xff == 2]}
            if not want: continue
            sp = d / (rj.name[:-9] + ('.cs.spv' if (d / (rj.name[:-9] + '.cs.spv')).is_file() else '.spv'))
            if not sp.is_file(): continue
            n += 1; got, k = self.run_on(sp.read_bytes())
            self.assertIsNotNone(got, sp.name)
            for b, c in want.items():
                self.assertEqual(got.get(b), c, f'{sp.name} binding {b}'); found += 1
                seen[c] = seen.get(c, 0) + 1
        print(f'{n} shaders with buffer textures or images, or compute shaders with textures, {found} bindings found with their class, by class: {seen}')
        self.assertTrue(n)


if __name__ == '__main__':
    unittest.main()
