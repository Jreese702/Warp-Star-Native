# Warp Star Native's Prepare, on the device itself: the player's own dump of the game (a NUP) → what scripts/build_android_from_nsp.py and make_warp_pack.py make on a computer.
#   RomFS.img   the index of the game's files. A file the NUP holds as it is stays there (dm/host/romfs_image.h IMG_ENT_DUMP: read from the dump while the game runs);
#               only the files the NUP holds compressed are unpacked into the image. For the NUP this was made with: 0.4 GB instead of 20
#   code/       each module unpacked, then the prepared one made from it with a patch (code/<module>.zst, a zstd frame with the module's memory image as its prefix)
#   spv/        every shader read at its place in the dump (shaders.tsv), translated (libdmsh_xlate.so) and made ready (spv_android.py), by several processes
#   font/, cs_keys.txt, game.json, and the name and icon when the dump has them
# The patches and the list of shaders are for one version of the game (make_prep.py), so any other one is refused by name.
# It goes on where it stopped: a shader with its .res.json, a module with the right SHA-256 and a finished RomFS.img are kept.
# Usage: warp_prep.py prepare <dump's descriptor> <out dir> <libdmsh_xlate.so> <processes>     (WarpPrepare.java; WarpSpawn.java passes the open file)
#        warp_prep.py worker ...  |  check ...                                                (its own processes)
# Output, a line each: {"k": permille, "say": text}; {"error": text} (for the player), or {"done": true}
import ctypes, hashlib, json, mmap, os, re, shutil, struct, subprocess, sys, threading, time, traceback
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE / 'tools'))
TITLE, VERSION, VERSION_NAME = 0x040077201BE50000, 458752, '1.3.3'
FLAG_DUMP = 4                       # romfs_image.h IMG_ENT_DUMP
BATCH = 24                          # shaders a process takes at a time: a few seconds of work
SPAN = 1 << 20                      # no record of shaders takes up more


class Stop(Exception): pass         # its text is for the player
def out(**o): sys.stdout.write(json.dumps(o) + '\n'); sys.stdout.flush()


def lz4_module():   # nso.py's lz4.block, from the program itself (warp_py.c has lz4's decoder built in)
    import types
    f = ctypes.CDLL(None).LZ4_decompress_safe; f.argtypes = [ctypes.c_char_p, ctypes.c_char_p, ctypes.c_int, ctypes.c_int]; f.restype = ctypes.c_int
    m, b = types.ModuleType('lz4'), types.ModuleType('lz4.block')
    class LZ4BlockError(Exception): pass
    def decompress(raw, uncompressed_size):
        raw, buf = bytes(raw), ctypes.create_string_buffer(uncompressed_size); n = f(raw, buf, len(raw), uncompressed_size)
        if n < 0: raise LZ4BlockError(f'code {n}')
        return buf.raw[:n]
    b.decompress, b.LZ4BlockError, m.block = decompress, LZ4BlockError, b; sys.modules['lz4'], sys.modules['lz4.block'] = m, b


def open_nup(fd):
    import pack_nup
    class Fd(pack_nup.Nup):
        def __init__(self):
            self.path = Path('the dump')
            size = os.fstat(fd).st_size
            if size < pack_nup.SUPER.size: raise pack_nup.Error('empty')
            self.mm = mmap.mmap(fd, 0, access=mmap.ACCESS_READ); self._read()
    return pack_nup, Fd()


def find_game(fd):   # → pack_nup, the NUP, the package whose code runs, its RomFS folder
    try: pn, n = open_nup(fd)
    except Exception as e:
        if 'its header says' in str(e): raise Stop('This .nup is not complete. Copy it to this device again.') from e
        raise Stop('This file can\'t be read as a .nup game file. It may be damaged: copy it again.') from e
    try: app, base, vers, _ = pn.scan(n)
    except pn.Error as e: raise Stop('This .nup holds no game this app can use.') from e
    if app != TITLE: raise Stop('This is another game. The app needs Kirby Air Riders (Switch 2).')
    if VERSION not in vers: raise Stop(f'This .nup does not hold version {VERSION_NAME} of the game, which this app needs' + (' (it has an update of another version).' if vers else ' (it has no update).'))
    k = vers[VERSION]
    return pn, n, k, base, pn.romfs_of(k, base)


