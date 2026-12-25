#!/usr/bin/env python3
"""The game pack for Warp Star Native's Import files (dm/android/java WarpImport.java), from a finished build of the player's own copy of the game.

  python scripts/make_warp_pack.py "<folder>/040077201BE50000_build" [-o <folder>]

First run scripts/build_android_from_nsp.py with --no-push on your own dump: it makes the <title ID>_build folder. This writes two things to pick in the app:
  WarpStar-GamePack.zip   the rewritten code, the shaders, the button font, the name and icon
  RomFS.img               the game's data, as the build extracted it (named here, not copied: about 20 GB)
Both hold the game's own content: they are for your own device. Never share them.
"""
import argparse, json, re, sys, time, zipfile
from pathlib import Path

ID = '040077201BE50000'


def newest(ps): ps = sorted(ps, key=lambda p: p.stat().st_mtime); return ps[-1] if ps else None


def parts(work):   # -> {name in the pack: file}, the RomFS image
    code = newest(p for p in work.glob('patched_android_*') if p.is_dir())
    game = newest(p for p in (work / 'extract').glob('*') if p.is_dir())
    if not code or not (code / 'main.fixups.tsv').is_file(): sys.exit(f'{work}: no finished build here (patched_android_*/main.fixups.tsv)')
    if not (work / 'spv').is_dir(): sys.exit(f'{work}: no shaders here (spv)')
    if not game: sys.exit(f'{work}: no extracted game here (extract)')
    out = {f'code/{f.name}': f for f in sorted(code.iterdir()) if f.is_file()}
    out.update({f'font/{f.name}': f for f in sorted((work / 'font').glob('*.ttf'))})
    for n in ('icon.jpg', 'control.nacp'):
        if (game / n).is_file(): out[n] = game / n
    out.update({f'spv/{f.name}': f for f in sorted((work / 'spv').iterdir()) if f.is_file()})
    if (work / 'aoc').is_dir(): out.update({f'aoc/{f.name}': f for f in sorted((work / 'aoc').glob('*.img'))})
    return out, game


def compute_keys(repo):   # every compute shader's key, a line each (gfx_vk_draw.inc cs_keys.txt): the host builds them ahead of the first race
    keys = set(); f = repo / 'dm/games' / ID / 'shader_facts.tsv'
    if f.is_file():
        for ln in f.read_text(encoding='utf-8').splitlines():
            k = ln.split('\t')[0]
            if re.fullmatch(r'[0-9a-f]{16}\S*', k): keys.add(k)
    return sorted(keys)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('build', type=Path, help=f'the {ID}_build folder'); ap.add_argument('-o', '--out', type=Path, help='where to write the pack (default: beside the build folder)')
    a = ap.parse_args(); work = a.build.resolve(); out = (a.out or work.parent).resolve(); out.mkdir(parents=True, exist_ok=True)
    files, game = parts(work); rom = game / 'RomFS.img'
    if not rom.is_file(): sys.exit(f'{rom} is missing: extract the game again')
    with open(rom, 'rb') as f:
        if f.read(8) != b'DMROMFS1': sys.exit(f'{rom} is not a RomFS image made by the build')
    meta = {'title_id': ID, 'name': 'Kirby Air Riders', 'version': game.name, 'romfs_bytes': rom.stat().st_size, 'unpacked_bytes': sum((f.stat().st_size + 4095) // 4096 * 4096 for f in files.values())}
    dst = out / 'WarpStar-GamePack.zip'; part = dst.with_suffix('.part'); keys = compute_keys(Path(__file__).resolve().parents[1]); t = time.time(); n = 0
    with zipfile.ZipFile(part, 'w', zipfile.ZIP_DEFLATED, allowZip64=True, compresslevel=1) as z:
        z.writestr('game.json', json.dumps(meta, indent=1))   # first: the app reads it before anything else
        if keys: z.writestr('cs_keys.txt', '\n'.join(keys) + '\n')
        for name, f in files.items():
            z.write(f, name); n += 1
            if time.time() - t > 2: t = time.time(); print(f'\r{n:,} of {len(files):,} files', end='', flush=True)
    part.replace(dst); print(f'\r{dst}: {dst.stat().st_size / 2**30:.2f} GB, {n:,} files')
    print(f'{rom}: {rom.stat().st_size / 2**30:.1f} GB')
    print('Copy both to the device, open Warp Star Native, press Import files and pick them. They hold your own copy of the game: do not share them.')


if __name__ == '__main__': main()
