# Direct3D 12 without a game

Runs frame warp's Direct3D 12 code on a real device: Wine's `d3d12` on Mesa's software Vulkan driver (lavapipe). The test plays the game
(a HUD texture, motion vectors, depth, a Present) and a presenter that reads the frames on its own queue; making, freeing and remaking
the textures is the add-on's own code. It checks that the device survives, what is kept, and that the HUD layer holds the HUD.

`D3DCOMPILER=/path/to/d3dcompiler_47.dll ./run.sh` (MinGW-w64, Wine 9, Mesa's Vulkan drivers, Xvfb; about 1.5 minutes)

Not covered: DLSS and frame generation, NVIDIA's driver, HDR output, timing, and what happens when the video memory is really full.