# ---------------- RomFS.img: the index, and the files the dump holds compressed ----------------
def image(pn, n, d, dst, tick):
    import romfs_image as ri
    ents = pn.entries(n, d); stamp = dst.with_name('RomFS.img.for'); want = f'{n.toc_sha.hex()} {len(n.mm)}'
    if dst.is_file() and stamp.is_file() and stamp.read_text() == want: return ents
    todo = sum(n.files[e[1]][1] for e in ents if not e[2] and n.files[e[1]][5]); did = 0
    if shutil.disk_usage(dst.parent).free < todo + (64 << 20): raise Stop(f'Not enough room: unpacking the game\'s data needs {todo / 2**30:.1f} GB.')
    part = dst.with_name('RomFS.img.part')
    with open(part, 'wb') as f:
        f.write(b'\0' * ri.HEAD.size); off = ri.HEAD.size
        for e in ents:
            if e[2]: continue
            _, size, _, at, _, codec = n.files[e[1]]
            if codec == 0 and size: e[3], e[4] = at, size
            else: e[3], e[4] = off, n.copy(e[1], f); off += size; did += size; tick(did / max(todo, 1))
        pool, idx = bytearray(), bytearray()
        for name, i, isdir, a, b in ents:
            idx += ri.ENT.pack(a, b, len(pool), len(name), 0 if isdir else 1, FLAG_DUMP if not isdir and b and n.files[i][5] == 0 else 0); pool += name
        idx += pool; f.write(idx); f.seek(0); f.write(ri.HEAD.pack(ri.MAGIC, off, len(idx), len(ents))); f.flush(); os.fsync(f.fileno())
    os.replace(part, dst); stamp.write_text(want); return ents


def places(img):   # {path in the RomFS: (in the dump, offset, size)}
    import romfs_image as ri
    with open(img, 'rb') as f:
        _, ioff, isz, num = ri.HEAD.unpack(f.read(ri.HEAD.size)); f.seek(ioff); raw = f.read(isz)
    e = [ri.ENT.unpack_from(raw, i * ri.ENT.size) for i in range(num)]; pool = raw[num * ri.ENT.size:]; res, todo = {}, [(0, '')]
    while todo:
        i, path = todo.pop(); a, b, _, _, t, fl = e[i]
        if t: res[path] = (fl == FLAG_DUMP, a, b)
        else: todo += [(c, path + '/' + pool[e[c][2]:e[c][2] + e[c][3]].decode()) for c in range(a, a + b)]
    return res


# ---------------- The code ----------------
def sha(p):
    with open(p, 'rb') as f: return hashlib.file_digest(f, 'sha256').hexdigest()


def code(pn, n, k, img, dst, tick):
    from compression import zstd
    import nso
    lz4_module(); dst.mkdir(exist_ok=True); mods = json.loads((HERE / 'code/modules.json').read_text()); where = places(img)
    for j, m in enumerate(mods):
        f = dst / f'{m["name"]}.patched.bin'; tick(j / len(mods))
        if f.is_file() and f.stat().st_size == m['size'] and sha(f) == m['sha256']: continue
        if 'romfs' in m:
            dump, at, size = where[m['romfs']]
            if dump: raw = n.mm[at:at + size]
            else:
                with open(img, 'rb') as h: h.seek(at); raw = h.read(size)
        else:
            i = n.child(k.exefs, m['exefs'].encode())
            if i is None: raise Stop('This .nup has no game code in it.')
            raw = n.read(i)
        try: mem = bytes(nso.load(raw, m['name']).image)
        except nso.Error as e: raise Stop('The game\'s code in this file can\'t be read: it is damaged, or packed in a way this app doesn\'t know.') from e
        if hashlib.sha256(mem).hexdigest() != m['from']: raise Stop(f'The game\'s code in this file isn\'t the original {VERSION_NAME} one (a mod, or another version).')
        new = zstd.decompress((HERE / 'code' / f'{m["name"]}.zst').read_bytes(), zstd_dict=zstd.ZstdDict(mem, is_raw=True).as_prefix, options={zstd.DecompressionParameter.window_log_max: 28})
        if hashlib.sha256(new).hexdigest() != m['sha256']: raise Stop('Preparing the game\'s code went wrong. Try again.')
        t = f.with_suffix('.part'); t.write_bytes(new); os.replace(t, f)
    for f in (HERE / 'code').glob('*.tsv'): shutil.copyfile(f, dst / f.name)


