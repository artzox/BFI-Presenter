# BFI Test Game

A small Direct3D 12 "game" for trying BFI Presenter's frame warp and interpolation on known scenes, with a HUD. It hands its motion vectors, depth and picture to a **stand-in for DLSS**
(`nvngx.dll` next to the program), so the presenter picks up the game's own motion as in a game that calls DLSS directly.

The stand-in is this project's own code, not NVIDIA's DLSS: it copies the picture and does no upscaling. It works on any
Direct3D 12 GPU. Don't copy it into a real game.

**F1** (or I) shows all keys, what is set, and what to look at in each scene. The settings are kept for the next start.

| Scene | For |
|---|---|
| 1 Street: a car ahead | contact edges: the road coming out from under the bumper; the car's shadow, which the road's motion carries off (Keep shadows with the object) |
| 2 Character runs left and right | Edge dilation, Self-tune, Soften uncertain fill, warp against interpolation; T: the camera follows him or stands still |
| 3 Character with wrong vectors | Measured motion where the game's is wrong: his own movement is missing from the vectors |
| 4 Fence and fast turns | thin bars, the screen's edges, the moment a turn stops (Ease off as the motion slows); T: turn it yourself with the mouse or the right stick (Ease off on letting go) |

Also: the vectors' and depth's size (R: 67%, 50%, 100% of the screen, as DLSS Quality, Performance, DLAA; the picture itself is
always drawn at the full size), shadows on and off (S), vectors at 2/3 of their length (X), a hitch every 2 seconds (J), frame rate caps (C).

**A load of a known size** (L), for the presenter's automatic frame rate cap: steady, a slow wave, a new area every 20 seconds, short spikes, or
frames that start unevenly (every other one 7 ms late). Left / Right set its time per frame, B puts it on the CPU instead of the GPU. The GPU's
part is measured as it runs and corrected, so 21 ms stays 21 ms on any card, with the scene included.

**Cap test** (P, about 9 minutes): twelve such loads one after the other, the same every time. Set the presenter up first (Game frame cap: Frame
rate, Automatic, 60 fps), start it and leave it alone. The result is `BFITestGame_captest.txt` next to the program: for each load the rate it leaves time for, the
rate it ran at, how long that took to settle, how often it changed and how many frames came late; every frame is in `BFITestGame_captest.csv`.
Run it once more with a fixed cap or none to compare. `BFITestGame.exe --captest` starts it at once and closes when it is done.

The ten boxes at the bottom left count frames in binary: a repeated frame shows the same boxes twice.

The HUD can be drawn in three ways (U), as games do it:

1. **Own texture**: into a texture of its own, laid over the scene in the last pass (Unreal Engine).
2. **Into the frame**: over the scene in the frame's texture, then one more pass to the back buffer.
3. **Onto the back buffer**: the presenter's HUD capture can't see this one; only the comparison with DLSS's output is left.

For 1 and 2, switch on **Capture the HUD from the game's drawing** in the presenter. Restart the test game after changing from
1 to 2: once the presenter has found a HUD texture it keeps to it for the session.

`BFITestGame.exe --check` draws a few frames of every scene, tests that every pixel's vector leads to the same thing in the frame before and
that the depth is right, and writes `check.txt` and pictures (`check_*.bmp`).

Build: `./build_mingw.sh` (mingw-w64), into `build/`.
