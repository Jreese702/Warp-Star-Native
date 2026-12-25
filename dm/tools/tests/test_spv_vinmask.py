"""spv_vinmask (dm/android/spv_vinmask.h) against an independent reading of spirv-dis output, on a game's vertex shaders: the components it finds read must be exactly
the reference's. Usage: test_spv_vinmask.py <spv dir> (a game build's spv/). Needs the Android NDK (ANDROID_NDK or the default SDK path)."""
import ctypes, os, re, subprocess, sys, tempfile, random
from pathlib import Path
from concurrent.futures import ThreadPoolExecutor
NDK=Path(os.environ.get('ANDROID_NDK') or str(Path.home()/'AppData/Local/Android/Sdk/ndk/27.2.12479018')); B=NDK/'toolchains/llvm/prebuilt/windows-x86_64/bin'
SPV=Path(sys.argv[1]) if len(sys.argv) > 1 else sys.exit(__doc__); DIS=str(NDK/'shader-tools/windows-x86_64/spirv-dis.exe')
tmp=Path(tempfile.mkdtemp()); c=tmp/'t.c'; (tmp/'inc').mkdir(); (tmp/'inc/string.h').write_text('void *memset(void *, int, __SIZE_TYPE__);\n')
REPO=Path(__file__).resolve().parents[3]
c.write_text('int _fltused=0;\nvoid *memset(void *d,int v,__SIZE_TYPE__ n){char*a=d;while(n--)*a++=(char)v;return d;}\n#include "spv_vinmask.h"\n__declspec(dllexport) void vm(const uint32_t *w, size_t n, uint8_t *m){ spv_vinmask(w,n,m); }\n')
r=subprocess.run([str(B/'clang.exe'),'--target=x86_64-pc-windows-msvc','-ffreestanding','-nostdlib','-O2','-Wall','-Werror','-I',str(REPO/'dm/android'),'-I',str(tmp/'inc'),'-c',str(c),'-o',str(tmp/'t.obj')],capture_output=True,text=True)
if r.returncode: sys.exit(r.stderr)
r=subprocess.run([str(B/'ld.lld.exe'),'-flavor','link','-dll','-noentry','-out:'+str(tmp/'t.dll'),str(tmp/'t.obj')],capture_output=True,text=True,env=dict(os.environ,MSYS_NO_PATHCONV='1'))
if r.returncode: sys.exit(r.stdout+r.stderr)
L=ctypes.CDLL(str(tmp/'t.dll'))
def ref(t):   # independent: from the disassembly
    loc={}; bi=set(re.findall(r'OpDecorate (%\S+) BuiltIn',t))
    for v,l in re.findall(r'OpDecorate (%\S+) Location (\d+)\n',t): loc[v]=int(l)
    inp={v for v in re.findall(r'(%\S+) = OpVariable %\S+ Input',t)}
    consts=dict(re.findall(r'(%\S+) = OpConstant %\S+ (-?\d+)\n',t))
    m=[0]*16
    for v,l in loc.items():
        if v not in inp or v in bi or l>15: continue
        for line in t.splitlines():
            toks=line.split()
            if v not in toks or 'OpDecorate' in line or 'OpName' in line or 'OpEntryPoint' in line or ('OpVariable' in line and toks[0]==v): continue
            ac=re.match(r'\s*\S+ = Op(InBounds)?AccessChain %\S+ (\S+) (\S+)',line)
            if ac and ac.group(2)==v and toks.count(v)==1:
                k=consts.get(ac.group(3)); m[l]|= (1<<int(k)) if k is not None and 0<=int(k)<=3 else 0xf
            else: m[l]=0xf
    return m
def one(p):
    t=subprocess.run([DIS,str(p)],capture_output=True,text=True).stdout
    if 'OpEntryPoint Vertex' not in t: return None
    b=p.read_bytes(); w=(ctypes.c_uint32*(len(b)//4)).from_buffer_copy(b); out=(ctypes.c_uint8*16)()
    L.vm(w,len(b)//4,out); return p.stem, list(out), ref(t)
files=[p for p in SPV.iterdir() if p.suffix=='.spv' and p.stem.count('.')==0]
random.seed(3); files=random.sample(files,min(2500,len(files)))
with ThreadPoolExecutor(16) as ex: rows=[r for r in ex.map(one,files) if r]
bad=[r for r in rows if any(c & ~a for a,c in zip(r[1],r[2]))]   # the scanner missed a component the reference reads
lo=[r for r in rows if r[1]!=r[2] and r not in bad]; print('more cautious than the reference',len(lo)); [print(' CAUT',b[0],b[1],b[2]) for b in lo[:3]]
print('vertex shaders',len(rows),'mismatches',len(bad)); [print(' BAD',b[0],b[1],b[2]) for b in bad[:5]]
part=sum(any(0<m<0xf for m in r[1]) for r in rows); print('with a partly read input',part)
sys.exit(1 if bad else 0)
