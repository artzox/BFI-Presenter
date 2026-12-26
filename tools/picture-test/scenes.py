# Small 3D scenes drawn exactly at any moment: colour, the game's motion vectors, its depth, and what is where.
import hashlib, os
import numpy as np
KEY = hashlib.sha1(open(__file__, 'rb').read()).hexdigest()[:10]
W, H = 1280, 720            # the frame; the game's vectors and depth are half that (as with DLSS)
FOV = 1.0                   # tan of half the horizontal field of view
_r = np.random.default_rng(5)
from scipy.ndimage import gaussian_filter
def _noise(n, s): 
    a = gaussian_filter(_r.standard_normal((n, n)), s, mode='wrap'); return (a - a.min()) / (a.max() - a.min())
N1, N2 = _noise(512, 1.2), _noise(512, 6)
def tex(n, u, v):           # repeating, between its points
    u, v = u % 512, v % 512; i, j = u.astype(int) % 512, v.astype(int) % 512; f, g = u - np.floor(u), v - np.floor(v); i1, j1 = (i + 1) % 512, (j + 1) % 512
    return (n[j, i] * (1 - f) + n[j, i1] * f) * (1 - g) + (n[j1, i] * (1 - f) + n[j1, i1] * f) * g
def rgb(r, g, b): return np.stack([r, g, b], -1)

class Card:                 # an upright flat thing facing the camera's side: x0..x1, y0..y1 at depth z, moving with (vx, vz) a frame
    def __init__(s, x0, x1, y0, y1, z, paint, mask=None, vx=0.0, vz=0.0): s.__dict__.update(locals())
    def off(s, t): return s.vx * t, s.vz * t

def ground(x, z, d, rough=0):
    k = np.clip(18.0 / d, 0, 1)
    if rough: a = 0.17 * np.exp(rough * k * ((tex(N1, x * 25, z * 25 / 1) - 0.5) * 3 + (tex(N2, x * 40, z * 12) - 0.5) * 2)); return rgb(a, a, a * 1.05)
    a = 0.30 + k * (0.22 * (tex(N1, x * 60, z * 60) - 0.5) + 0.12 * (tex(N2, x * 30, z * 30) - 0.5))
    line = (np.abs((np.abs(x) - 1.9)) < 0.07) & ((z % 4.0) < 2.2)
    a = np.where(line, 0.85, a); return rgb(a, a, a * 1.05)
def leaves(x, y): 
    n = tex(N2, x * 26, y * 26); m = tex(N1, x * 40, y * 40); return rgb(0.12 + 0.35 * m, 0.25 + 0.55 * n, 0.10 + 0.15 * m)
def bricks(x, y):
    row = np.floor(y / 0.25); e = ((y % 0.25) < 0.03) | (((x + 0.25 * (row % 2)) % 0.5) < 0.03)
    n = 0.75 + 0.5 * (tex(N1, x * 50, y * 50) - 0.5); return np.where(e[..., None], 0.62, rgb(0.55 * n, 0.27 * n, 0.2 * n))
def car(x, y):              # u in -1..1, v 0 (ground) .. 1.4
    c = rgb(0.70 + 0 * x, 0.08 + 0 * x, 0.06 + 0 * x)
    c = np.where((y > 0.75)[..., None], np.array([0.07, 0.09, 0.13]), c)
    c = np.where((y < 0.28)[..., None], np.array([0.05, 0.05, 0.055]), c)
    lamp = (np.abs(np.abs(x) - 0.72) < 0.13) & (np.abs(y - 0.58) < 0.06); c = np.where(lamp[..., None], np.array([1.0, 0.45, 0.35]), c)
    ex = (np.abs(np.abs(x) - 0.5) < 0.09) & (np.abs(y - 0.2) < 0.045); c = np.where(ex[..., None], np.array([0.75, 0.75, 0.78]), c)
    plate = (np.abs(x) < 0.26) & (np.abs(y - 0.45) < 0.07); return np.where(plate[..., None], np.array([0.93, 0.9, 0.7]), c)
def carmask(x, y): return (y < 0.8) & (np.abs(x) < 0.93) | (y >= 0.8) & (np.abs(x) < 0.93 - (y - 0.8) * 0.6)
def person(x, y):
    c = np.where((y > 1.42)[..., None], np.array([0.80, 0.60, 0.48]), np.array([0.20, 0.32, 0.62]))
    c = np.where((y < 0.85)[..., None], np.array([0.16, 0.14, 0.13]), c); s = 0.85 + 0.3 * ((x * 14 + y * 9) % 1.0); return c * s[..., None]
