# A see-through HUD (numbers, bars, a crosshair) over the frames of make_frames.py, as Uncharted draws it: what is behind shows through, so no
# pixel of it is the same in two frames and only the HUD capture (w = -1 in the game's motion) can tell it. h0, h1: the frames; h05: the true
# picture between them; hud.mask: the capture's mask at half the frame's size.
import numpy as np
W, H = 1920, 1080
m = np.zeros((H, W), np.float32)
m[150:154, 80:300] = 1; m[150:200, 80:84] = 1; m[196:200, 80:300] = 1
for x in range(90, 290, 14): m[160:190, x:x + 5] = 1
m[540:542, 940:982] = 1; m[520:562, 960:962] = 1; m[520:562:4, 940:982] = 1
for n, o in (('f0', 'h0'), ('f1', 'h1'), ('f05', 'h05')):
    a = np.fromfile(n + '.rgba', np.uint8).reshape(H, W, 4).astype(np.float32)
    a[..., :3] = a[..., :3] * (1 - 0.7 * m[..., None]) + 255 * 0.7 * m[..., None]
    (a + 0.5).astype(np.uint8).tofile(o + '.rgba')
p = np.pad(m, 2)                                          # the footprint of a texel of the motion, and one pixel around it
k = np.maximum.reduce([p[2 + dy:H + 2 + dy, 2 + dx:W + 2 + dx] for dy in (-1, 0, 1) for dx in (-1, 0, 1)])
k.reshape(H // 2, 2, W // 2, 2).max((1, 3)).astype(np.uint8).tofile('hud.mask')
