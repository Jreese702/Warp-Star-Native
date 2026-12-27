#!/usr/bin/env python3
"""The parts of Warp Star Native's Prepare (warp_prep.py) that are made on a computer, into one folder that build_apk.py --prep packs into the app:

  python make_prep.py <040077201BE50000_build folder> <CPython's Android package, unpacked: its prefix folder> <out folder>

  code/modules.json, <module>.zst, *.tsv   per code module: a patch from the original memory image to the prepared one (zstd, the original as its prefix), and the prepared module's lists
  shaders.tsv         where each shader lies in the game's files, its key and stage: positions and hashes, none of its bytes
  extents.tsv         how much of each constant buffer a shader reads: numbers only
  shader_facts.tsv, cs_keys.txt, font/     as the build on a computer uses them; the standard font is DejaVu Sans when the repository has it
  tools/              the build's own Python files the device runs; lib/python3.14/: the standard library, what is not needed left out
Needs Python 3.14 (compression.zstd) and a finished build of the same game version (scripts/build_android_from_nsp.py --no-push)."""
import hashlib, json, re, shutil, struct, sys
from pathlib import Path
from compression import zstd
R = Path(__file__).resolve().parents[3]; ID = '040077201BE50000'; H = Path(__file__).resolve().parent
sys.path[:0] = [str(R / p) for p in ('dm/tools', 'dm/android/tools', 'dm/gfx/tools', 'scripts')]
import nso, romfs_image as ri, spv_build as sb   # noqa: E402


