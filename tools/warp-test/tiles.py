# A tiled room and a camera turning in it: every tile looks like the next, so a patch alone can't tell where it went (1.0.80 t40).
#   python3 tiles.py make [turn]   writes f0, f05, f1, f15, f2 .rgba into the current folder (turn: pixels a frame in the middle, 1080p)
#   python3 tiles.py check [turn]  compares flow.f16 (as warp_test / vk_warp_test wrote it) with the true motion
import numpy as np, sys
W, H, F, S = 1920, 1080, 0.9, 2
turn = float(sys.argv[2]) if len(sys.argv) > 2 else 60.0
rng = np.random.default_rng(4); V = rng.uniform(-1, 1, (256, 256)).astype(np.float32)
yaw = lambda t: 0.3 + t * turn / (F * H)
def rays(t, u, v):
    x, y = (u - .5) * W / H / F, -(v - .5) / F; p = -.15; y, z = y * np.cos(p) + np.sin(p), np.cos(p) - y * np.sin(p); a = yaw(t)
    return x * np.cos(a) + z * np.sin(a), y, z * np.cos(a) - x * np.sin(a)
def tile(a, b, size, grout, base, k):
    i, j = np.floor(a / size).astype(int), np.floor(b / size).astype(int)
    return base * np.where((a / size - i < grout) | (b / size - j < grout), .45, 1.) * (1 + .05 * V[(i + 17 * k) & 255, (j + 31 * k) & 255])
def scene(t, u, v):
    dx, dy, dz = rays(t, u, v); o = (-1 + .015 * t, 1.7, -2 + .01 * t)
    best, l, lit = np.full(u.shape, 1e9), np.zeros(u.shape), None; P = np.zeros((3,) + u.shape)
    for d, c, e, k in ((dy, 0., 1, 1), (dy, 3.2, 1, 2), (dx, -6., 0, 3), (dx, 6., 0, 4), (dz, -6., 2, 5), (dz, 6., 2, 6)):
        with np.errstate(divide='ignore', invalid='ignore'): q = (c - o[e]) / d
        m = (q > 0) & (q < best); s = np.where(m, q, 0); x, y, z = o[0] + dx * s, o[1] + dy * s, o[2] + dz * s
        c2 = tile(x, z, .6 if k == 1 else 1.2, .05, .5 if k == 1 else .7, k) if e == 1 else tile(z if e == 0 else x, y, .4, .06, .5, k)
        best = np.where(m, q, best); l = np.where(m, c2, l); P = np.where(m, np.stack([x, y, z]), P)
    return np.clip(l * (.45 + .9 / (1 + .12 * ((P[0] - 2) ** 2 + (P[2] + 1) ** 2))), 0, 1) ** .45, P
def frame(t):
    ys, xs = np.mgrid[0:H * S, 0:W * S]; c, _ = scene(t, (xs + .5) / (W * S), (ys + .5) / (H * S)); return c.reshape(H, S, W, S).mean((1, 3))
if sys.argv[1] == 'make':
    for n, t in (('f0', 0), ('f05', .5), ('f1', 1), ('f15', 1.5), ('f2', 2)):
        g = np.round(frame(t) * 255).astype(np.uint8); np.dstack([g, g, g, np.full_like(g, 255)]).tofile(n + '.rgba')
else:
    f = np.fromfile('flow.f16', np.float16).astype(np.float32); h = int(round((len(f) / 4 * 9 / 16) ** .5)); w = len(f) // 4 // h; f = f.reshape(h, w, 4)
    ys, xs = np.mgrid[0:h, 0:w]; u, v = (xs + .5) / w, (ys + .5) / h; _, P = scene(1, u, v)
    x, y, z = P[0] - (-1), P[1] - 1.7, P[2] - (-2); a = yaw(0); x, z = x * np.cos(a) - z * np.sin(a), x * np.sin(a) + z * np.cos(a); p = -.15; y, z = y * np.cos(p) - z * np.sin(p), y * np.sin(p) + z * np.cos(p)
    tu, tv = u - (x / z * F * H / W + .5), v - (.5 - y / z * F); ok = (u - tu > .01) & (u - tu < .99) & (v - tv > .01) & (v - tv < .99)
    e = np.hypot((f[..., 0] - tu) * W, (f[..., 1] - tv) * H)[ok]; print('tiled room, turning %.0f px a frame: motion off by %.1f px on average, %.1f median, 95 %% within %.1f' % (turn, e.mean(), np.median(e), np.percentile(e, 95)))
    sys.exit(bool(e.mean() > .15 * turn + 3))