# ---------------- The shaders ----------------
def rows():   # shaders.tsv: key, stage, the file in the RomFS, the record's offset, whether it is a zstd frame, then the control section's and the code's place in the record
    for ln in (HERE / 'shaders.tsv').read_text().splitlines():
        if ln and ln[0] != '#': k, st, f, at, z, co, cn, o, m = ln.split('\t'); yield k, st, f, int(at), z == '1', int(co), int(cn), int(o), int(m)


def worker(a):   # <dump's descriptor> <out dir> <libdmsh_xlate.so> <a folder of its own>: reads "first count" lines, answers "ok <count>" or "bad <key> <why>"
    fd, dst, lib, tmp = int(a[0]), Path(a[1]), a[2], Path(a[3])
    from compression import zstd
    import spv_android as sa, spv_build as sb
    fn = ctypes.CDLL(lib).dmsh_xlate_main; fn.argtypes = [ctypes.c_int, ctypes.POINTER(ctypes.c_char_p), ctypes.c_char_p]; fn.restype = ctypes.c_int
    facts = {}
    for ln in (HERE / 'shader_facts.tsv').read_text().splitlines():
        if ln and ln[0] != '#': key, v = ln.split('\t', 1); facts[key] = v
    img = dst / 'RomFS.img'; where = places(img); spv = dst / 'spv'; allrows = list(rows())
    exts = dict(ln.split('\t') for ln in (HERE / 'extents.tsv').read_text().splitlines()); slow = sa.cb_extents; now = [None]
    def cb_extents(ins, bindings, why=None):   # known from the build on a computer (make_prep.py): working them out here took five times as long as all the rest
        e = {int(b): int(n) for b, n in (x.split(':') for x in exts.get(now[0], '').split())}
        return {b: e[b] for b in bindings} if all(b in e for b in bindings) else slow(ins, bindings, why)
    sa.cb_extents = cb_extents
    dump = mmap.mmap(fd, 0, access=mmap.ACCESS_READ); side = open(img, 'rb'); say = sys.stdout
    def run(jobs, o):
        (tmp / 'job.json').write_text(json.dumps(jobs)); v = (ctypes.c_char_p * 2)(os.fsencode(tmp / 'job.json'), os.fsencode(o)); fn(2, v, os.fsencode(tmp / 'log.txt'))
    for line in sys.stdin:
        first, count = map(int, line.split()); shutil.rmtree(tmp, ignore_errors=True); o = tmp / 'out'; o.mkdir(parents=True); jobs = {}; rec = None
        for key, st, f, at, z, co, cn, co2, n in allrows[first:first + count]:
            if (spv / f'{key}.res.json').is_file(): continue
            if rec is None or rec[0] != (f, at):
                d, base, size = where[f]; end = min(size, at + SPAN)
                if d: b = dump[base + at:base + end]
                else: side.seek(base + at); b = side.read(end - at)
                if z: b = zstd.ZstdDecompressor().decompress(b)
                rec = ((f, at), b)
            ctl, body = rec[1][co:co + cn], rec[1][co2:co2 + n]
            if sb.key_of(ctl, body) != key: say.write(f'bad {key} other bytes\n'); say.flush(); continue
            j, why = sb.job(key, st, body, ctl, tmp, {key: json.loads(facts[key])} if key in facts else {})
            if j: jobs[key] = j
            else: say.write(f'bad {key} {why}\n')
        if jobs:
            run(list(jobs.values()), o); again = []
            for key, j in jobs.items():   # spv_build.py int_input_jobs: a vertex shader's inputs it only uses as integers, translated once more knowing that
                if j['stage'] == 'vs' and (o / f'{key}.spv').is_file():
                    more = {l: t for l, t in sb.int_inputs_of(o / f'{key}.spv').items() if l not in j['attr']}
                    if more: j['attr'].update(more); again.append(j)
            if again: run(again, o)
            for key in jobs:
                now[0] = key; _, lines = sa.post(o, spv, key)
                if not (spv / f'{key}.res.json').is_file(): say.write(f'bad {key} {" ".join(lines)[:200]!r}\n')
        say.write(f'ok {count}\n'); say.flush()
    shutil.rmtree(tmp, ignore_errors=True)


