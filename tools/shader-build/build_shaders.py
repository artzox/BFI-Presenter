#!/usr/bin/env python3
# dx/bfi_shaders.bin for the add-on: its shaders, compiled here instead of at a game's first start. Kept until their source changes.
#   python3 tools/shader-build/build_shaders.py      (D3DCOMPILER = a copy of Microsoft's d3dcompiler_47.dll; Wine outside Windows)
import os, re, shutil, struct, subprocess, sys, tempfile
R = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..')); OUT = R + '/dx/bfi_shaders.bin'
rd = lambda p: open(R + '/dx/' + p, encoding='utf-8', newline='').read().replace('\r\n', '\n')
src, warp = rd('bfi_presenter.cpp'), rd('bfi_warp.h')
def lit(t, name):                                 # the raw string literal(s) of `static const char name[] = R"HLSL(...`
    t = t[t.index('static const char %s[] =' % name):]; return ''.join(re.findall(r'R"HLSL\((.*?)\)HLSL"', t[:re.search(r'\)HLSL"\s*;', t).end()], re.S))
def names(n): return re.findall(r'"([^"]+)"', re.sub(r'//[^\n]*', '', src[src.index('kSh%s[]' % n):].split('};', 1)[0]))
S = {'k': lit(src, 'kShader'), 'w': lit(warp, 'kWarpShader'), 'i': lit(src, 'kIpShader')}; E, T = names('Entry'), names('Target')
n = int(re.search(r'kShN = (\d+);', src)[1]); assert len(E) == len(T) == n, (len(E), len(T), n)
key = 1469598103934665603                          # ShaderKey() in bfi_presenter.cpp
for b in b''.join([S['k'].encode(), S['w'].encode(), S['i'].encode(), struct.pack('<I', 1 << 15)] + [x.encode() for p in zip(E, T) for x in p]): key = (key ^ b) * 1099511628211 & (1 << 64) - 1
try:
    with open(OUT, 'rb') as f: h = f.read(16)
    if h == b'BFISH001' + struct.pack('<Q', key): print('shaders: up to date'); sys.exit(0)
except OSError: pass
if os.path.exists(OUT): os.remove(OUT)
dll = os.environ.get('D3DCOMPILER'); wine = [] if os.name == 'nt' else [shutil.which('wine')]
if wine == [None] or (wine and not (dll and os.path.exists(dll))): print("shaders: no Wine or D3DCOMPILER -- the add-on will compile them at a game's first start"); sys.exit(0)
with tempfile.TemporaryDirectory() as d:
    for k in S: open('%s/%s.hlsl' % (d, k), 'w', encoding='utf-8', newline='').write(S[k])
    open(d + '/list', 'w').write('key %016x\n' % key + ''.join('%s.hlsl %s %s\n' % ('w' if e.startswith('PSWarp') else 'i' if e.startswith('CSIp') else 'k', e, t) for e, t in zip(E, T)))
    subprocess.run(['x86_64-w64-mingw32-g++', '-O2', '-std=c++17', '-static', '-w', os.path.dirname(os.path.abspath(__file__)) + '/build_shaders.cpp', '-o', d + '/b.exe'], check=True)
    if dll: shutil.copy(dll, d + '/d3dcompiler_47.dll')
    env = None if os.name == 'nt' else {k: os.environ[k] for k in ('HOME', 'PATH') if k in os.environ} | dict(WINEDEBUG='-all', WINEDLLOVERRIDES='d3dcompiler_47=n')   # (a clean one: something set here can stop Wine)
    r = subprocess.run(wine + ['./b.exe', 'list', 'out.bin'], cwd=d, env=env, capture_output=True, text=True); print('shaders:', r.stdout.strip())
    if r.returncode or not os.path.exists(d + '/out.bin'): sys.exit('shaders failed: ' + r.stderr[-300:])
    # one constant buffer each: the presenter's root signature has no more, and a driver refuses the pipeline then (1.0.80 t61: frame warp gone)
    b = open(d + '/out.bin', 'rb').read(); q = 16
    for e in E:
        m = struct.unpack_from('<I', b, q)[0]; x = b[q + 4:q + 4 + m]; q += 4 + m
        if not m: sys.exit('shaders failed: ' + e + ' did not compile')
        for a in struct.unpack_from('<%dI' % struct.unpack_from('<I', x, 28)[0], x, 32):
            if x[a:a + 4] == b'RDEF' and (c := struct.unpack_from('<I', x, a + 8)[0]) > 1: sys.exit('shaders failed: %s has %d constant buffers' % (e, c))
    shutil.copy(d + '/out.bin', OUT)