def personmask(x, y):
    head = (x * x + (y - 1.62) ** 2) < 0.135 ** 2; body = (np.abs(x) < 0.24) & (y > 0.8) & (y < 1.46)
    legs = (np.abs(np.abs(x) - 0.12) < 0.085) & (y <= 0.82); return head | body | legs
def armsmask(x, y):         # hands on the hips: the scene shows between each arm and the body, and between the legs
    a = np.abs(x); up = np.abs(a - (0.24 + (1.42 - y) * 0.72)) < 0.05; low = np.abs(a - (0.24 + (y - 0.86) * 0.72)) < 0.05
    return personmask(x, y) | (up & (y <= 1.44) & (y >= 1.14)) | (low & (y < 1.14) & (y > 0.84))
def rail(x, y): return rgb(*(3 * [0.12 + 0.05 * np.sin(y * 9)]))
def bars(x, y): return ((x % 0.30) < 0.035) | (np.abs(y - 1.35) < 0.03) | (np.abs(y - 0.25) < 0.03)

class Scene:
    def __init__(s, name, cam, cards, back, dil=2.0, shade=None, rough=0): s.rough = rough; s.name, s.cam, s.cards, s.back, s.dil, s.shade = name, cam, cards, back, dil, shade
    def rays(s, t, xs, ys):
        cx, cy, cz, yaw = s.cam(t); dx = (xs / W * 2 - 1) * FOV; dy = (1 - ys / H * 2) * FOV * H / W
        c, n = np.cos(yaw), np.sin(yaw); return cx, cy, cz, dx * c + n, dy, c - dx * n
    def project(s, t, X, Y, Z):
        cx, cy, cz, yaw = s.cam(t); c, n = np.cos(yaw), np.sin(yaw); x, z = X - cx, Z - cz
        u, w = x * c - z * n, x * n + z * c; w = np.maximum(w, 1e-3); return (u / w / FOV + 1) * W / 2, (1 - (Y - cy) / w / (FOV * H / W)) * H / 2
    def trace(s, t, xs, ys, colour=True):
        cx, cy, cz, dx, dy, dz = s.rays(t, xs, ys); far = np.full(xs.shape, 1e9)
        D, I = far.copy(), np.zeros(xs.shape, int); C = np.zeros(xs.shape + (3,)); P = [far.copy(), far.copy(), far.copy()]
        def hit(m, d, i, col):
            m = m & (d > 0.05) & (d < D); D[m] = d[m]; I[m] = i
            for p, o, v in zip(P, (cx, cy, cz), (dx, dy, dz)): p[m] = (o + v * d)[m]
            if colour: C[m] = col()[m]
        with np.errstate(all='ignore'):
            d = np.where(dy < -1e-6, -cy / dy, -1.0); hit(d > 0, d, 1, lambda: ground(cx + dx * d, cz + dz * d, np.maximum(d, 1), s.rough) * (1 if s.shade is None else s.shade(cx + dx * d, cz + dz * d, t)[..., None]))
            for k, q in enumerate([s.back] + s.cards):
                ox, oz = q.off(t); d = np.where(np.abs(dz) > 1e-6, (q.z + oz - cz) / dz, -1.0); x, y = cx + dx * d - ox, cy + dy * d
                m = (x >= q.x0) & (x <= q.x1) & (y >= q.y0) & (y <= q.y1)
                if q.mask is not None: m &= q.mask(x, y)
                hit(m, d, 2 + k, lambda: q.paint(x, y))
        if colour: C[I == 0] = (0.55, 0.68, 0.85)
        return C, D, I, P
    def frame(s, t, ss=2):  # the picture at moment t (display values 0..1), averaged over ss x ss points a pixel; kept until this file changes
        d = os.environ.get('PT_TMP', '/tmp/picture-test'); f = '%s/%s_%s_%g.npy' % (d, KEY, s.name, t)
        if os.path.exists(f): return np.load(f).astype(float)
        c = s.draw(t, ss).astype(np.float32); np.save(f, c); return c.astype(float)
    def draw(s, t, ss):
        c = np.zeros((H, W, 3))
        for j in range(ss):
            for i in range(ss):
                ys, xs = np.mgrid[0:H, 0:W].astype(float); c += s.trace(t, xs + (i + .5) / ss, ys + (j + .5) / ss)[0]
        return np.clip(c / ss / ss, 0, 1)
    def game(s, t):         # what the game hands DLSS: vectors (to where the point was a frame before, uv) and depth (reversed), half size
        h, w = H // 2, W // 2; ys, xs = np.mgrid[0:h, 0:w].astype(float); xs, ys = xs * 2 + 1, ys * 2 + 1
        _, D, I, P = s.trace(t, xs, ys, False); X, Y, Z = [p.copy() for p in P]
        for k, q in enumerate([s.back] + s.cards):
            a, b = q.off(t), q.off(t - 1); m = I == 2 + k; X[m] -= a[0] - b[0]; Z[m] -= a[1] - b[1]
        px, py = s.project(t - 1, X, Y, Z); mv = np.stack([(px - xs) / W, (py - ys) / H], -1); mv[I == 0] = 0
        return mv, np.where(D < 1e8, 0.1 / D, 0.0)
    def shaded(s, t):       # where the shadow's edge is on the ground
        ys, xs = np.mgrid[0:H, 0:W].astype(float); _, D, I, P = s.trace(t, xs + .5, ys + .5, False)
        with np.errstate(all='ignore'): a = s.shade(P[0], P[2], t); b = np.minimum(s.shade(P[0], P[2] - 0.8, t), s.shade(P[0], P[2] + 0.8, t)); c = np.maximum(s.shade(P[0], P[2] - 0.8, t), s.shade(P[0], P[2] + 0.8, t))
        return (I == 1) & (c - b > 0.05)
    def ids(s, t): ys, xs = np.mgrid[0:H, 0:W].astype(float); return s.trace(t, xs + .5, ys + .5, False)[2]