def me(*a): return [sys.executable, str(HERE / 'warp_prep.py'), *map(str, a)]


def shaders(fd, dst, lib, procs, tick, watch):
    (dst / 'spv').mkdir(exist_ok=True); have = {f[:-9] for f in os.listdir(dst / 'spv') if f.endswith('.res.json')}; rs = list(rows()); keys = [r[0] for r in rs]; total = len(keys)
    work = [0]   # up to each shader, the bytes before it, and some for the shader itself: what the time goes by, as the small ones come first
    for r in rs: work.append(work[-1] + r[6] + r[8] + 4000)
    todo = [(i, min(BATCH, total - i)) for i in range(0, total, BATCH) if not all(k in have for k in keys[i:i + BATCH])]; did = [total - sum(c for _, c in todo)]; left = [sum(work[i + c] - work[i] for i, c in todo)]; tries, bad, lock, err, dead = {}, [], threading.Lock(), [], [0]
    alive = []; tmp = Path(os.environ.get('TMPDIR') or dst) / 'prepare'
    def one(w):
        p = None
        try:
            while not err:
                with lock:
                    if not todo: break
                    b = todo.pop(0)
                if p is None or p.poll() is not None:
                    p = subprocess.Popen(me('worker', fd, dst, lib, tmp / str(w)), stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=open(dst / f'worker{w}.txt', 'ab'), pass_fds=(fd,), text=True); alive.append(p)
                try: p.stdin.write(f'{b[0]} {b[1]}\n'); p.stdin.flush()
                except OSError: pass
                ok = False
                for ln in p.stdout:
                    if ln.startswith('ok '): ok = True; break
                    if ln.startswith('bad '): bad.append(ln[4:].strip())
                if ok:
                    with lock: did[0] += b[1]; dead[0] = 0; left[0] -= work[b[0] + b[1]] - work[b[0]]
                    continue
                p.kill(); p.wait(); p = None   # Android stopped it (memory), or a shader did: again, then one by one
                with lock:
                    dead[0] += 1
                    if dead[0] >= 25: raise RuntimeError('the shader converter does not start')
                    tries[b] = tries.get(b, 0) + 1
                    if tries[b] < 3: todo.append(b)
                    elif b[1] > 1: todo.extend((b[0] + i, 1) for i in range(b[1]))
                    else: bad.append(f'{keys[b[0]]} stopped the translator'); did[0] += 1
        except Exception as e: err.append(e); traceback.print_exc()
        finally:
            if p and p.poll() is None: p.stdin.close(); p.wait()
    ts = [threading.Thread(target=one, args=(w,)) for w in range(procs)]; t0, w0 = time.monotonic(), left[0]
    for t in ts: t.start()
    try:
        while any(t.is_alive() for t in ts):
            time.sleep(.5); watch(); tick(did[0], total, (time.monotonic() - t0) / (w0 - left[0]) * left[0] if time.monotonic() - t0 > 30 and left[0] < w0 else None)
    except BaseException:
        err.append(1)
        for p in alive: p.kill()
        raise
    if err: raise err[0]
    shutil.rmtree(tmp, ignore_errors=True)
    if bad:
        (dst / 'bad.txt').write_text('\n'.join(bad)); print('\n'.join(bad[:20]), file=sys.stderr)
        full = shutil.disk_usage(dst).free < 100 << 20
        raise Stop('This device ran out of room. Free some and press Prepare again: it goes on where it stopped.' if full else f'{len(bad)} of the game\'s shaders could not be prepared. Press Prepare again to retry them.')


