# BFI Test Game

A small Direct3D 12 "game" for trying BFI Presenter's frame warp and interpolation on a known scene: a car to follow, people
walking, posts, a textured road and a HUD. It hands its motion vectors, depth and picture to a **stand-in for DLSS**
(`nvngx.dll` next to the program), so the presenter picks up the game's own motion as in a game that calls DLSS directly.

The stand-in is this project's own code, not NVIDIA's DLSS: it copies the picture and does no upscaling. It works on any
Direct3D 12 GPU. Don't copy it into a real game.

| Key | |
|---|---|
| Up / Down | speed |
| T | camera turning on / off |
| C | frame rate cap: off, 30, 45, 60, 90 |
| H | HUD on / off |
| U | how the HUD is drawn, 1-3 (below; kept for the next start) |
| M | motion to the stand-in on / off (the square next to the red bar: green = on, red = off) |
| V | VSync |
| F or F11 | fullscreen |
| Space / Esc | pause / quit |

The ten boxes at the bottom left count frames in binary: a repeated frame shows the same boxes twice.

The HUD can be drawn in three ways, as games do it:

1. **Own texture**: into a texture of its own, laid over the scene in the last pass (Unreal Engine).
2. **Into the frame**: over the scene in the frame's texture, then one more pass to the back buffer.
3. **Onto the back buffer**: the presenter's HUD capture can't see this one; only the comparison with DLSS's output is left.

For 1 and 2, switch on **Capture the HUD from the game's drawing** in the presenter. Restart the test game after changing from
1 to 2: once the presenter has found a HUD texture it keeps to it for the session.

`BFITestGame.exe --check` draws four frames, tests that every pixel's vector leads to the same thing in the frame before and
that the depth is right, and writes `check.txt` and `check_frame.bmp`.

Build: `./build_mingw.sh` (mingw-w64), into `build/`.