def main():
    work, py, out = map(Path, sys.argv[1:4]); ex = next((work / 'extract').glob('v*')); pat = next(work.glob('patched_android_*')); shutil.rmtree(out, ignore_errors=True); (out / 'code').mkdir(parents=True)
    img = ex / 'RomFS.img'; files = ri.read_index(img); mods = []; P = zstd.CompressionParameter
    nros = {ln.split('\t')[0]: ln.split('\t')[4].removeprefix('loose ').replace('\\', '/') for ln in (pat / 'nro.tsv').read_text().splitlines() if ln and ln[0] != '#'}
    f = open(img, 'rb')
    def romfs(path): _, a, n = files[path]; f.seek(a); return f.read(n)
    for p in sorted(pat.glob('*.patched.bin')):
        name = p.name.split('.')[0]; raw = romfs(nros[name]) if name in nros else (ex / 'ExeFS' / name).read_bytes()
        mem = bytes(nso.load(raw, name).image); new = p.read_bytes(); d = zstd.ZstdDict(mem, is_raw=True).as_prefix
        z = zstd.compress(new, options={P.compression_level: 19, P.window_log: 28, P.enable_long_distance_matching: 1}, zstd_dict=d)
        assert zstd.decompress(z, zstd_dict=d, options={zstd.DecompressionParameter.window_log_max: 28}) == new
        (out / f'code/{name}.zst').write_bytes(z)
        mods.append({'name': name, **({'romfs': '/' + nros[name]} if name in nros else {'exefs': name}), 'from': hashlib.sha256(mem).hexdigest(), 'size': len(new), 'sha256': hashlib.sha256(new).hexdigest()}); print(name, len(new), '→', len(z))
    (out / 'code/modules.json').write_text(json.dumps(mods, indent=1))
    for t in pat.glob('*.tsv'): shutil.copyfile(t, out / 'code' / t.name)
    # the shaders: shader_map.tsv names the record each was found in; its place in the record is looked up here
    src = {}
    for ln in (R / f'dm/games/{ID}/shader_map.tsv').read_text(encoding='utf-8').splitlines():
        c = ln.split('\t')
        if len(c) == 5 and c[1].isdigit(): src.setdefault(c[4].split('#')[0], set()).add((c[4].split('#')[1].split('@')[0], int(c[4].split('@')[1].split('#')[0], 16)))
    STAGE = {'vs', 'ps', 'gs', 'cs'}; pkg = {}
    for b in (work / 'shader/pkg').glob('*.bin'):
        for rec in sb.records(b.read_bytes()): body, ctl = sb.split(rec); pkg[sb.key_of(ctl, body)] = (b.name[:2], ctl, body)
    assert {s for s, _, _ in pkg.values()} <= STAGE; rows, seen = [], set(); MAGIC = re.escape(sb.CTL_MAGIC)
    for path, recs in sorted(src.items()):
        _, base, size = files[path.lstrip('/')]
        whole = romfs(path.lstrip('/')) if size < 64 << 20 else None
        if whole is not None:   # a small file (the upscaler's pack): its shaders by their bytes, from the file's start
            for k, (st, ctl, body) in pkg.items():
                if any(kind == 'NDSR' for kind, _ in recs) and (o := whole.find(body)) >= 0 and k not in seen:
                    c = whole.find(ctl)
                    if c >= 0: rows.append((k, st, path, 0, 0, c, len(ctl), o, len(body))); seen.add(k)
            continue
        for kind, at in sorted(recs, key=lambda r: r[1]):
            f.seek(base + at); b = f.read(min(1 << 20, size - at)); z = b[:4] == b'\x28\xb5\x2f\xfd'
            if z: b = zstd.ZstdDecompressor().decompress(b)
            for m in re.finditer(MAGIC, b if z else b[:4]):
                c = m.start()
                if c & 7 or c + 0x48 > len(b): continue
                nctl, ncode = struct.unpack_from('<I', b, c + 0x30)[0], struct.unpack_from('<I', b, c + 0x44)[0]; ctl, body = b[c:c + nctl], b[c + nctl:c + nctl + ncode]; k = sb.key_of(ctl, body)
                if k in pkg and k not in seen: seen.add(k); rows.append((k, pkg[k][0], path, at, int(z), c, nctl, c + nctl, ncode))
    print(len(rows), 'of', len(pkg), 'shaders placed'); assert seen == set(pkg), sorted(set(pkg) - seen)[:5]
    (out / 'shaders.tsv').write_text('# key, stage, file, record, zstd frame, control section: place and length, code: place and length (make_prep.py)\n' + ''.join('\t'.join(map(str, r)) + '\n' for r in rows), newline='\n')
    # how much of each constant buffer a shader reads (spv_android.py cb_extents): numbers it takes the device most of the time to work out, taken from this build's res.json files
    from concurrent.futures import ThreadPoolExecutor
    def ext(r): return r[0] + '\t' + ' '.join(f'{c["binding"]}:{c["ext"]}' for c in json.loads((work / f'spv/{r[0]}.res.json').read_bytes()).get('cbufs') or [])
    with ThreadPoolExecutor(16) as ex: (out / 'extents.tsv').write_text('\n'.join(ex.map(ext, rows)) + '\n', newline='\n')
    facts = (R / f'dm/games/{ID}/shader_facts.tsv').read_text(encoding='utf-8'); (out / 'shader_facts.tsv').write_text(facts, encoding='utf-8', newline='\n')
    (out / 'cs_keys.txt').write_text('\n'.join(sorted({x.split('\t')[0] for x in facts.splitlines() if re.fullmatch(r'[0-9a-f]{16}\S*', x.split('\t')[0])})) + '\n', newline='\n')
    (out / 'font').mkdir(); shutil.copyfile(work / 'font/nintendo_ext.ttf', out / 'font/nintendo_ext.ttf'); dj = R / 'dm/android/fonts/DejaVuSans.ttf'
    if dj.is_file(): shutil.copyfile(dj, out / 'font/standard.ttf')
    else: print('no DejaVuSans.ttf: the game would use the device\'s own font')
    (out / 'tools').mkdir()
    for t in ('scripts/pack_nup.py', 'dm/tools/romfs_image.py', 'dm/tools/nso.py', 'dm/android/tools/spv_build.py', 'dm/android/tools/spv_android.py', 'dm/gfx/tools/dmsh_ampere.py', 'dm/gfx/tools/dmsh_meshstage.py', 'dm/gfx/tools/dmsh_abi.py'):
        shutil.copyfile(R / t, out / 'tools' / Path(t).name)
    s = (out / 'tools/spv_build.py').read_text(encoding='utf-8'); a = "sys.path.insert(0, str(HERE.parents[1] / 'gfx/tools')); "; assert a in s; (out / 'tools/spv_build.py').write_text(s.replace(a, ''), encoding='utf-8', newline='\n')
    (out / 'nvn').mkdir(); shutil.copyfile(R / 'dm/gfx/nvn/dmsh_abi.h', out / 'nvn/dmsh_abi.h')   # dmsh_abi.py reads it there
    shutil.copyfile(H / 'warp_prep.py', out / 'warp_prep.py')
    lib = py / 'lib/python3.14'; drop = {'test', 'idlelib', 'tkinter', 'turtledemo', 'ensurepip', 'lib2to3', 'pydoc_data', 'unittest', 'sqlite3', 'xmlrpc', 'curses', 'dbm', 'wsgiref', 'venv', 'site-packages', '__pycache__', '_pyrepl', 'asyncio', 'distutils', 'xml', 'html'}
    def ignore(d, names): return {n for n in names if n in drop or n.startswith('config-') or re.match(r'(_ssl|_hashlib|_sqlite3|_test|_ctypes_test|_codecs_|_xx|xx|_interp|_remote_debugging)', n) and '.so' in n}
    shutil.copytree(lib, out / 'lib/python3.14', ignore=ignore)
    print(sum(x.stat().st_size for x in out.rglob('*') if x.is_file()) >> 20, 'MB in', out)


main()