def check(a):   # <dump's descriptor> <RomFS.img>: the files that stay in the dump, against their SHA-256 (the unpacked ones were checked as they were read)
    os.nice(5); pn, n, k, base, d = find_game(int(a[0])); view = memoryview(n.mm)
    for e in pn.entries(n, d):
        if e[2]: continue
        name, size, want, at, _, codec = n.files[e[1]]
        if codec or not size: continue
        h = hashlib.sha256()
        for p in range(at, at + size, 8 << 20): h.update(view[p:min(p + (8 << 20), at + size)])
        if h.digest() != want: print('damaged:', name.decode(errors='replace'), file=sys.stderr); os._exit(3)
    os._exit(0)


def prepare(a):
    fd, dst, lib, procs = int(a[0]), Path(a[1]), a[2], max(1, int(a[3])); dst.mkdir(parents=True, exist_ok=True); parent = os.getppid()
    def say(k, s): out(k=int(k), say=s)
    say(0, 'Looking at the game file…'); pn, n, k, base, d = find_game(fd)
    img = dst / 'RomFS.img'; image(pn, n, d, img, lambda x: say(5 + 25 * x, 'Unpacking the game\'s data…'))
    say(30, 'Preparing the game\'s code…'); code(pn, n, k, img, dst / 'code', lambda x: say(30 + 20 * x, 'Preparing the game\'s code…'))
    ck = subprocess.Popen(me('check', fd, img), pass_fds=(fd,)); state = {'ck': None}
    def watch():
        if os.getppid() != parent: raise SystemExit(4)   # the app is gone
        if state['ck'] is None and (r := ck.poll()) is not None:
            state['ck'] = r
            if r == 3: raise Stop('The game file is damaged: its data doesn\'t match its checksums. Copy it to this device again.')
    def tick(did, total, left):
        s = f'Preparing the shaders: {did:,} of {total:,}'
        if left is not None: s += f'\nAbout {max(1, round(left / 60))} min left'
        say(50 + 930 * did / total, s)
    try:
        need = sum(1 for _ in rows()) - (sum(f.endswith('.res.json') for f in os.listdir(dst / 'spv')) if (dst / 'spv').is_dir() else 0)
        want = need * 400000 + (100 << 20); free = shutil.disk_usage(dst).free
        if free < want: raise Stop(f'Not enough room: this needs {want / 2**30:.1f} GB more, and {free / 2**30:.1f} GB is free.')
        shaders(fd, dst, lib, procs, tick, watch)
        while state['ck'] is None: say(985, 'Checking the game file…'); time.sleep(1); watch()
    except BaseException: ck.kill(); raise
    say(995, 'Finishing…'); shutil.copytree(HERE / 'font', dst / 'font', dirs_exist_ok=True); shutil.copyfile(HERE / 'cs_keys.txt', dst / 'cs_keys.txt')
    pn.control(k, dst, base if base is not None else pn.app_package(n))
    (dst / 'game.json').write_text(json.dumps({'title_id': f'{TITLE:016X}', 'name': 'Kirby Air Riders', 'version': f'v{VERSION}', 'romfs_bytes': img.stat().st_size, 'dump_bytes': len(n.mm)}))
    for f in [*dst.glob('worker*.txt'), dst / 'RomFS.img.for', dst / 'bad.txt']: f.unlink(missing_ok=True)
    out(k=1000, say='Done', done=True)


if __name__ == '__main__':
    try: {'prepare': prepare, 'worker': worker, 'check': check}[sys.argv[1]](sys.argv[2:])
    except Stop as e: out(error=str(e)); sys.exit(2)
    except OSError as e:
        traceback.print_exc(); out(error='This device ran out of room. Free some and press Prepare again: it goes on where it stopped.' if e.errno == 28 else f'Preparing stopped: {e.strerror or e}. Press Prepare again: it goes on where it stopped.'); sys.exit(1)
    except Exception as e: traceback.print_exc(); out(error=f'Preparing stopped: {type(e).__name__}: {str(e)[:200]}. Press Prepare again: it goes on where it stopped.'); sys.exit(1)
