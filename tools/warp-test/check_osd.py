# the on-screen display on both frames, the picture between them: it stands where it stood, and nothing of it beside it
import numpy as np
W, H = 1920, 1080
r = lambda n: np.fromfile(n + '.rgba', np.uint8).reshape(H, W, 4)[..., :3].astype(float)
o, p = r('out_osd'), r('out_between')                      # the same picture without the display
in_ = np.zeros((H, W), bool); in_[300:420, 500:900] = True; in_[5:86, 1644:1915] = True      # its own, and ReShade's in the corner
ring = np.zeros_like(in_); ring[240:480, 440:960] = True; ring[296:424, 496:904] = False; ring[:140, 1580:] = True; ring[:97, 1632:] = False      # (what is held still with it)
y, x = np.mgrid[0:H, 0:W]
ink = in_ & (x % 14 < 4) & (y % 24 < 15)
d = np.abs(o - p).max(-1)
ghost = (d > 16)[ring].sum()
lost = (np.fromfile('out_osd.rgba', np.uint8).reshape(H, W, 4)[..., :3].min(-1)[ink] < r('out_between').max() * 0.6).mean() * 100
print('the display between two frames: %.1f %% of its text lost, %d points of it beside it' % (lost, ghost))
raise SystemExit(0 if lost < 1 and ghost < 200 else 1)
