#!/usr/bin/env python3
"""The native parts of Warp Star Native's Prepare (warp_prep.py), for arm64 Android:  python build_native.py <work dir> <out dir>
  libdmsh_xlate.so   the shader translator (dm/gfx/tools/dmsh_xlate), compiled ahead of time by .NET's NativeAOT for linux-bionic-arm64. Its two extra files (dmsh_xlate_android/)
                     and the idea come from Banana Native (https://git.eden-emu.dev/moceure/BananaNative)
  libwarp_py.so, libpython3.14.so   Python as a program (warp_py.c); libwarp_spawn.so   its start (warp_spawn.c)
<work dir>/dl holds what is downloaded once, by hand: from nuget.org (10.0.16) runtime.win-x64.microsoft.dotnet.ilcompiler and
microsoft.netcore.app.runtime.nativeaot.linux-bionic-arm64, from python.org python-3.14.6-aarch64-linux-android.tar.gz. DOTNET names the .NET 10 SDK's dotnet, NDK the Android NDK.
The compiler is called directly, not through `dotnet publish`: that wants two more packages, and refuses to build for another system than its own."""
import os, shutil, subprocess, sys, tarfile, zipfile
from pathlib import Path
R = Path(__file__).resolve().parents[3]; H = Path(__file__).resolve().parent; W, O = Path(sys.argv[1]).resolve(), Path(sys.argv[2]).resolve(); O.mkdir(parents=True, exist_ok=True)
NDK = Path(os.environ['NDK']); BIN = next((NDK / 'toolchains/llvm/prebuilt').iterdir()) / 'bin'; CLANG = [str(BIN / 'clang'), '--target=aarch64-linux-android29']; DOTNET = os.environ.get('DOTNET', 'dotnet')
PAGES = ['-Wl,-z,max-page-size=16384']


def run(c, **k):
    r = subprocess.run([str(x) for x in c], capture_output=True, text=True, errors='replace', **k)
    if r.returncode: sys.exit(f'[RED] {c[0]}: {(r.stdout + r.stderr)[-3000:]}')


def unpack(pat, d):
    f = next((W / 'dl').glob(pat))
    if not (W / d).is_dir():
        if f.name.endswith('.gz'): tarfile.open(f).extractall(W / d, filter='data')
        else: zipfile.ZipFile(f).extractall(W / d)
    return W / d


