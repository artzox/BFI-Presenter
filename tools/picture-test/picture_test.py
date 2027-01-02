#!/usr/bin/env python3
# Moves frames with BFI Presenter's own shaders and compares them with the exact picture of that moment (see README.md).
import json, os, re, struct, subprocess, sys, numpy as np
from scipy.ndimage import binary_dilation, gaussian_filter
import scenes as S
from scenes import W, H
HERE = os.path.dirname(os.path.abspath(__file__)); ROOT = os.path.join(HERE, '..', '..'); T = os.environ.get('PT_TMP', '/tmp/picture-test'); os.makedirs(T, exist_ok=True)
def sh(*a): 
    r = subprocess.run(a, capture_output=True, text=True)
    if r.returncode: sys.exit(' '.join(a) + '\n' + r.stdout + r.stderr)
def build():
    rd = lambda p: open(os.path.join(ROOT, p), encoding='utf-8').read()
    cut = lambda s, n: s[s.index('static const char %s[] = R"HLSL(' % n):].split('R"HLSL(', 1)[1].split(')HLSL"', 1)[0]
    main = rd('dx/bfi_presenter.cpp'); PASS[0] = 'PSIpPick' in main; CLEAN[0] = 'PSIpClean' in main; SOFT[0] = 'PSIpSoft' in main; NEAR[0] = 'PSIpNear' in main
    # (one target per pass here: the two averages one after the other)
    open(T + '/main.hlsl', 'w').write(cut(main, 'kShader') + (''.join('\nfloat4 PSSoft%s(float4 pos : SV_Position) : SV_Target { return PSIpSoft(pos).%s; }\n' % (x, x.lower()) for x in 'AB') if SOFT[0] else '')); open(T + '/warp.hlsl', 'w').write(cut(rd('dx/bfi_warp.h'), 'kWarpShader'))
    for f, e in (('main', 'PSMain'),) + ((('main', 'PSIpPick'),) if 'PSIpPick' in main else ()) + ((('main', 'PSIpClean'),) if 'PSIpClean' in main else ()) + ((('main', 'PSSoftA'), ('main', 'PSSoftB')) if SOFT[0] else ()) + ((('main', 'PSIpNear'),) if NEAR[0] else ()) + (('warp', 'PSWarpGame'), ('warp', 'PSWarpHud'), ('warp', 'PSWarpHudLayer'), ('warp', 'PSWarpShade')):
        sh('glslangValidator', '-D', '-V', '-S', 'frag', '-e', e, '--source-entrypoint', e, '--hlsl-offsets', '--stb', 'frag', '0', '--ssb', 'frag', '100', '--scb', 'frag', '200', T + '/%s.hlsl' % f, '-o', T + '/%s.spv' % e)
    open(T + '/v.vert', 'w').write('#version 450\nvoid main(){vec2 u=vec2((gl_VertexIndex<<1)&2,gl_VertexIndex&2);gl_Position=vec4(u*2.0-1.0,0,1);}'); sh('glslangValidator', '-V', T + '/v.vert', '-o', T + '/v.spv')
    vs = os.path.join(ROOT, 'vulkan/shaders'); sh('glslangValidator', '-V', vs + '/gameflow.comp', '-o', T + '/gameflow.spv'); sh('glslangValidator', '-V', vs + '/shademap.comp', '-o', T + '/shademap.spv'); PASS_VK[0] = os.path.exists(vs + '/ippick.comp') and not sh('glslangValidator', '-V', vs + '/ippick.comp', '-o', T + '/ippick.spv'); NEARV = os.path.exists(vs + '/ipnear.comp') and not sh('glslangValidator', '-V', vs + '/ipnear.comp', '-o', T + '/ipnear.spv'); NEAR.append(NEARV); SOFT[1] = os.path.exists(vs + '/ipsoft.comp') and not sh('glslangValidator', '-V', vs + '/ipsoft.comp', '-o', T + '/ipsoft.spv'); CLEAN[1] = os.path.exists(vs + '/ipclean.comp') and not sh('glslangValidator', '-V', vs + '/ipclean.comp', '-o', T + '/ipclean.spv'); sh('glslangValidator', '-V', '-DOUT_FMT=rgba8', vs + '/bfi.comp', '-o', T + '/bfi.spv')
    sh('g++', '-O2', '-std=c++17', '-w', '-I', os.path.join(ROOT, 'third_party/vulkan-headers'), HERE + '/runner.cpp', '-o', T + '/runner', '-ldl')