def under(v, soft, side=0.0):   # a car's shadow on the road, which the game's vectors know nothing of: it stays with the car, the road moves on
    def f(x, z, t):
        z = z - 5.2 - v * t; g = lambda a: np.clip(a / soft + 0.5, 0, 1); q = lambda a: a * a * (3 - 2 * a)
        return 1 - 0.65 * q(g(x + 1.0)) * q(g(1.0 + side - x)) * q(g(z + 0.45)) * q(g(4.5 - z))
    return f
WALL = lambda z: Card(-60, 60, 0, 9, z, leaves)
SCENES = [
    # a car seen from behind at speed: it stays put on screen while the road runs under it
    Scene('car', lambda t: (0.0, 1.55, 0.55 * t, 0.0), [Card(-1, 1, 0.0, 1.4, 5.2, car, carmask, vz=0.55)], Card(-60, 60, 0, 9, 60, leaves, vz=0.0)),
    # the same at 45 fps and high speed: the road near the bottom moves far and changes its motion along the way
    Scene('fastcar', lambda t: (0.0, 1.55, 1.2 * t, 0.0), [Card(-1, 1, 0.0, 1.4, 5.2, car, carmask, vz=1.2)], Card(-60, 60, 0, 9, 90, leaves, vz=0.0)),
    # the test game's street (tools/test-game): the car drifts nearer and further, the camera sways and looks round (a frame = 1/45 s)
    Scene('streetcar', lambda t: (0.9*np.sin(t/45*.45+1), 1.7, t*0.4 - 6.0 - 0.8*np.sin(t/45*.7+5.6), 0.14*np.sin(t/45*.9)), [Card(-1, 1, 0.0, 1.4, 0.0, car, carmask, vz=0.4)], Card(-60, 60, 0, 9, 90, leaves, vz=0.0)),
    # the car with its shadow: soft, and sharp from a low sun beside it
    Scene('shadowcar', lambda t: (0.0, 1.55, 0.55 * t, 0.0), [Card(-1, 1, 0.0, 1.4, 5.2, car, carmask, vz=0.55)], Card(-60, 60, 0, 9, 60, leaves, vz=0.0), shade=under(0.55, 0.5)),
    Scene('suncar', lambda t: (0.0, 1.55, 0.9 * t, 0.0), [Card(-1, 1, 0.0, 1.4, 5.2, car, carmask, vz=0.9)], Card(-60, 60, 0, 9, 90, leaves, vz=0.0), shade=under(0.9, 0.1, 1.2)),
    # as in DriveClub: a dark, rough road and a shadow that fades out slowly behind the car
    Scene('roughcar', lambda t: (0.0, 1.55, 0.9 * t, 0.0), [Card(-1, 1, 0.0, 1.4, 5.2, car, carmask, vz=0.9)], Card(-60, 60, 0, 9, 90, leaves, vz=0.0), shade=under(0.9, 1.6), rough=0.8),
    # someone walks past a camera that stands still
    Scene('walker', lambda t: (0.0, 1.3, 0.0, 0.0), [Card(-0.3, 0.3, 0, 1.8, 3.4, person, personmask, vx=0.07)], Card(-60, 60, 0, 9, 9, bricks)),
    # the camera moves sideways round someone standing: what is near moves more than what is far
    Scene('orbit', lambda t: (0.09 * t, 1.4, 0.0, -0.012 * t), [Card(-0.3, 0.3, 0, 1.8, 3.0, person, personmask)], WALL(14)),
    # the camera swings round the character it follows: he stays put, everything behind him races past
    Scene('swing', lambda t: (-3*np.sin(0.09*(t-10)), 1.4, 3-3*np.cos(0.09*(t-10)), 0.09*(t-10)), [Card(-0.3, 0.3, 0, 1.8, 3.0, person, personmask)], WALL(14)),
    # hands on the hips while the camera swings round, slowly and fast: small windows of scene that belong to neither edge
    Scene('arms', lambda t: (-3*np.sin(0.025*(t-10)), 1.4, 3-3*np.cos(0.025*(t-10)), 0.025*(t-10)), [Card(-0.6, 0.6, 0, 1.8, 3.0, person, armsmask)], WALL(14)),
    Scene('arms fast', lambda t: (-3*np.sin(0.07*(t-10)), 1.4, 3-3*np.cos(0.07*(t-10)), 0.07*(t-10)), [Card(-0.6, 0.6, 0, 1.8, 3.0, person, armsmask)], WALL(14)),
    # thin bars in front of a far wall
    Scene('fence', lambda t: (0.045 * t, 1.1, 0.0, 0.0), [Card(-6, 6, 0, 1.6, 3.2, rail, bars)], Card(-60, 60, 0, 9, 11, bricks)),
    # a fast turn on the spot
    Scene('turn', lambda t: (0.0, 1.5, 0.0, 0.045 * t), [Card(-0.3, 0.3, 0, 1.8, 3.2, person, personmask), Card(2.2, 2.6, 0, 3.2, 5.0, bricks)], WALL(16)),
]