def translator():
    ilc, rt = unpack('runtime.*ilcompiler*.nupkg', 'ilc') / 'tools', unpack('*nativeaot*.nupkg', 'rt') / 'runtimes/linux-bionic-arm64'; N, L = rt / 'native', rt / 'lib/net10.0'
    X = R / 'dm/gfx/tools'; s = W / 'cs'; shutil.rmtree(s, ignore_errors=True); (s / 'lib').mkdir(parents=True)
    p = (X / 'dmsh_xlate/Program.cs').read_text(encoding='utf-8'); n = p.replace('f1.Add(h)', 'f1.Add((JsonNode)JsonValue.Create(h))').replace('.AsArray().Add(new JsonObject', '.AsArray().Add((JsonNode)new JsonObject')
    assert n != p; (s / 'Program.cs').write_text(n, encoding='utf-8')   # JsonArray.Add<T> needs reflection data, which an ahead-of-time build has not
    shutil.copyfile(X / 'dmsh_xlate/dmsh_xlate.csproj', s / 'src1.xml')
    for f in ('Entry.cs', 'Sha256.cs'): shutil.copyfile(X / 'dmsh_xlate_android' / f, s / f)
    for f in (X / 'dmsh_xlate_bin').glob('*.dll'):   # the translator's libraries as the build on a computer runs them
        if f.stem != 'dmsh_xlate': shutil.copyfile(f, s / 'lib' / f.name)
    (s / 'x.csproj').write_text('''<Project Sdk="Microsoft.NET.Sdk"><PropertyGroup><OutputType>Library</OutputType><TargetFramework>net10.0</TargetFramework><Nullable>disable</Nullable><AllowUnsafeBlocks>true</AllowUnsafeBlocks>
<AssemblyName>dmsh_xlate</AssemblyName><EnableDefaultCompileItems>false</EnableDefaultCompileItems><NoWarn>$(NoWarn);CS0436</NoWarn><PathMap>$(MSBuildThisFileDirectory)=/_/</PathMap><DebugType>none</DebugType><NuGetAudit>false</NuGetAudit></PropertyGroup>
<ItemGroup><Compile Include="Program.cs;Entry.cs;Sha256.cs"/><EmbeddedResource Include="Program.cs" LogicalName="src0"/><EmbeddedResource Include="src1.xml" LogicalName="src1"/><Reference Include="lib/*.dll"/></ItemGroup></Project>''')
    (s / 'nuget.config').write_text('<configuration><packageSources><clear/></packageSources></configuration>')   # nothing fetched
    run([DOTNET, 'build', s / 'x.csproj', '-c', 'Release', '-v', 'quiet', '-nodeReuse:false', '-o', s / 'bin'], env={**os.environ, 'DOTNET_CLI_TELEMETRY_OPTOUT': '1', 'DOTNET_NOLOGO': '1'})
    refs = [*N.glob('*.dll'), *L.glob('*.dll'), *(s / 'lib').glob('*.dll')]; nat = ('System.Native', 'System.IO.Compression.Native', 'System.Security.Cryptography.Native.OpenSsl')
    F = {'System.StartupHookProvider.IsSupported': 'false', 'System.Globalization.Invariant': 'true', 'System.Resources.UseSystemResourceKeys': 'true', 'System.Diagnostics.Tracing.EventSource.IsSupported': 'false',
         'System.Diagnostics.Debugger.IsSupported': 'false', 'System.Text.Encoding.EnableUnsafeUTF7Encoding': 'false', 'System.GC.Concurrent': 'false'}
    a = [s / 'bin/dmsh_xlate.dll', f'-o:{s}/x.o', *(f'-r:{r}' for r in refs), '--targetos:linux', '--targetarch:arm64', '--dehydrate', '-O', '--nativelib', f'--exportsfile:{s}/x.exports', '--export-unmanaged-entrypoints',
         '--generateunmanagedentrypoints:dmsh_xlate', '--generateunmanagedentrypoints:System.Private.CoreLib,HIDDEN',
         *(f'--initassembly:System.Private.{x}' for x in ('CoreLib', 'StackTraceMetadata', 'TypeLoader', 'Reflection.Execution')), *(f'--directpinvoke:{q}{x}' for x in nat for q in ('', 'lib')),
         *(f'--feature:{k}={v}' for k, v in F.items()), *(f'--runtimeknob:{k}={v}' for k, v in F.items()), '--runtimeknob:RUNTIME_IDENTIFIER=linux-bionic-arm64',
         '--runtimeopt:GCgen0size=1000000', '--runtimeopt:GCLOHThreshold=1000000',   # hex: the collector can't read a phone's cache size and would run all the time (Banana Native measured it)
         '--stacktracedata', '--scanreflection', '--methodbodyfolding:generic', '--noinlinetls', '--resilient', *(f'--trim:{r.stem}' for r in refs), '--trim:dmsh_xlate']
    (s / 'x.rsp').write_text('\n'.join(map(str, a))); run([ilc / 'ilc.exe', f'@{s}/x.rsp'])
    libs = [N / f'lib{x}.a' for x in nat] + [N / f'lib{x}' for x in ('bootstrapperdll.o', 'Runtime.WorkstationGC.a', 'eventpipe-disabled.a', 'standalonegc-disabled.a', 'aotminipal.a', 'stdc++compat.a', 'brotlienc.a', 'brotlidec.a', 'brotlicommon.a')]
    run([*CLANG, s / 'x.o', '-o', O / 'libdmsh_xlate.so', f'-Wl,--version-script={s}/x.exports', '-Wl,-Bsymbolic', '-fuse-ld=lld', *libs, '-Wl,--strip-debug', '-Wl,--as-needed', '-Wl,-e,0x0', '-pthread', '-ldl', '-lz', '-llog', '-lm', '-shared',
         '-Wl,-z,relro', '-Wl,-z,now', '-Wl,--eh-frame-hdr', '-Wl,-soname,libdmsh_xlate.so', *PAGES])


def python():
    P = unpack('python-*.tar.gz', 'py') / 'prefix'; shutil.copyfile(P / 'lib/libpython3.14.so', O / 'libpython3.14.so'); Z = R / 'dm/third_party/lz4'
    run([*CLANG, '-O2', '-fPIE', '-pie', '-rdynamic', f'-I{P}/include/python3.14', f'-I{Z}', '-DLZ4LIB_VISIBILITY=__attribute__((visibility("default")))', '-o', O / 'libwarp_py.so', H / 'warp_py.c', Z / 'lz4.c', f'-L{P}/lib', '-lpython3.14', '-Wl,-rpath,$ORIGIN', *PAGES])
    run([*CLANG, '-O2', '-Wall', '-shared', '-fPIC', '-o', O / 'libwarp_spawn.so', H / 'warp_spawn.c', '-Wl,-soname,libwarp_spawn.so', *PAGES])
    for f in ('libpython3.14.so', 'libwarp_py.so', 'libwarp_spawn.so'): run([BIN / 'llvm-strip', '--strip-unneeded' if f != 'libwarp_py.so' else '--strip-debug', O / f])


translator(); python()
for f in sorted(O.iterdir()): print(f.name, f.stat().st_size)
