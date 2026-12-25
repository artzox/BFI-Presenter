# Picture test

Moves frames with BFI Presenter's own shaders (cut out of the sources, DX and Vulkan) and compares each result with the
exact picture of that moment. No game and no GPU needed: it runs on any Vulkan driver, also Mesa's software one.

`./run.sh` runs everything (about 9 minutes on two cores, longer the first time) and prints, per test and part of the picture, the mean
difference from the exact picture (0-255): the frame shown as it is, the frame moved, and the saved baseline. **WORSE** marks what
got worse than `baseline.json`; the exit code is then 1.

- `./run.sh car hud` only these scenes (`hud` = the HUD tests)
- `--pictures` also saves exact picture | result | difference to `/tmp/picture-test/*.png` (`PT_TMP` moves the folder)
- `--keep=NAME`, later `--against=NAME` compares two versions pixel by pixel. For a change that must not alter the picture (a
  faster shader): averages hide small changes, e.g. a HUD's faint edge
- `--save` makes the results the new baseline, after a change that is meant to alter the picture

**Scenes** (`scenes.py`; colour, motion vectors and depth at any moment): a car from a chase camera, slower and fast (the road under
the bumper: Keep contact edges with the object, on and off), also with its
shadow on three kinds of road (Keep shadows with the object, off and on); someone walking past; a camera going round someone; thin bars; a fast
turn, also with vectors at 0.667 of their size, with uneven frames, and coming to a stop (Ease off as the motion slows).

**Frame generation** (DX): the frame halfway between two rendered ones and the rendered one after it, both moved with the rendered
one's vectors, for the walk past, the turn and the two cameras going round someone (`orbit`, and faster: `swing`).

**HUDs**: panels solid and see-through, thin text, a crosshair, a soft shadow, a glow with no transparency -- found as games hand them
over or draw them: not at all; the frame copied before and after the HUD, also with a last pass changing the whole picture, and in HDR10; a
HUD texture; that and the scene before it; the buffers for frame generation.

**Not covered**: what the presenter's own code decides around the shaders (which frame is used, when a pass runs, finding the HUD
in a game's drawing, which of frame generation's frames is which), the CRT hand-off, camera cuts, timing.

A new problem in a game: add the scene or the way of drawing that shows it, see it score badly, then fix it.