def hud():                  # one HUD with everything games have shown: (premultiplied colour, transparency)
    from PIL import Image, ImageDraw, ImageFont
    a = np.zeros((H, W)); c = np.zeros((H, W, 3))
    def over(m, col): 
        nonlocal a, c
        c[:] = c * (1 - m[..., None]) + np.array(col) * m[..., None]; a[:] = a * (1 - m) + m
    def shape(f): i = Image.new('L', (W, H)); f(ImageDraw.Draw(i)); return np.asarray(i) / 255.0
    font = ImageFont.load_default(26)
    over(gaussian_filter(shape(lambda d: d.rectangle((70, 590, 330, 650), fill=255)), 7) * 0.5, (0, 0, 0))      # soft shadow
    over(shape(lambda d: d.rectangle((60, 580, 320, 640), fill=255)), (0.05, 0.06, 0.08))                          # solid panel
    over(shape(lambda d: d.text((74, 592), 'AMMO 24 / 120', font=font, fill=255)), (0.95, 0.93, 0.85))
    over(shape(lambda d: d.rectangle((940, 40, 1230, 170), fill=255)) * 0.45, (0.02, 0.05, 0.10))                 # see-through panel
    over(shape(lambda d: d.text((956, 56), 'Find the exit', font=font, fill=255)), (1, 1, 1))
    over(shape(lambda d: d.text((520, 610), 'thin text on the scene', font=ImageFont.load_default(18), fill=255)), (1, 1, 1))
    over(shape(lambda d: (d.line((640, 340, 640, 380), fill=255), d.line((620, 360, 660, 360), fill=255))), (1, 1, 1))   # crosshair, 1 px
    over(shape(lambda d: d.rectangle((60, 40, 300, 52), fill=255)), (0.75, 0.12, 0.10))
    glow = gaussian_filter(shape(lambda d: d.rectangle((420, 60, 620, 64), fill=255)), 4) * 2.2                      # light added on, no transparency
    return np.clip(c, 0, 1), np.clip(a, 0, 1), np.clip(glow[..., None] * np.array([0.25, 0.6, 1.0]), 0, 1)
# The fast turn, its frames uneven (12% longer and shorter by turns, as a game's frame times are), and coming to a stop: what
# "Ease off as the motion slows" is for -- it should hold back the stop, and leave the uneven turn alone.
def _again(name, g):
    q = next(x for x in SCENES if x.name == 'turn'); c = q.cam; SCENES.append(Scene(name, lambda t: c(g(t)), q.cards, q.back, q.dil, q.shade, q.rough))
_again('uneven turn', lambda t: t + 0.06 * np.cos(np.pi * t))
_again('stopping turn', lambda t: t if t < 9 else 9 + (t - 9) - (t - 9) ** 2 / 3 if t < 10.5 else 9.75)
