# the see-through HUD in the picture between two frames: it stands where it stood, once
import sys
import numpy as np
W, H = 1920, 1080
r = lambda n: np.fromfile(n + '.rgba', np.uint8).reshape(H, W, 4)[..., :3].astype(float)
t, o = r('h05'), r('out_hud')
if sys.argv[1:]:
    f = np.fromfile('found.f16', np.float16).reshape(H // 2, W // 2, 4)[..., 3] < -0.5
if sys.argv[1:] == ['plain']:
    f[14:62, 24:266] = f[H // 2 - 50:H // 2 - 14, W // 2 - 216:W // 2 - 24] = f[138:164, 688:712] = False      # its HUD
    print('found as HUD in the moving scene: %.2f %%, of that round the object that goes another way: %.2f %%' % (f.mean() * 100, f[170:310, 420:560].sum() / f.size * 100))
    raise SystemExit(0 if f.mean() < 0.005 else 1)
if sys.argv[1:]:
    m = np.fromfile('hud.mask', np.uint8).reshape(H // 2, W // 2) > 0
    print('found from the picture: %.0f %% of its mask' % ((f & m).sum() / m.sum() * 100))
k = np.fromfile('hud.mask', np.uint8).reshape(H // 2, W // 2).repeat(2, 0).repeat(2, 1).astype(bool)
near = np.zeros_like(k); near[130:222, 50:330] = True; near[500:582, 920:1002] = True
hud = (r('h0') != r('f0')).any(-1)
seen = (np.minimum(np.abs(o - t).max(-1), np.abs(o - r('h1')).max(-1))[hud] > 24).mean() * 100   # (what shows through it may be the newer frame's)
ghost = ((o - t).min(-1)[near & ~k] > 60).mean() * 100
print('see-through HUD between two frames: %.1f %% of it lost or faded, a second copy over %.1f %% of the scene around it' % (seen, ghost))
raise SystemExit(0 if seen < 12 and ghost < 2.0 else 1)
