# the moment drawn from both frames against the true one: the panning scene, away from the HUD, the object and the screen's edges
import numpy as np
W, H = 1920, 1080
r = lambda n: np.fromfile(n + '.rgba', np.uint8).reshape(H, W, 4)[..., :3].astype(float)
t, o, a = r('f05'), r('out_between'), r('f1')
m = np.ones((H, W), bool); m[:40] = m[-140:] = False; m[:, :40] = m[:, -40:] = False; m[30:130, :560] = False; m[360:620, 840:1110] = False; m[270:330, 1360:1430] = False
e, e0 = np.abs(o - t).max(-1)[m], np.abs(a - t).max(-1)[m]
print('between two frames: mean error %.2f of 255 (the newer frame as it is: %.2f), off by over 16: %.2f%%' % (e.mean(), e0.mean(), (e > 16).mean() * 100))
raise SystemExit(0 if e.mean() < 2.5 else 1)