job = []; cnt = [0]
def put(a):
    a = np.asarray(a, np.float32); a = a[..., None] if a.ndim == 2 else a
    if a.shape[-1] < 4: a = np.concatenate([a, np.zeros(a.shape[:2] + (4 - a.shape[-1],), np.float32)], -1)
    cnt[0] += 1; n = '%s/i%d.f32' % (T, cnt[0]); a.tofile(n); return (n, a.shape[1], a.shape[0])
def new(w, h): cnt[0] += 1; return ('%s/o%d.f32' % (T, cnt[0]), w, h)
def blob(fmt, v): cnt[0] += 1; n = '%s/c%d.bin' % (T, cnt[0]); open(n, 'wb').write(struct.pack('<' + fmt, *v)); return n
def get(o): return np.fromfile(o[0], np.float32).reshape(o[2], o[1], 4)
ZERO = None
SMALL = '--small-layer' in sys.argv   # 1.0.80 t14: the one-channel HUD layer where the presenter uses it (kinds 4, 5); with --keep / --against: the same picture as the full one
BOTH = '--both' in sys.argv     # 1.0.80 t15: interpolation from both frames
PASS = [False]  # 1.0.80 t18: the search in a pass of its own
PASS_VK = [False]                 # the same in the Vulkan layer (1.0.80 t28)
CLEAN = [False, False]                        # the search's answer tidied up in a pass of its own (1.0.80 t43)
SOFT = [False, False]                         # the frames' averages for the search made beforehand (1.0.80 t61)
NEAR = [False]                                # the nearest things around, for the search (1.0.80 t65)
KEEP = [False]   # Keep shadows with the object: off as in the presenter, on for the tests that ask for it
MH = min(270, H // 2); MW = (W * MH + H // 2) // H
FULL = [float(W), float(H), 0.0, 0.0]; HALF = [W / 2.0, H / 2.0, 0.0, 0.0]
def dx_pass(entry, w, h, consts, reg, texs, nout, lo, fmt='rgba16f'):   # the formats the presenter makes them in
    job.append('pass %s/%s.spv %s frag %d %d' % (T, entry, entry, w, h)); job.append('ubo %d %s' % (200 + reg, consts)); job.append('samp 0 100')
    for b in range(lo[0], lo[1]):
        t = texs.get(b, ZERO); job.append('tex 0 %d %s %d %d' % (b, *t))
    o = [new(w, h) for _ in range(nout)]
    for k, x in enumerate(o): job.append('out %d %s %s' % (k, x[0], fmt))
    job.append('run'); return o
class DX:
    name = 'DX'; small = False
    @staticmethod
    def flow(f, contact=True, scale=1.0, mask=None, interp=False, per=1.0):   # interpolation: the vectors as they are (no 8388608); per: shown frames per rendered one
        fl = 1 | 2 | int(round(f.dil * 2)) << 16 | (2097152 if contact else 0) | (0 if interp else 8388608); m = {5: f.mv, 6: f.depth, 11: f.mvp}
        def g(flags, thr=0.04, mode=0, kind=0.0): return blob('4f4f4ffI2f4ffIff4f4f4f', [2 / W, 2 / H, scale, scale] + HALF + HALF + [1e9, flags, per, 1.0 if not flags & 8388608 else 2.0] + FULL + [thr, mode, 1.0, kind] + FULL + [0.0] * 4 + [1, 1, 0, 0])
        lay = None
        if mask: 
            ma, lay = mask
            if lay: fl |= lay[2] & 134217728
            if ma: hm = dx_pass('PSWarpHud', W // 2, H // 2, g(fl, *ma[2:]), 1, {8: ma[0], 9: ma[1], 10: f.ones, 7: f.zero, **m}, 2, (5, 13)); m[7] = hm[f.maskout]; fl |= 4
        o = dx_pass('PSWarpGame', W // 2, H // 2, g(fl), 1, m, 1, (5, 13))[0]
        if lay: kind, tx, extra, thr = lay; small = SMALL and kind in (4, 5); DX.small = small; lay = dx_pass('PSWarpHudLayer', W, H, g(fl | extra, thr, 0, float(kind + (10 if small else 0))), 1, tx, 1, (5, 13))[0]
        return o, lay
    @staticmethod
    def show(f, flow, warp, interp=False, contact=True, layer=None, lin=False, out=0, lag=None):   # lag: with frame generation, shown frames behind its vectors' frame
        fl = 8192 | (0 if lag is None else 2048) | (2097152 if layer else 0) | (262144 if interp else 0) | (1024 if lin else 0)
        c = blob('4I4fI8f2f2fI3f2fI2f2f4f4f', [out, 0, 2, 2, .5, 0, .75, 1, fl] + [0.0] * 8 + [1, 1, 0, 0, 0, 0, 0, 0, warp, 1.0, 1, 0, 0, lag or 0.0, 0.0 if interp else 1.0, 0, 0, 0, 0, 0, 1.0, (128.0 if layer and DX.small else 0.0) + (256.0 if interp and BOTH else 0.0) + (4.0 if contact else 0.0) + (0 if not KEEP[0] else 16), 0])
        t = {0: f.cur, 2: f.cur, 3: flow, 4: f.prev, 5: f.cur, 6: f.prev}
        if layer: t[14] = layer
        if interp and BOTH: t[13] = f.oldflow
        if interp and BOTH and PASS[0] and SOFT[0]:
            for r, e in ((11, 'PSSoftA'), (12, 'PSSoftB')): t[r] = dx_pass(e, W // 2, H // 2, c, 0, {k: t[k] for k in (0, 5, 6)}, 1, (0, 17), 'rgb10a2')[0]
        if interp and BOTH and NEAR[0]: t[2] = dx_pass('PSIpNear', (flow[1] + 7) // 8 * 2, (flow[2] + 7) // 8, c, 0, {3: flow, 13: t[13]}, 1, (0, 17))[0]
        if interp and BOTH and PASS[0]: t[13] = dx_pass('PSIpPick', flow[1], flow[2], c, 0, t, 1, (0, 17))[0]
        if interp and BOTH and PASS[0] and CLEAN[0]: t[13] = dx_pass('PSIpClean', flow[1], flow[2], c, 0, {0: f.cur, 13: t[13]}, 1, (0, 17))[0]
        t[2] = f.cur
        if KEEP[0]: t[16] = dx_pass('PSWarpShade', MW, MH, blob('4fI', [1 / MW, 1 / MH, 1 / W, 1 / H, (2 if layer else 0) | 256 << 8]), 0, {0: f.cur, 1: flow, 2: f.prev, **({14: layer} if layer else {})}, 1, (0, 15))[0]
        return dx_pass('PSMain', W, H, c, 0, t, 1, (0, 17), 'rgba32f')[0]
class VK:
    name = 'Vulkan'
    @staticmethod
    def flow(f, contact=True, scale=1.0, mask=None, interp=False):
        fl = 1 | 2 | int(round(f.dil * 2)) << 4 | (2048 if contact else 0) | (0 if interp else 8192) | (512 | mask[2] if mask else 0)
        p = blob('4f4f4fI5f', [2 / W, 2 / H, scale, scale] + HALF + HALF + [fl, 1e9, 1, 1, 1, 0]); job.append('pass %s/gameflow.spv main comp %d %d' % (T, W // 2, H // 2)); job.append('push ' + p)
        for b, t in ((0, f.mv), (1, f.depth), (3, f.mvp), (4, mask[0] if mask else ZERO), (5, mask[1] if mask else ZERO)): job.append('csamp 0 %d %s %d %d near' % (b, *t))
        o = new(W // 2, H // 2); job.append('out 2 %s rgba16f' % o[0]); job.append('run'); return o, None
    @staticmethod
    def show(f, flow, warp, interp=False, contact=True, layer=None, lin=False, out=0):
        fl = 8192 | (65536 if interp else 2048 | 64 << 24); sm = ZERO
        if KEEP[0]:
            job.append('pass %s/shademap.spv main comp %d %d' % (T, MW, MH)); job.append('push ' + blob('4fI', [1 / MW, 1 / MH, 1 / W, 1 / H, 256 << 8]))
            for b, x in enumerate((f.cur, flow, f.prev)): job.append('csamp 0 %d %s %d %d lin' % (b, *x))
            sm = new(MW, MH); job.append('out 3 %s rgba16f' % sm[0]); job.append('run')
        pick = ZERO; both = interp and BOTH and PASS_VK[0]
        if both:
            soft = []
            if SOFT[1]:
                job.append('pass %s/ipsoft.spv main comp %d %d' % (T, W // 2, H // 2)); job.append('push ' + blob('fI2I', [warp, 0, 0, 0]))
                for b, x in ((0, f.cur), (2, f.prev)): job.append('csamp 0 %d %s %d %d lin' % (b, *x))
                soft = [new(W // 2, H // 2), new(W // 2, H // 2)]; job.append('out 7 %s rgba16f' % soft[0][0]); job.append('out 8 %s rgba16f' % soft[1][0]); job.append('run')
            if NEAR[-1] and len(NEAR) > 1:
                nr = new((W // 2 + 7) // 8 * 2, (H // 2 + 7) // 8); job.append('pass %s/ipnear.spv main comp %d %d' % (T, *nr[1:])); job.append('push ' + blob('fI2I', [warp, 0, 0, 0]))
                for b, x in ((1, flow), (3, f.oldflow)): job.append('csamp 0 %d %s %d %d lin' % (b, *x))
                job.append('out 10 %s rgba16f' % nr[0]); job.append('run')
            job.append('pass %s/ippick.spv main comp %d %d' % (T, W // 2, H // 2)); job.append('push ' + blob('fI2I', [warp, 4 if contact else 0, 0, 0]))
            for b, x in enumerate((f.cur, flow, f.prev, f.oldflow)): job.append('csamp 0 %d %s %d %d lin' % (b, *x))
            if NEAR[-1] and len(NEAR) > 1: job.append('csamp 0 9 %s %d %d lin' % nr)
            for b, x in enumerate(soft): job.append('csamp 0 %d %s %d %d lin' % (b + 5, *x))
            pick = new(W // 2, H // 2); job.append('out 4 %s rgba16f' % pick[0]); job.append('run')
            if CLEAN[1]:
                job.append('pass %s/ipclean.spv main comp %d %d' % (T, W // 2, H // 2)); job.append('push ' + blob('fI2f', [warp, 0, W, H])); job.append('csamp 0 0 %s %d %d lin' % pick)
                pick = new(W // 2, H // 2); job.append('out 4 %s rgba16f' % pick[0]); job.append('run')
        p = blob('4I4fI7fIf2fI3ffI4f2I', [0, 0, 2, 2, .5, 0, .75, 1, fl] + [0.0] * 7 + [0, 0.0, 0, 0, 0, 0, 0, 0, warp, 1 | (2048 if contact else 0) | (0 if not KEEP[0] else 8192) | (16384 if both else 0), 1.0, 0, 0, 0, 0, 0]); job.append('pass %s/bfi.spv main comp %d %d' % (T, W, H)); job.append('push ' + p)
        for s, b, t, m in ((0, 0, f.cur, 'near'), (1, 0, f.cur, 'near'), (2, 0, ZERO, 'lin'), (2, 1, f.prev, 'lin'), (2, 2, f.cur, 'lin'), (2, 3, flow, 'near'), (2, 4, f.cur, 'lin'), (2, 5, f.prev, 'lin'), (2, 6, pick, 'near'), (2, 7, ZERO, 'near'), (2, 8, ZERO, 'lin'), (2, 9, sm, 'lin')): job.append('csamp %d %d %s %d %d %s' % (s, b, *t, m))
        o = new(W, H); job.append('out 1 %s rgba8' % o[0]); job.append('out 2 %s.apl r32f' % o[0]); job.append('run'); return o

class Frame: pass
q8 = lambda a: np.round(np.clip(a, 0, 1) * 255) / 255
q10 = lambda a: np.round(np.clip(a, 0, 1) * 1023) / 1023
def srgb2lin(c): return np.where(c <= 0.04045, c / 12.92, ((c + 0.055) / 1.055) ** 2.4)
def pq(l):              # linear, 1 = 80 nits
    p = np.clip(l * 80 / 10000, 0, 1) ** 0.1593017578125; return ((0.8359375 + 18.8515625 * p) / (1 + 18.6875 * p)) ** 78.84375
def rgba(c, a=1.0): return np.concatenate([c, np.broadcast_to(np.asarray(a, float)[..., None] if np.ndim(a) else np.full(c.shape[:2] + (1,), a), c.shape[:2] + (1,))], -1)

# How a game draws its HUD and what the presenter gets of it. shown(scene) = what is on screen; hud(...) = the mask's and the layer's inputs.
hc, ha, hglow = S.hud()
blend = lambda s: np.clip(hc + (1 - ha[..., None]) * s + hglow, 0, 1)
curve = lambda s: np.clip(s, 0, 1) ** 0.85                                     # the game's last pass (or ReShade) changing the whole picture
hdr = lambda s: q10(pq(srgb2lin(s) * 3.0))
class Pair:                                                                     # the frame copied before and after its HUD (God of War, Hellraiser)
    def __init__(s, name, last=lambda x: x, enc=q8): s.name, s.last, s.enc = name, last, enc
    def shown(s, sc): return s.enc(s.last(blend(sc)))
    def dx(s, f, sc): b, a = put(rgba(s.enc(sc))), put(rgba(s.enc(blend(sc)))); return ((a, b, 0.04, 4), (3, {8: a, 9: b, 12: f.cur, 10: ZERO}, 0, 0.04))
    def vk(s, f, sc): return put(rgba(s.enc(blend(sc)))), put(rgba(s.enc(sc))), 0
class NoCapture(Pair):                                                          # nothing found: only what stands still is held (for scale)
    def dx(s, f, sc): return None
    def vk(s, f, sc): return None
class Texture:                                                                  # a HUD texture of its own (Unreal, Witcher 3), laid over the scene
    name = 'texture'; shown = staticmethod(lambda sc: q8(blend(sc)))
    def dx(s, f, sc): u = put(q8(rgba(hc + hglow, ha))); return (None, (4, {8: f.cur, 9: u, 12: f.cur}, 0, 0.04))
    def vk(s, f, sc): return put(q8(rgba(hc + hglow, ha))), ZERO, 1024
class TextureScene(Texture):                                                    # and the scene copied right before it (Directive 8020)
    name = 'texture+scene'
    def dx(s, f, sc):
        u = q8(rgba(hc + hglow, ha)); return (None, (6, {8: put(u), 9: put(rgba(q8(sc))), 10: put(u[..., 3:]), 11: put(u[..., [1, 0]]), 12: f.cur}, 16777216, 0.04))
    vk = None
class Buffers(Texture):                                                         # handed over for frame generation (Streamline)
    name = 'buffers'
    def dx(s, f, sc): return (None, (1, {8: f.cur, 12: put(q8(rgba(hc, ha))), 10: ZERO, 11: ZERO}, 0, 0.04))
    vk = None
# A soft dark rim over the whole screen, in the same texture under the HUD (Oblivion while sneaking): the scene under it still has to move.
rx, ry = np.meshgrid((np.arange(W) + .5) / W * 2 - 1, (np.arange(H) + .5) / H * 2 - 1); rim = np.clip((np.hypot(rx, ry) - 0.45) / 0.95, 0, 1) ** 1.5 * 0.85
ra = 1 - (1 - ha) * (1 - rim); rimmed = lambda s: np.clip(hc + (1 - ra[..., None]) * s + hglow, 0, 1)
class TextureRim(Texture):
    name = 'texture, dark rim'; shown = staticmethod(lambda sc: q8(rimmed(sc)))
    def dx(s, f, sc): u = put(q8(rgba(hc + hglow, ra))); return (None, (4, {8: f.cur, 9: u, 12: f.cur}, 0, 0.04))
    vk = None
class TextureSceneRimHdr(Texture):                                               # the same in HDR10: darkened in linear light, then coded
    name = 'texture+scene, dark rim HDR10'; out = 2
    lit = staticmethod(lambda sc: np.clip((1 - ra[..., None]) * srgb2lin(sc) + srgb2lin(hc + hglow), 0, 1) * 3.0); shown = staticmethod(lambda sc: q10(pq(TextureSceneRimHdr.lit(sc))))
    def dx(s, f, sc):
        u = q8(rgba(hc + hglow, ra)); return (None, (6, {8: put(u), 9: put(rgba(hdr(sc))), 10: put(u[..., 3:]), 11: put(u[..., [1, 0]]), 12: f.cur}, 16777216 | 134217728, 0.04))
    vk = None
class TextureSceneRimHdrMask(TextureSceneRimHdr):                                # and with the HUD mask beside the layer, from the same scene copy (Oblivion)
    name = 'texture+scene, dark rim HDR10+mask'
    def dx(s, f, sc): return ((f.cur, put(rgba(hdr(sc))), 0.04, 0), TextureSceneRimHdr.dx(s, f, sc)[1])
class TextureSceneRim(TextureRim):
    name = 'texture+scene, dark rim'
    def dx(s, f, sc):
        u = q8(rgba(hc + hglow, ra)); return (None, (6, {8: put(u), 9: put(rgba(q8(sc))), 10: put(u[..., 3:]), 11: put(u[..., [1, 0]]), 12: f.cur}, 16777216, 0.04))
HUDS = [NoCapture('none'), Pair('pair'), Pair('pair+last pass', curve), Pair('pair HDR10', enc=hdr), Texture(), TextureScene(), Buffers(), TextureRim(), TextureSceneRim(), TextureSceneRimHdr(), TextureSceneRimHdrMask()]

def near(m, r): return binary_dilation(m, iterations=r)
def same_picture():
    # 1.0.80 t21: a picture against itself has no HUD in it, also where the driver rounds the place in one of the two a hair lower (its size a
    # step off here): whole rows were compared with the ones beside them, and bright detailed walls held still in lines (Hellraiser).
    rng = np.random.default_rng(5); h, w = 2160 // 4, 3840 // 4; p = put(rgba(np.round(rng.random((h, w, 3)) * 255) / 255)); r = []
    one, zero = put(np.ones((h // 2, w // 2, 1))), put(np.zeros((h // 2, w // 2, 1))); lo = lambda v: float(np.nextafter(np.float32(v), np.float32(0)))
    for m in ([float(w), float(h), 0., 0.], [lo(w), lo(h), 0., 0.]):
        for mode in (0, 4):
            c = blob('4f4f4ffI2f4ffIff4f4f4f', [2 / w, 2 / h, 1 / w, 1 / h] + [w / 2, h / 2, 0., 0.] * 2 + [1e9, 1 | 2 | 8388608, 1.0, 2.0] + m + [0.04, mode, 1.0, 0.0] + m + [0.] * 4 + [1, 1, 0, 0])
            r.append(dx_pass('PSWarpHud', w // 2, h // 2, c, 1, {8: p, 9: p, 10: one, 7: zero, 5: put(np.zeros((h // 2, w // 2, 2))), 6: zero, 11: put(np.zeros((h // 2, w // 2, 2)))}, 2, (5, 13))[0])
    open(T + '/job.txt', 'w').write('\n'.join(job)); q = subprocess.run([T + '/runner', T + '/job.txt', T + '/v.spv'], capture_output=True, text=True); job.clear()
    if q.returncode: sys.exit('runner: ' + q.stderr)
    bad = [float((get(x)[..., 0] > 0.5).mean()) for x in r]; print('a picture against itself, held as HUD:', ' '.join('%.1f%%' % (b * 100) for b in bad)); return max(bad) == 0.0
def main():
    global ZERO
    args = sys.argv[1:]; save = '--save' in args; pics = '--pictures' in args; only = [a for a in args if a[0] != '-']
    opt = lambda n: next((os.path.join(T, a.split('=', 1)[1]) for a in args if a.startswith(n + '=')), None); keepas, against = opt('--keep'), opt('--against')
    if keepas: os.makedirs(keepas, exist_ok=True)
    seen = {}; diff = []
    build(); ZERO = put(np.zeros((1, 1, 4))); one = put(np.ones((H // 2, W // 2, 1))); zero = put(np.zeros((H // 2, W // 2, 1)))
    if '--dx' in args or 'same' in only:
        ok = same_picture()
        if 'same' in only or not ok: sys.exit(0 if ok else 1)
    todo = []                                        # (test, truth, regions, output, the frame as it was)
    acc = {}; keep = cnt[0]
    def flush():                                     # one scene at one moment: drawn, scored and its files deleted
        open(T + '/job.txt', 'w').write('\n'.join(job)); r = subprocess.run([T + '/runner', T + '/job.txt', T + '/v.spv'], capture_output=True, text=True)
        if r.returncode: sys.exit('runner: ' + r.stderr)
        for name, truth, reg, out, asis in todo:
            o = get(out)[..., :3]; e = np.abs(o - truth).max(-1) * 255; e0 = np.abs(asis - truth).max(-1) * 255
            fn = re.sub('[^A-Za-z0-9]+', '_', name); seen[fn] = seen.get(fn, 0) + 1; fn = '/%s_%d.npy' % (fn, seen[fn]); o8 = np.round(np.clip(o, 0, 1) * 255).astype(np.int16)
            if keepas: np.save(keepas + fn, o8.astype(np.uint8))
            if against and os.path.exists(against + fn):
                x = np.abs(o8 - np.load(against + fn).astype(np.int16)).max(-1); diff.append((name, int((x > 0).sum()), int((x > 2).sum()), int(x.max())))
            if pics:
                from PIL import Image
                n = re.sub('[^A-Za-z0-9]+', '_', name)
                Image.fromarray((np.concatenate([np.clip(truth, 0, 1), np.clip(o, 0, 1), np.repeat(np.clip(e / 80, 0, 1)[..., None], 3, -1)], 1) * 255).astype(np.uint8)).save('%s/%s.png' % (T, n))
            for k, m in reg.items():
                x = acc.setdefault((name, k), [0.0, 0.0, 0]); x[0] += e0[m].sum(); x[1] += e[m].sum(); x[2] += m.sum()
        todo.clear(); job.clear()
        for n in range(keep + 1, cnt[0] + 1):
            for x in ('i%d.f32', 'o%d.f32', 'o%d.f32.apl', 'c%d.bin'):
                x = T + '/' + x % n
                if os.path.exists(x): os.remove(x)
        cnt[0] = keep
    for s in S.SCENES:
        if only and s.name not in only and not any(o == 'hud' for o in only): continue
        for t, ah in ((10.0, 0.5), (10.4, 0.35), (10.8, 0.65)):   # three moments, each moved a different way: a score isn't one rounding
            f = Frame(); f.dil = s.dil; f.ones, f.zero, f.maskout = one, zero, 1; back = -round(1 - ah, 2)
            ks = (-1.0, back, 0.0, ah); pic = {k: s.frame(round(t + k, 2)) for k in ks}; ids = {k: s.ids(round(t + k, 2)) for k in ks}
            mv, d = s.game(t); f.mv, f.depth = put(mv), put(d); f.mvp = put(s.game(t - 1)[0])
            def regions(k):
                i = ids[k]; e = np.zeros((H, W), bool); e[:, 1:] |= i[:, 1:] != i[:, :-1]; e[1:] |= i[1:] != i[:-1]
                r = {'edges': near(e, 6)}; r['rest'] = ~near(e, 14)
                for x in r.values(): x[:, :48] = x[:, -48:] = False; x[:24] = x[-24:] = False
                if 'car' in s.name:
                    b = i == 3; low = b & ~np.roll(b, -1, 0) & (np.arange(H)[:, None] > H // 2); m = np.zeros_like(b)
                    for n in range(2, 26): m |= np.roll(low, n, 0)
                    r['contact'] = m & ~b
                if 'arms' in s.name: b = i == 3; r['gaps'] = np.logical_or.accumulate(b, 1) & np.logical_or.accumulate(b[:, ::-1], 1)[:, ::-1] & ~b
                if s.shade: r['shadow edge'] = s.shaded(round(t + k, 2))
                return r
            if not only or any(o != 'hud' for o in only):
                f.cur, f.prev = put(rgba(q8(pic[0.0]))), put(rgba(q8(pic[-1.0])))
                for v in ((DX,) if '--dx' in args else (DX, VK)):
                    for contact in (True, False) if 'car' in s.name else (True,):
                        if BOTH and (v is DX or PASS_VK[0]):
                            now = f.mv, f.depth, f.mvp; om, od = s.game(t - 1); f.mv, f.depth, f.mvp = put(om), put(od), put(s.game(t - 2)[0]); f.oldflow, _ = v.flow(f, contact, interp=True); f.mv, f.depth, f.mvp = now
                        for what, k, w, ip in (('warp', ah, ah, False), ('interp', back, back, True)):
                            fl, _ = v.flow(f, contact, interp=ip)
                            for KEEP[0] in (False, True) if s.shade and contact else (False,):
                                todo.append(('%s/%s/%s%s' % (v.name, s.name, what, ' (shadows kept)' if KEEP[0] else '' if contact else ' (contact off)'), pic[k], regions(k), v.show(f, fl, w, ip, contact), pic[0.0]))
                            KEEP[0] = False
                    if v is DX and 'back' in args:   # 1.0.80 t22: the newest frame moved back a little by the warp clock, with the motion made for warp
                        fl, _ = v.flow(f, True)
                        for nm, ip in (('as warp', False), ('as interpolation', True)): todo.append(('%s/%s/back, %s' % (v.name, s.name, nm), pic[back], regions(back), v.show(f, fl, back, ip, True), pic[0.0]))
                    if v is DX and s.name in ('turn', 'orbit', 'walker', 'swing'):   # 2x frame generation: the frame halfway to the next rendered one, and that one, both moved with that one's vectors
                        fl, _ = v.flow(f, scale=0.5, per=2.0); half = s.frame(round(t - 0.5, 2)); keepc = f.cur, f.prev
                        for what, c, lag in (('generated', -0.5, 1.0), ('rendered', 0.0, 0.0)):
                            k = round(c + 0.4, 2); f.cur, f.prev = put(rgba(q8(half if lag else pic[0.0]))), put(rgba(q8(pic[-1.0] if lag else half)))
                            ids[k] = s.ids(round(t + k, 2)); todo.append(('DX/%s/warp, frame generation, %s frame' % (s.name, what), s.frame(round(t + k, 2)), regions(k), v.show(f, fl, 0.8, lag=lag), half if lag else pic[0.0]))
                        f.cur, f.prev = keepc
                    if s.name == 'turn':             # vectors at the wrong size must score worse (the test can see it)
                        fl, _ = v.flow(f, scale=0.667); todo.append(('%s/%s/warp (vectors x0.667)' % (v.name, s.name), pic[ah], regions(ah), v.show(f, fl, ah), pic[0.0]))
            if s.name not in ('orbit', 'turn') or t != 10.0 or (only and 'hud' not in only and s.name not in only): flush(); continue
            hudm = near((ha > 0.004) | (hglow.max(-1) > 0.004), 1); beside = near(hudm, 10) & ~near(hudm, 2)
            for h in HUDS:
                f.cur, f.prev = put(rgba(h.shown(pic[0.0]))), put(rgba(h.shown(pic[-1.0])))
                for v in (DX, VK):
                    mk = h.dx if v is DX else h.vk
                    if mk is None: continue
                    fl, lay = v.flow(f, mask=mk(f, pic[0.0]))
                    r = {'HUD': hudm, 'beside HUD': beside, 'rest': ~near(hudm, 12) & regions(0.5)['rest']}
                    todo.append(('%s/hud on %s/%s' % (v.name, s.name, h.name), h.shown(pic[0.5]), r, v.show(f, fl, 0.5, layer=lay, **({'out': 2} if v is DX and getattr(h, 'out', 0) else {})), h.shown(pic[0.0])))
                    if BOTH and (v is DX or PASS_VK[0]):              # the same between the two frames
                        now = f.mv, f.depth, f.mvp; om, od = s.game(t - 1); f.mv, f.depth, f.mvp = put(om), put(od), put(s.game(t - 2)[0]); f.oldflow, _ = v.flow(f, True, interp=True); f.mv, f.depth, f.mvp = now
                        fl, lay = v.flow(f, mask=mk(f, pic[0.0]), interp=True)
                        todo.append(('%s/hud on %s/%s, interp' % (v.name, s.name, h.name), h.shown(pic[back]), r, v.show(f, fl, back, True, layer=lay, **({'out': 2} if getattr(h, 'out', 0) else {})), h.shown(pic[0.0])))
            flush()
    base = {}; bf = HERE + '/baseline.json'
    if os.path.exists(bf): base = json.load(open(bf))
    res = {}; worse = []
    print('%-46s %-11s %8s %8s %8s   (mean difference from the exact picture, 0-255)' % ('test', 'where', 'as is', 'moved', 'before'))
    for (name, k), (a0, a1, n) in acc.items():
        v = float(a1 / n); key = name + '/' + k; res[key] = round(v, 3); b = base.get(key); bad = b is not None and v > b * 1.03 + 0.05
        if bad: worse.append(key)
        print('%-46s %-11s %8.2f %8.2f %8s %s' % (name, k, a0 / n, v, '-' if b is None else '%.2f' % b, 'WORSE' if bad else 'better' if b is not None and v < b * 0.97 - 0.05 else ''))
    if against:
        ch = [d for d in diff if d[1]]; print('\nagainst %s: %d of %d pictures are the same to the bit' % (os.path.basename(against), len(diff) - len(ch), len(diff)))
        for d in ch: print('  %-46s %7d pixels differ, %6d by more than 2 of 255, the most %d' % d)
    if save: json.dump({**(base if only else {}), **res}, open(bf, 'w'), indent=1); print('saved as the baseline')
    print('%d values, %d worse than the baseline%s' % (len(res), len(worse), '' if base else ' (none saved yet)')); sys.exit(1 if worse and not save else 0)
if __name__ == '__main__': main()
