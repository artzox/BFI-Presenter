# BFI Presenter — Tested Games

Last updated December 2026. "Min. version" is the first BFI Presenter version each game was confirmed working with; "VK" marks the Vulkan layer.

## Required setup (all games)

Every game below was tested on an RTX 5080 with a Sony A95L at a fixed 120 Hz, with BFI Presenter v0.12–v0.82 (Direct3D 12 and Direct3D 11) and the Vulkan layer v0.8 on ReShade 6.8.

- **G-SYNC and VSync: check per game.** The presenter's steady 120 presents per second usually hold the display at a fixed 120 Hz even with G-SYNC on globally. Only where that fails (for example God of War Ragnarök with 2× FG, Control in heavy scenes, or Resonance ignoring VSync) set G-SYNC off and Vertical Sync Force on in the game's NVIDIA Profile Inspector profile. The BFI Presenter window should show 120 refreshes per second with no display repeats.
- **Vertical Sync: never Force off or Fast Sync** in the game's NVIDIA profile: the strobe loses its cadence. “Use the 3D application setting” works in most games; Force on where the game ignores VSync.
- **No frame-rate limiter that touches the presenter:** NVIDIA Max Frame Rate off, globally and in NVIDIA Profile Inspector (with Reflex on it paces by the presenter's presents and dropped The Witcher 3 to about 8 fps; use the presenter's caps). With a global RTSS profile (for example 118 fps for VRR), give each BFI game its own RTSS profile with the frame limit set to 0: a 118 cap caused a flash twice a second, and even 120 can drop an occasional refresh. The overlay warns when a limiter holds the presenter below the display rate.
- **CRT-Standalone:** set `ENABLE_DECAY=0`, so the shader's own BFI doesn't stack on the presenter's.
- **ABL guard budget (HDR, v0.52+): set it to the display's full-white brightness.** `AblGuardBudgetNits=250` for the A95L (spec 250–260 nits at a 100 % window). South of Midnight's sky still flashed at 300 and was clean at 250; God of War Ragnarök's brightest scene passed at 300. One value covers all games.
- **Recommended presenter settings (v0.82):** PresenterBuffers 3, Wait for vblank on, Queue one refresh ahead off, Automatic frames ahead on.
  - Game holds 120 fps: Game frame cap Refresh rate + Frame pacing Lowest latency. Light games: add Later release (Cuphead: \~5 ms less latency).
  - Game can't hold 120: Game frame cap Half + Frame pacing Smooth, with Just-in-time release on (the default). Some games are smoother with Lowest latency instead (Soul Reaver).
  - **With frame generation (DLSS FG, FSR FG, XeSS FG): Game frame cap Refresh rate, not Half.** FG doubles (or triples) the game's output, so let the presenter take every generated frame; Half throws half of them away. Exception: when frame generation only reaches about the strobe rate (e.g. 60 at 120 Hz: 2× at about 30 rendered fps, 3× at about 20), use Refresh + the automatic frame cap, or Half + *Apply with Reflex's limit* (v1.0.19): Reflex's limit paces frame generation with about 100 ms less latency than Half + Smooth with the presenter's own cap (Alan Wake 2 with 3×: ~42 ms against ~140 ms from frame start to GPU). Before v1.0.19 Half + Smooth was the better choice (Alan Wake 2 with 3×, Pragmata, Until Dawn).
- **DirectX 11 games: borderless or windowed, not exclusive fullscreen.** The DX11 path presents through its own window over the game (Mirror's Edge Catalyst crashed on exit in exclusive fullscreen).
- **Realtime GPU priority (DirectX):** start Steam (or the game's launcher) as administrator for the session. The presenter queue then runs at global realtime priority, which removed the \~30 ms stalls behind God of War Ragnarök's flashes. The overlay's Status section shows the queue priority.
- **Vulkan games:** install the Vulkan layer once with `install_vulkan_layer.bat` and put `BFIPresenter.ini` next to the game's .exe. The layer loads only when the game runs without administrator rights.
- **BFI starts at the game's first swap-chain resize.** If it doesn't start, change resolution or display mode once in the game.

## Compatibility

114 tested games and emulators run with BFI: the 65 in the table below (some only with a setting, without frame generation or without a conflicting mod; fifteen of them 32-bit; one with the engine's own stutter) and 49 more listed after it. Users have reported 7 more working ([Tested by users](#tested-by-users)).

| Game | Status | Frame generation with the presenter | Min. version | Key requirement |
| --- | --- | --- | --- | --- |
| Shadow of the Tomb Raider | Working | Works (OptiScaler FSR 3.1 FG) | v0.2 | Standard setup |
| Alan Wake 2 | Working | Works (2×, 3×); 3×: Refresh + automatic frame cap, or Half + Apply with Reflex's limit (v1.0.19) | v0.19 | Standard setup |
| God of War Ragnarök | Working | Runs, but judders below 60 output fps | v0.24 | Standard setup; RTSS limiter off |
| Riven (2023) | Working | Works (OptiScaler XeSS FG; Refresh + the presenter's frame limit since v1.0.25) | v0.13 | A steady 60 fps for smooth motion; with DLSS 5 at 4K, XeSS frame generation through OptiScaler (see the notes below) |
| Onimusha | Working | Works (2×, 3×); with DLSS 5 (ShortFuse's injector or OptiScaler NR) and 2×: Refresh + automatic frame cap, 60 of 60 (v1.0.19) | v0.27 | Resize the game to start BFI (`PresenterResize=2`, set by the Manager); without frame generation it holds 60 real fps and responds best (see the notes) |
| 007 First Light | Working | Works (2×, 3×) | v1.0.37 | Standard setup |
| Silent Hill: Townfall | Working | XeSS frame generation 2× through OptiScaler (the game has none): 60 shown / 30 rendered, Refresh + automatic frame cap | v1.0.37 | ReShade as `dxgi.dll`, OptiScaler as `d3d12.dll` with `LoadReShade = false`; Frame pacing Smooth (see the notes) |
| Resonance: A Plague Tale | Working without FG | Game won't start with FG + presenter | v0.19 | Force VSync on, Reflex off, Queue ahead on |
| Ratchet & Clank: Rift Apart | Working without FG | Must be off | v1.0.16 | Exclusive fullscreen; FG off; change resolution once to start BFI; Half + Lowest latency (Refresh + automatic frame cap also works) |
| Returnal | Working | Works (DLSS, v1.0.79), but not together with RenoDX: highlights flicker, also without BFI ([notes](#returnal)) | v0.27 | Refresh rate + automatic frame cap. Change frame generation only from the main menu, or restart the game after changing it |
| Pragmata | Working | Refresh cap + automatic frame cap with FG 2× or 3× (60 of 60), Smooth pacing; a full 60 also where Reflex held it back (v1.0.79), or Half + Apply with Reflex's limit | v1.0.19 | Resize the game to start BFI (`PresenterResize=2`, set by the Manager: the game recreates its swap chain after starting, with HDR on), or change the resolution once or switch the display mode to windowed and back to borderless; don't use ShortFuse's DLSS 5 add-on (even set to off it breaks frame generation's pacing) |
| Resident Evil 4 (2023) | Working without OptiScaler | Not tested | v0.40 | No OptiScaler; Quarter below 60 fps. Refresh + automatic frame cap with **Own cap without FG** (`AutoCapOwnWithoutFg=1`): held at the frame start, a steady 27 ms from frame start to flash, 60 of 60 (v1.0.27); its Reflex limit shows frames in pairs |
| Control | Working | Works (2×, 3×, 4× with the [Control-FG](https://github.com/Frooglemcdoo/Control-FG) mod, also with DLSS 5); Refresh cap | v0.54 | G-SYNC off (with it on, VRR took over in heavy scenes and the strobe flickered); G-SYNC-off freeze gone as of v0.54. v1.0.39, 3× frame generation, Lowest latency: 0.05–0.19 frames missing a second (1.7 in v1.0.38), about 28 ms from release to flash |
| Exodus (demo) | Working | Not tested | v1.0.66 | HUD capture with its HUD settings, motion blur off in `Engine.ini`, DLSS off and on once per launch ([notes](#exodus-demo)) |
| Control: Resonant | Working | Works since v1.0.79 (DLSS; the driver's Reflex held it at about 30 fps before) | v1.0.63 | DLSS Balanced, Quarter (30 fps at 120 Hz) with frame warp, or, with more headroom, the frame rate cap at 35 fps with Reflex's frame limit and frame warp's Even pacing (v1.0.73; [notes](#control-resonant)) |
| Clive Barker's Hellraiser: Revival | Working | Works (DLSS 2×, v1.0.79): Refresh rate + automatic frame cap, a steady 60 | v1.0.72 | With frame generation as on the left; without it the automatic **frame rate cap** set to 60 with **frame warp**'s Even pacing and the HUD capture settings; native HDR via `Engine.ini` and RenoDX ([notes](#clive-barkers-hellraiser-revival)) |
| Marvel's Spider-Man 2 | Working | Works in borderless (the game's "Fullscreen"), not in exclusive fullscreen; Refresh + automatic frame cap (v1.0.20) | v1.0.16 | Recommended without FG and ray tracing, in exclusive fullscreen (BFI starts with the game); with FG: borderless and change resolution once to start BFI |
| Sifu | Working (DX11) | Not tested | — | Borderless window |
| God of War (2018) | Working (DX11) | Frame warp and interpolation with the game's own motion (DLSS, v1.0.58) | v0.60 | Borderless window |
| No Rest for the Wicked | Working | Not tested | v0.61 | Standard setup (froze on a resize after loading before v0.61) |
| Mirror's Edge Catalyst | Working (DX11) | Not tested | v0.65 | Borderless window, not exclusive fullscreen; with Windows Auto HDR lower Gain or Auto HDR's intensity (bright scenes trigger the TV's ABL; the ABL guard can't see Auto HDR's output) |
| Grip | Working | Not tested | v0.65 | Standard setup (didn't load in v0.64) |
| Prince of Persia: The Lost Crown | Working | Not tested | v0.64 | Standard setup (was held at 60 fps before v0.64) |
| ABZÛ | Working | Not tested | v0.66 | Standard setup |
| The Midnight Walk | Working | Not tested | v0.70 | v1.0.39: Refresh + automatic frame cap, Lowest latency, `MaxFramesAhead=1`, ReflexAlign (on by default): 0.05 frames missing a second, 25.5 ms from release to flash. Before: Half + Apply with Reflex's limit (v1.0.15). DLSS needs `Engine.ini` lines (see notes) |
| Cuphead | Working | Not tested | v0.73 | Later release on: \~5 ms less latency at 120 fps |
| Obduction | Working | Not tested | v0.77 | Half + just-in-time release; Lowest latency + Refresh is smoothest at 120 |
| Hades II | Working | Not tested | v0.78 | GPU headroom for 120 fps (4K yes, 5K DSR no); without RenoDX, BFI starts only with Resize the game to start BFI (`PresenterResize`, set by the Manager) |
| Indiana Jones and the Great Circle | Working (Vulkan) | 2× with the automatic frame cap (Reflex limit); 3× stays at Refresh | VK 1.0.24 | Keep video memory below the budget: lower Texture Pool Size (otherwise swap-chain rebuilds, Reflex limit lost, flicker). Runs best with 2× frame generation ([notes](#indiana-jones-and-the-great-circle-vulkan)) |
| DriveClub-PC | Working (Vulkan) | Not used | VK 1.0.27 | `FrameGenDllCheck=0` (it loads DLSS-G's DLL without using it); **Game frame cap Off** (`CapGameToRefresh=0`) with the game's own 60 fps limit: with the presenter's cap on it falls to 30 fps after a while (1.0.55, see the notes). Earlier (VK 1.0.27): Refresh + automatic frame cap: the game holds 60 by itself, 298 of 299 flashes with the next frame, 6–12 ms frame age, about 25 ms from release to flash with the frame start timed |
| P.T.-PC | Working (Vulkan) | Not used | VK 1.0.27 | `FrameGenDllCheck=0` (the RenoDX DLSS add-on loads DLSS-G's DLL); Refresh + automatic frame cap: at 75–85 fps it steps down to 60, 60 of 60 flashes, about 19 ms from release to flash with the frame start timed (25 ms before) |
| PCSX2 | Working (Vulkan) | — | VK 1.0.27 | Vulkan layer; NTSC games run at 59.94 fps: set the display to 119.88 Hz (at 120 Hz a flash repeats about every 17 s; PCSX2's VSync and Sync to Host Refresh don't change that). With [NirCmd](https://www.nirsoft.net/utils/nircmd.html) in a batch file: `nircmd setdisplay 3840 2160 32 119`, start PCSX2, then `nircmd setdisplay 3840 2160 32 120` |
| shadPS4 | Working (Vulkan) | — | VK 0.7 | Vulkan layer; BFIPresenter.ini next to the emulator's .exe |
| Blasphemous | Working (DX11) | NVIDIA Smooth Motion must be off with the presenter; works with the BFI shader | v1.0.3 | Locked at 60 fps: Refresh rate + Lowest latency; Smooth Motion off in the NVIDIA app (with it on, the game closed and relaunched itself). Or the BFI shader at 120 Hz with Smooth Motion on |
| Guacamelee! 2 | Working (DX11) | Not tested | v1.0.3 | Standard setup; works with Special K (crashed at start before v1.0.3) |
| Jusant | Working; recommended with FG | Works (DLSS FG 2×): removes the engine's judder; Refresh cap + Automatic frame cap | v1.0.3 (FG: v1.0.13) | Game frame cap Refresh rate + Automatic frame cap + Frame pacing Lowest latency; NVIDIA Reflex on in the game's settings (also without FG; then `ReflexAlign=0`). With RenoDX, use the UE Extended mod (see notes) |
| Moons of Madness | Working (DX11) | Not tested | v1.0.3 | Half + Lowest latency (the engine stutters at Refresh + Smooth); the BFI shader at the game's locked 120 fps also works |
| Ori and the Blind Forest: Definitive Edition | Working (DX11, 32-bit), engine stutter | Not tested | v1.0.3 | `BFIPresenter.addon32`; Half + Lowest latency (a fast game: Smooth adds latency). At Refresh the game's own 60 Hz simulation stutters, with the presenter or the BFI shader |
| Celeste | Working (DX11 through FNA) | — | v1.0.5 | Steam beta "opengl" (the FNA build) + launch option `--graphics D3D11`, ReShade as `dxgi.dll`; game locked at 60 fps: Half |
| Wreckfest | Working (DX11) | Not tested | v1.0.3 | `DX11GamePresent=1` in `BFIPresenter.ini`: without it the game slowed to 5 fps within a minute |
| Silt | Working (DX11) | Not tested | v1.0.3 | Locked 120 fps, so the CRT shader's decay is the simpler choice. For the presenter, rename the Epic Online Services overlay `EOSOVH-Win64-Shipping.dll` (outside the game folder; `ReShade.log` names its path), else it crashes at start |
| The Rogue Prince of Persia | Working (DX11) | Not tested | v1.0.3 | Borderless (windowed) fullscreen, not exclusive fullscreen: leaving exclusive fullscreen hung or crashed the presenter |
| Alan Wake | Working (DX9, 32-bit) | — | v1.0.3 | `BFIPresenter.addon32` with the 32-bit ReShade 6.8+ (not DXVK: flickered); runs windowed. The frame caps hold since v1.0.27 (the 32-bit timing fix) |
| Lara Croft and the Guardian of Light | Working (DX9, 32-bit) | — | v1.0.3 | `BFIPresenter.addon32` with the 32-bit ReShade 6.8+; runs windowed |
| BAJA: Edge of Control HD | Working (DX11, 32-bit) | — | v1.0.3 | `BFIPresenter.addon32` with the 32-bit ReShade |
| Twelve Minutes | Working (DX11, 32-bit) | — | v1.0.3 | `BFIPresenter.addon32` with the 32-bit ReShade for DirectX 11 -- not through DXVK (flickered) |
| Burnout Paradise Remastered | Working (DX11, 32-bit) | — | v1.0.3 | `BFIPresenter.addon32`; works with the Luma HDR add-on |
| Dead Cells | Working (DX11, 32-bit) | — | v1.0.3 | `BFIPresenter.addon32` with ReShade 6.8 (6.5.1 with the Steam overlay crashed at start) |
| FlatOut: Ultimate Carnage | Working (DX9, 32-bit) | — | v1.0.3 | `BFIPresenter.addon32`; Refresh + Lowest latency (Half doesn't hold it at 60, and an NVIDIA Profile Inspector cap stutters) |
| Replaced | Working | Not tested | v1.0.9 | Crashes on the first start after installing, until ReShade has created `ReShade2.ini`; from the second start it runs. Good HDR + CRT look with AutoHDR (see notes) |
| Red Dead Redemption 2 | Working (Vulkan) | Not tested | — | Vulkan renderer; Vulkan layer, `BFIPresenter.ini` next to `RDR2.exe` |
| DOOM Eternal | Working (Vulkan) | Not tested | v1.0.3 | Vulkan layer without ReShade (the game didn't start with ReShade); `BFIPresenter.ini` next to `DOOMEternalx64vk.exe`; settings in the ini + hotkeys |
| PT-PC | Working (Vulkan) | — | v1.0.5 | Vulkan layer; ReShade only through its Vulkan layer (manager: Turn on), never as `dxgi.dll` and no DX add-on in the folder (crashed). With ray tracing on: Half + Lowest latency + Just-in-time release |
| Kena: Bridge of Spirits | Working | Not tested | v1.0.3 | Refresh rate + automatic frame cap (v1.0.16) |
| Need for Speed: Porsche Unleashed | Working (DX11 with the NFS5 Enhanced mod, 32-bit) | — | v1.0.17 | [NFS5 Enhanced](https://github.com/iArtorias/nfs5_enhanced) v1.2.0 (its Direct3D 11 renderer) with 32-bit ReShade and `BFIPresenter.addon32`; Refresh rate + Lowest latency; the CRT-Standalone shader for the full retro look |
| Legacy of Kain: Soul Reaver 1 & 2 Remastered | Working (OpenGL) | — | v1.0.3 | With DLSS 5: Half + Lowest latency. Without: Refresh + Lowest latency + Later release (Smooth stutters more) |
| Heretic II | Working (OpenGL, 32-bit) | — | v1.0.3 | `BFIPresenter.addon32` |
| DOOM 3: BFG Edition | Working (OpenGL, 32-bit) | — | v1.0.4 | `BFIPresenter.addon32`; NVIDIA profile: Vulkan/OpenGL present method = Prefer layered on DXGI swapchain (else about 30 fps) |
| The Curse of Monkey Island Remastered | Working (OpenGL) | — | v1.1.0 | The game is `bin\scummvm.exe`; the .exe in the main folder is only its launcher. ReShade as `opengl32.dll` and `BFIPresenter.addon64` go into `bin`. NVIDIA profile **for `scummvm.exe`**: Vulkan/OpenGL present method = Prefer layered on DXGI swapchain, else BFI runs but can't be seen ([notes](#opengl-games-v103)) |
| Clive Barker's Undying | Working (DX11 via dgVoodoo, 32-bit) | — | v1.0.3 | `BFIPresenter.addon32`; G-SYNC off for the game (Fixed refresh + VSync Force on), or Queue one refresh ahead |
| DARQ | Working (DX11, 32-bit) | — | v1.0.18 | `BFIPresenter.addon32`; v1.0.18 or newer (the game makes a second swap chain at start); ReShade's overlay may react late to the mouse and keyboard in this game, with or without the presenter |
| RPCS3 | Working (Vulkan) | — | — | Vulkan layer; `BFIPresenter.ini` next to the emulator's .exe. RPCS3 presents each frame twice (the overlay shows 120 for 60 fps). Killzone 2: automatic frame cap. inFamous (44–60 fps): Half, which stops the automatic cap switching between 30 and 60; v1.1.0 no longer gets stuck at 30 fps there. Realtime GPU priority isn't used: RPCS3 uses the compute queue family itself (v1.0.29) |
| Myst Online: Uru Live | Working (DX9, 32-bit) | — | — | `BFIPresenter.addon32` with the 32-bit ReShade 6.8+ |
| Monkey Island 2: Special Edition | Working (DX9) | — | — | The game caps its own frame rate: in `Monkey2.exe` (back it up first), replace the bytes `76 05 0F 57 C0 EB 06` with `89 C0 0F 57 C0 EB 06` |
| Neva | Working (DX11) | — | — | Standard setup |
| Star Wars: Episode I Racer (GOG) | Working (DX11, 32-bit) | — | — | GOG version (Direct3D 11); `BFIPresenter.addon32` with the 32-bit ReShade |
| Mortal Shell | Working | Not tested | v1.0.56 | Keep the GPU below 99 % (DLSS Performance), or Queue one refresh ahead on (see the notes); works with DLSS 5 |
| Half-Life 2 RTX | Working (Vulkan) | Not tested | — | Vulkan layer. RTX Remix renders in its own Vulkan process: `BFIPresenter.ini` goes next to `NvRemixBridge.exe` in `bin\.trex` (where `BFIPresenterVK.log` then appears), not next to `hl2.exe`; the Manager puts it there |

### More games tested

Also tested and working with the standard setup above. Their notes weren't recorded in detail, so the API and first working version aren't listed; DLSS 5 and frame generation are noted where tested.

| Game | Notes |
| --- | --- |
| Ashen | Standard setup |
| Assassin's Creed Unity | Standard setup. v1.1.0: recommended **Fill them with: Automatic** and **Keep the HUD still: Automatic**. The game has no motion vectors, so the presenter makes them from its depth and camera: filled flashes now follow the characters as well as the camera, and the HUD stays still. Small errors remain: shoes can flicker, clouds can show a streak, and markers placed in the world move a little. With RenoDX DLSS (`renodx-dlss.addon64`) it can freeze on a black screen while starting: end it in Task Manager and start it again. If it keeps happening, take that add-on out, start the game once, then put it back |
| Blade of Darkness (2021 remaster) | Standard setup |
| Blair Witch | Standard setup |
| Castlevania: Belmont's Curse (demo) | Standard setup |
| Cocoon | Standard setup |
| Crash Bandicoot N. Sane Trilogy | Standard setup |
| Days Gone | Standard setup (DX11). Frame warp uses the motion measured from the picture. Automatic frame rate cap: 40-48 fps at 4K, set to 59 (v1.0.79) |
| Dead Space (2023) | Standard setup; Frame pacing Lowest latency (about 37 ms from release to flash against about 44 ms with Smooth, v1.0.22). Refresh + automatic frame cap with Reflex's limit is the quickest: about 24 ms from frame start to flash against about 37 ms with the presenter's cap (v1.0.27). With the Ishimura patch, enable Reflex in `IshimuraPatch.ini`: with it off there, the automatic frame cap can't use Reflex's limit and falls back to the presenter's own cap. v1.0.39, ReflexAlign on by default: 0.09–0.19 frames missing a second at 34 ms from release to flash (0.22 without it); without frame generation -- OptiScaler's own frame generation, if switched on, halves the game to 30 real fps and feels sluggish |
| Dishonored 2 | Standard setup |
| FAR: Lone Sails | Standard setup |
| GRIS | Standard setup |
| Hades | Standard setup |
| Hollow Knight | Standard setup |
| Hotshot Racing | Standard setup |
| INSIDE | Standard setup |
| Jotun | Standard setup |
| Journey | Standard setup; at a resolution above the display's (e.g. 5120x2880 on a 3840x2160 display) BFI flickered before v1.0.33, which scales the frames to the window (`ScaleToWindow`) |
| Layers of Fear 2 | Standard setup |
| Legacy of Kain: Defiance Remastered | Works with DLSS 5 |
| Little Nightmares (Enhanced Edition) | Standard setup |
| Little Nightmares II (Enhanced Edition) | Standard setup |
| Mafia: Definitive Edition | Standard setup |
| Need for Speed (2015) | Standard setup |
| Observer: System Redux | Holds 120 fps at 4K: Refresh rate cap + Lowest latency |
| Planet of Lana II | Standard setup |
| Prodeus | Standard setup |
| REANIMAL | Works with DLSS 5 |
| Return to Monkey Island | Standard setup |
| RiME | Standard setup |
| Shadow Man Remastered | Standard setup |
| Silent Hill 2 (2024) | Works with DLSS 5 and FG 2× (Refresh cap) |
| South of Midnight | Refresh + automatic frame cap + Lowest latency (it can't hold 120; since v1.0.44 the frame start holds an even 60 with about 1 repeat every 15–20 s, 25 ms from release to flash); frame warp on with the game's motion vectors and Even pacing, `FrameWarpEvenPacing=1`, `FrameWarpMaxAhead=1.0`, `FrameWarpMinRate=60` (above 50, so its 30 fps cutscenes are left as rendered; lower values filled them); HDR: `AblGuardBudgetNits=250` (the sky flashed at 300) |
| Split Fiction | Standard setup |
| Spyro Reignited Trilogy | Standard setup |
| Stray | Standard setup |
| The Callisto Protocol | Standard setup. Frame generation off: Refresh cap + automatic frame cap holds 60 of 60 with just-in-time release, about 25 ms from release to flash. FSR frame generation through OptiScaler (v1.0.26, Async on, HUD fix off, `FramerateLimit = 0`): 60 of 60, about 28–34 ms, no flicker (peak highlights look slightly doubled with Variable MPRT). XeSS frame generation: bright lights flicker under BFI as in Returnal |
| The Dark Pictures Anthology: Directive 8020 | Works with DLSS 5 and FG 2× (Refresh cap). v1.1.0: frame generation held back by Reflex at the start is freed on a later try (48 to 60 fps). Its window can stop responding for some seconds while loading: wait |
| The Elder Scrolls IV: Oblivion Remastered | Works with DLSS 5; frame generation off (artifacts). Recommended since v1.0.79: the automatic frame rate cap set to 60 with frame warp's Even pacing, and Pace Reflex games itself on Automatic, the default ([notes](#the-elder-scrolls-iv-oblivion-remastered)) |
| The Last of Us Part I | Works with DLSS 5. Needs `TypedBackBufferDesc=1` (the default; it crashed without it). SCSKiller's recorder puts a `d3d12.dll` in the game folder that can crash the game together with OptiScaler, ReShade and BFI Presenter: turn off **Record while I play** for it. HUD steady with v1.1.0 |
| The Vanishing of Ethan Carter Redux | Standard setup |
| The Witcher 3: Wild Hunt (patch 4.04, DirectX 12) | Works with DLSS 5 and FG 2× (v1.0.19): Refresh cap with the automatic frame cap, or Half + Apply with Reflex's limit (60 of 60). Without frame generation (v1.0.73): the frame rate cap at 30 fps with Reflex's frame limit (the default) held 29.5–30.5 fps at 60–75% GPU; 40 fell to 32–33 in heavier areas. The automatic frame rate cap (v1.0.74) moves between 30 and 40 by itself; lower the textures if the frame rate collapses after some minutes (video memory: at 4K on a 16 GB card it passed its 14.2 GB budget after about 4 minutes in two v1.0.78 runs, and dropped from 30 to about 20 fps). Close launchers left open in the background: they take graphics card time and video memory too |
| Thief (2014) | Half + Smooth; with catch-up on (before v1.0.3) Smooth repeated and then skipped a frame about once a second |
| Tony Hawk's Pro Skater 1 + 2 | Standard setup |
| Trine 5 | Standard setup |
| Unto The End | Standard setup |
| Until Dawn (2024) | Works with DLSS 5 and FG: Refresh cap, or Half at \~30 rendered fps (60 of 60 flashes, \~30 ms more latency). v1.1.0: recommended **Fill them with: Automatic** and **Lowest latency**: good frame pacing, also with DLSS 5 neural rendering; no longer held at 10 fps without frame generation. v1.0.79, 4K, FG 2×: a steady 60 presented from 30 rendered, but motion still stuttered |
| Untitled Goose Game | Standard setup |
| Wreckfest 2 | BFI starts only with Resize the game to start BFI (`PresenterResize`, set by the Manager), or after changing the resolution once |

### Tested by users

Reported working by users on their own hardware, in [Post your successful game runs](https://github.com/artzox/BFI-Presenter/discussions/68) and in issues. Thanks to everyone who tested! Not retested here; the notes are theirs. To add a game, post it in that discussion with your GPU, display and anything you set.

| Game | Tested by | Notes |
| --- | --- | --- |
| Call of Duty: Advanced Warfare | [@JOnceTV](https://github.com/JOnceTV) ([#68](https://github.com/artzox/BFI-Presenter/discussions/68#discussioncomment-19580826)) | Runs very well, HDR |
| Control: Resonant | [@miguelbogea](https://github.com/miguelbogea) ([#26](https://github.com/artzox/BFI-Presenter/issues/26)) | DLSS frame generation works with G-SYNC off in the game's own NVIDIA profile (NVIDIA Profile Inspector; the NVIDIA app couldn't set it for this .exe) and ReLimiter removed: it read the display as G-SYNC and kept switching DLSS-G's mode. RTX 5070 Ti, LG G6 at 120 and 360 Hz. v1.0.63, RTX 5080 (driver 616.56): with G-SYNC off and Vertical Sync forced on, DLSS frame generation still drops to about 30 fps after a few seconds, also with v1.0.11; play without frame generation, with frame warp and **Also 16-bit float HUD** for its HUD |
| Death Stranding | [@Fischmann3000](https://github.com/Fischmann3000) ([#32](https://github.com/artzox/BFI-Presenter/issues/32)) | DLSS 5; Half at 144 Hz (72 fps) |
| DOOM: The Dark Ages (Vulkan) | [@katexpero2-gif](https://github.com/katexpero2-gif) ([#45](https://github.com/artzox/BFI-Presenter/issues/45)) | Vulkan layer. If the game or Steam runs as administrator (or User Account Control is off), register the layer for all users: the Manager's **All users** button (v1.0.12) |
| Elden Ring | [@mondhersmida87](https://github.com/mondhersmida87) ([#119](https://github.com/artzox/BFI-Presenter/issues/119)) | v1.0.38. With OptiScaler in the game, `HookOuterSwapChain=0` (another swap-chain add-on crashed it at start). At 360 Hz: multi frame generation 60 × 6 with Display Commander's limiter was steadier for them than the presenter's limiter |
| Horizon Forbidden West | [@JOnceTV](https://github.com/JOnceTV) ([#68](https://github.com/artzox/BFI-Presenter/discussions/68#discussioncomment-19600793)) | Smooth on an RTX 4060 Ti |
| Megabonk | [@HighPriest](https://github.com/HighPriest) ([#59](https://github.com/artzox/BFI-Presenter/issues/59)) | Standard setup |

Also confirmed by users: Pragmata with 3× frame generation at 240 Hz ([@NereusHixon](https://github.com/NereusHixon), [#72](https://github.com/artzox/BFI-Presenter/issues/72)).

**Open reports** (not working yet; logs welcome in the linked thread):

- Avatar: Frontiers of Pandora: starts with `HookOuterSwapChain=0`, but the game picture stays black ([@Josh6499](https://github.com/Josh6499), [#115](https://github.com/artzox/BFI-Presenter/issues/115)).
- Watch Dogs: doesn't start with BFI on ([@JOnceTV](https://github.com/JOnceTV), [#68](https://github.com/artzox/BFI-Presenter/discussions/68#discussioncomment-19580826)); no logs yet.

## HUD capture (v1.0.60)

How the HUD is kept still on filled and in-between flashes, with the game's own motion. **Since v1.1.0, Keep the HUD still: Automatic** (`HudAuto=1`, the default in a new ini file) does this by itself and already has what most of the games below need, so the switches named in the table are only for **By hand** (`HudAuto=0`, `HudCapture=1`). **Show what is held still** tints what is held.

| Game | Result | How the HUD is found |
| --- | --- | --- |
| The Witcher 3: Wild Hunt (DX12) | HUD perfectly steady | The game's HUD texture |
| God of War Ragnarök | Works; see-through parts better than with the 1.0.59 layer | The frame before and after the HUD |
| The Elder Scrolls IV: Oblivion Remastered | Works | The game's HUD texture |
| Onimusha: Way of the Sword | Works: the HUD doesn't move on in-between flashes | The game's HUD texture |
| Mortal Shell | As good as can be expected | The game's HUD texture |
| The Dark Pictures Anthology: Directive 8020 | Better; a faint glow along some HUD lines stays | The game's HUD texture |
| Control | Better (its crosshair added to the game's own HUD buffers) | The game's HUD texture |
| 007 First Light | Improved; grainy outlines around characters | The frame before and after the HUD |
| Ratchet & Clank: Rift Apart | Steady (retested with v1.0.63; earlier only partly) | The game's HUD texture |
| Exodus (demo) (v1.0.66) | Steady with its HUD curve, scale and move set and **Also what's drawn after it** on; the crosshair and in-scene markers move with the scene | The game's HUD texture, bent and scaled onto the screen, and what it draws after it |
| Control: Resonant (v1.0.65) | Steady with **Also 16-bit float HUD** on, prompts and button hints included (v1.0.65; before, they doubled), except a faint blue glow beside the button hints | The game's 16-bit float HUD texture, copied again after each later pass into it |
| Returnal (v1.0.73) | Works: its HUD held still, also where the game redraws it only now and then. With RenoDX, leave its **B8G8R8A8_TYPELESS** resource upgrade on ([notes](#returnal)). Prompts placed in the world move with the scene | The game's HUD texture |
| Assassin's Creed Unity (DX11) (v1.1.0) | Steady; markers placed in the world still move a little | The game's HUD texture |
| God of War (2018) (DX11) | Works; see-through parts held as rendered | The frame before and after the HUD |
| Indiana Jones and the Great Circle (Vulkan) | Steady, with and without frame generation (v1.1.0) | The game's own HUD layer |
| DriveClub-PC (Vulkan) | Only the speedometer and route arrow (the rest of its HUD is blended into the picture before the capture sees it) | The frame before and after the HUD passes |
| Silent Hill: Townfall (v1.0.61) | Much better: its button prompts steady, a faint trace now and then. With OptiScaler, DLSS's output isn't used for the HUD mask (its copy hung the GPU) | The game's HUD texture, and the frame before and after the HUD while that is empty |
| The Callisto Protocol (v1.1.0) | Better, not perfect: the ammunition ring on the weapon moves with the weapon in most frames; aiming no longer holds the picture still | The game's HUD texture, and the weapon's motion for what is shown on it |
| Dead Space (2023) (v1.1.0) | Better, not perfect: the crosshair is held still, the counter on the weapon moves with the weapon in most frames | The game's HUD texture, and what stands still in the picture |
| The Last of Us Part I (v1.1.0) | Steady | What stands still in the picture (a black shape in its HUD texture never shows) |
| Until Dawn (2024) (v1.1.0) | No issues seen | Automatic |
| Riven (2023) (v1.1.0) | No issues seen | Automatic |

## Per-game notes

### Shadow of the Tomb Raider

- Runs with OptiScaler and OptiFG (FSR 3.1) alongside the presenter: the only frame-generation setup confirmed working so far.

### Alan Wake 2

- **v1.0.28, 2×/3× frame generation, 4K:** Refresh + automatic frame cap (Reflex's limit), Pacing Smooth (Lowest latency skipped frames with frame generation's uneven delivery), Queue one refresh ahead with 3 presenter buffers, realtime GPU queue (Manager > GPU priority). Textures one level below the top: at the highest the game went over its video memory budget (about 13.5 GB on a 16 GB card) and the GPU stalled now and then. With MSI Afterburner's polling period at 5000 ms: no missed refreshes in 14 minutes.
- No issues found. The game calls exclusive fullscreen and changes HDR format several times at start-up; the presenter handles both.
- **v1.0.19, 3× frame generation (20 rendered, 60 presented): Reflex's limit now works and is far quicker.** Refresh + automatic frame cap: about 59 of 60 flashes with a new frame, about 39–42 ms from the game's frame start to the GPU finishing it. Half + *Apply with Reflex's limit*: 60 of 60 (Smooth) at about 43 ms. Half + Smooth with the presenter's own cap: also 60 of 60, but about 140 ms, because frame generation's frames wait behind the cap. The earlier Reflex numbers below came from the driver's limit, which counted the presenter's own presents.
- **Before v1.0.19, with 3× frame generation at about 20 rendered fps (60 presented): Half + Smooth (v1.0.16).** A new frame on 60 of 60 flashes (0.5% repeated) at about 99 ms from input to flash. Reflex's limit (Refresh with the automatic frame cap, or Half with *Apply with Reflex's limit*) repeated about 7% of flashes at about 130 ms; Half + Lowest latency repeated or skipped about a third.

### God of War Ragnarök

- **v1.0.79:** leave **Pace Reflex games itself** on Automatic: it isn't used here, and set to On it made the frame times uneven (the driver's Reflex works well in this game). A fixed frame rate cap of 40 or 45 fps was about three times more even than running free, with half the delay. The flicker in the menus with frame warp is gone.
- The game destroys and recreates its swap chain when loading a save. BFI pauses during loading and, since the later swap-chain fixes, resumes on its own without a resolution toggle.
- Load crashes and hangs in versions before v0.24 came from Steam's `gameoverlayrenderer64.dll` hook, which is injected even with the Steam overlay and Steam Input disabled.
- An RTSS 118 fps cap (left over from VRR) throttled the strobe to 118 Hz and flashed twice a second: remove it.
- With FG, frames reached the presenter at about 47 fps, so motion judders. Use Half for exactly 60, or play without FG.

* At about 100 fps, Smooth used to cost 20–30 fps against Lowest latency (it handed frame slots back only at the 60 lit picks); fixed in v0.79. Lowest latency + Refresh feels smoother at these frame rates; Half + just-in-time is the even option.
* Occasional flashes with DLSS 5 were \~30 ms GPU stalls the presenter's draw waited behind. Running Steam as administrator (realtime presenter queue, v0.81) removed them: 0 long holds in 126 s against 6 in 176 s.
- **v1.0.22 without frame generation: Line Reflex's frame limit up with the flash (`ReflexAlign=1`).** With the automatic frame cap on Reflex's limit, frames waited 1–14 ms before their flash depending on the launch (31–44 ms from release to flash); lined up they wait about 2 ms, about 31 ms every launch, with a repeated frame about once a minute or less.
- **v1.0.59 with DLSS frame generation: the HUD stays perfectly steady.** The game hands Streamline its HUD colour and transparency (and a HUD-less picture) only with frame generation on; frame warp moves the scene under the HUD and lays the HUD back on top (**Lay the HUD back on top**, with **Also with frame generation** on). Without frame generation it hands over nothing, and the HUD mask is used.

### Riven (2023)

- **Automatic frame rate cap, v1.0.77:** at 4K DLSS Quality it went from 60 to 36 fps in two steps and held 36 for the whole 3-minute log with the graphics card at 85–100%. If it runs slower than usual, check the video memory: with other programs open the game came close to its limit and froze for up to 0.3 s at a time.
- **Automatic frame rate cap (v1.0.74), Frame rate at 45:** moved between 30, 40 and 45 by itself (about 55% of a 10-minute run at 40, 13% at 45). At 40 the graphics card is at 85–99% in the heavier areas; short dips to 38–39 fps are borne at 40 rather than dropping to 30. Turning XeSS frame generation on makes it stand aside; off again, it carries on at the rate it had.
- Motion stutters whenever the frame rate isn't a steady 60 (it ran at 45–77 fps). Half plus settings that hold 60 give smooth motion; DLSS 5 off helps reach it.
- **With DLSS 5 at 4K (v1.0.18):** the game renders about 45 fps even at DLSS Performance, so it needs frame generation for a steady 60. The game has no DLSS frame generation of its own, and OptiScaler can't add it; **XeSS frame generation through [OptiScaler](https://github.com/optiscaler/OptiScaler) works**, limited to exactly 60 output frames. Very playable for a slow-paced game: 60 of 60 flashes, about 3% repeated, about 43 ms from release to flash. FSR frame generation through OptiScaler ran too, but XeSS frame generation felt quicker (it brings XeLL, Intel's low-latency mode) and had fewer artifacts, especially around the HUD. OptiScaler's HUD fix for FSR frame generation removes the HUD artifacts, but makes the game feel even more sluggish.
  - `OptiScaler.ini`:

    ```ini
    [Upscalers]
    Dx12Upscaler = dlss

    [FrameGen]
    FGInput = Upscaler
    FGOutput = XeFG

    [XeFG]
    IgnoreInitChecks = true
    HighResMV = auto
    ForceBorderless = true

    [Framerate]
    FramerateLimit = 60
    ```

    `FramerateLimit` paces the game through XeLL, so XeSS frame generation delivers exactly 60 a second; XeFG doesn't work in exclusive fullscreen, hence `ForceBorderless`.
  - The game's `Engine.ini` (`%LOCALAPPDATA%\Riven\Saved\Config\Windows\Engine.ini`): turn off DLSS's dilated motion vectors, which XeSS frame generation doesn't take:

    ```ini
    [SystemSettings]
    r.NGX.DLSS.DilateMotionVectors=0
    ```
  - Presenter: **Refresh rate** cap with the **automatic frame cap off**, Frame pacing Lowest latency. The presenter's own Half cap held XeSS frame generation's presents and the game window stopped responding for seconds at a time; at 72 frame-generated fps without the limit, motion stuttered (12 frames a second dropped unevenly).
- **v1.0.25: the presenter's frame limit instead of OptiScaler's.** Set `FramerateLimit = 0` in `OptiScaler.ini` (the rest as above) and keep **Frame limit for frame generation without Reflex** on (default) with the **Refresh rate** cap and **Lowest latency** pacing. The presenter recognises XeSS frame generation as 2× and holds the game to 30 rendered / 60 presented at 120 Hz, timed to the flash: 60 of 60 flashes in most seconds, about 38 ms from release to flash (about 43 ms with OptiScaler's limit). ReShade.log shows "frame generation without Reflex: 2x" and "frame limit for frame generation without Reflex on".
  - Edit `OptiScaler.ini` only with the game closed: OptiScaler writes its settings back on exit. With `HighResMV = true` saved there, XeSS frame generation stopped generating ("motion vector and depth resource resolutions must match" in OptiScaler.log); keep `HighResMV = auto`.
  - FSR frame generation through OptiScaler (v1.0.26, `FramerateLimit = 0`): the presenter counts the game's frames on FSR's swap chain and limits it, but FSR's own timing moves against the flashes now and then: 55 of 60 flashes on average (59–60 in 45% of seconds), about 33 ms from release to flash, against 46 of 60 (20%) with OptiScaler's `FramerateLimit = 60`. XeSS frame generation is steadier here. `ForceBorderless = true` in `OptiScaler.ini` also keeps the game from switching to fullscreen.
  - The game crashes on exit in OptiScaler (`_nvngx.dll` through its `dxgi.dll`), also in Obduction; not the presenter.

### Onimusha

- **v1.0.79: DLSS frame generation 2× reaches a full 60 and stays usable after the menu.** The driver's Reflex held it at 31 fps with the graphics card at 33%; with **Free FG when Reflex holds it** (on by default) it runs at 60. The game switches frame generation off in its menu; coming back, it is found again within about 3 seconds and runs at 60.
- About one flash per minute, each matching a game hitch of 33–244 ms. One burst of about a second when presents were briefly limited to about 63 Hz (likely a display-mode change at a transition).
- Ran at 43–46 fps, so Half never capped it; a steady 60 removes the remaining judder.
- **v1.0.19 with DLSS 5 and 2× frame generation (ShortFuse's DLSS 5 injector, or OptiScaler NR): Refresh rate + automatic frame cap.** It steps down with Reflex's frame limit to 60 presented / 30 rendered, a new frame on 60 of 60 flashes. Both injectors call the game's Reflex sleep twice per rendered frame, so the presenter gives the limit to the driver for these (ReShade.log: "the game calls its Reflex sleep 2 times per rendered frame"); pacing at the sleep call held it at 15 rendered fps or dropped 3–7 frames a second. The default `ReflexLimitAtSleep=1` is fine. Half + **Apply with Reflex's limit** works as well; Half with the presenter's own cap does not (see the next point).
- The game turns frame generation off in its menus, so the menu runs at about half the game's frame-generated fps (also without the presenter). With ShortFuse's injector at Half, frame generation sometimes stayed at 30 presented / 15 rendered after leaving the menu, until the menu was opened and closed again; Refresh with the automatic frame cap held 60. With OptiScaler NR frame generation stays on in the menus.
- OptiScaler NR keeps frame generation on in the menus, so the menus don't drop to half the frame rate (v1.0.21: 60 presented / 30 rendered in game and menus).
- **Recommended (v1.0.28): DLSS frame generation 2× forced through OptiScaler, not the game's own.** With the game's own frame generation, the switches between menus (off) and gameplay (on) still played badly in testing.
- **v1.0.38: BFI starts by itself with `PresenterResize=2`** (the Manager sets it for this game). The game creates its swap chain at 1080p, then once more at 4K, and never resizes that one, so BFI used to wait until the game was switched to windowed and back.
- **v1.0.38, most responsive: no frame generation, no OptiScaler.** On an RTX 5080 at 4K the game holds 60 real fps (GPU 13–15 ms a frame). With 2× frame generation the 60 shown frames are 30 real plus 30 generated (GPU frame time 33 ms in the logs), which feels slow.
  - Without OptiScaler the game calls its Reflex sleep once per frame, so the presenter paces it there (`ReflexLimitAtSleep=1`, the default): frames waited about 0.3 ms in the GPU queue, against 18–23 ms with the driver's limit, which OptiScaler's second sleep call forces. Without frame generation the menus don't drop to half the frame rate either, so OptiScaler isn't needed.
  - `AutoFramesAhead=0` with `MaxFramesAhead=1`: the automatic setting moved to 2 after a menu, which felt noticeably slower.
  - `ReflexAlign=1` (on by default since v1.0.39) cut about 4 ms (34.7 against 38.8 ms from release to flash) at the cost of a few more repeated frames; `ReflexAlign=0` (the coarse alignment) is the smoother of the two. v1.0.39: 0.54 frames missing a second, 37.3 ms, 1.2 flashes a minute (the game's render time swings 9–41 ms, so ReflexAlign keeps a wider margin).
  - Delete `OptiScaler.ini` from the game folder too when OptiScaler is removed: the presenter takes it as OptiScaler being there.
- **With OptiScaler and REFramework, switching DLSS frame generation in the game's menu can freeze the game** after a few switches, also without BFI Presenter (a lock between REFramework, OptiScaler and Streamline). Set frame generation before starting the game. Since v1.0.38 the presenter no longer makes the first switch freeze.

### Silent Hill: Townfall

- **For the least delay (v1.0.79):** no frame generation and no interpolation, the frame rate cap at 40 or 45 fps with frame warp's Even pacing, and DLSS one step lower if the graphics card is full. Interpolation shows the picture about 50 ms later.
- The game has no frame generation; XeSS frame generation (XeFG) with XeLL through OptiScaler works: 60 shown / 30 rendered a second at the Refresh rate cap with the automatic frame cap (v1.0.37).
- **Load ReShade itself, not through OptiScaler:** ReShade as `dxgi.dll`, OptiScaler as `d3d12.dll`, `LoadReShade = false` in `OptiScaler.ini`. With OptiScaler loading `ReShade64.dll`, XeFG created the real swap chain on a GPU queue ReShade hadn't wrapped (ReShade.log: "Skipping swap chain because it was created without a proxy Direct3D device"), so neither ReShade's effects nor BFI ran.
- **OptiScaler only works here as `d3d12.dll`.** Under its other names (`winmm.dll`, `version.dll`, ...) OptiScaler loads, but ReShade as `dxgi.dll` doesn't. SCSKiller's recorder also puts a `d3d12.dll` in the game folder, so turn off **Record while I play** on Townfall's page in SCSKiller.
- **Frame pacing: Smooth, not Lowest latency** (`FramePacing`), with XeSS frame generation and with DLSS 5 at 2×: the generated frames arrive unevenly, and Lowest latency drops the late ones, which shows as stutter. Smooth shows every frame once, in order, for about one refresh more delay.
- v1.0.39 keeps 1.0.38's timing for XeSS frame generation (frames held to the strobe cycle made it worse here: 4.7 frames missing a second against about 1 with Lowest latency); Smooth stays the better choice (0.09 missing a second, about 43 ms from release to flash).

### Resonance: A Plague Tale

- Needs NVIDIA Vertical Sync Force on: with “Use the 3D application setting” the driver ignored the presenter's VSync after a few seconds (hundreds of presents per second, tearing).
- With Force on, a growing present queue made the driver throttle the game; Queue one refresh ahead (v0.19) fixed it.
- Reflex off measured slightly better: 52 vs 49 fps and 3.5 ms less delay to screen.
- Runs at about 50 fps, so expect judder unless settings reach 60.

### Ratchet & Clank: Rift Apart

- **Set the game to exclusive fullscreen.** In borderless/windowed mode it fell to 15–23 fps as soon as BFI started (the game's render submit took 40–60 ms a frame), with occasional stretches at 60 after a load.
- **Frame generation off.**
- **BFI starts only after the game resizes its swap chain:** change the resolution once in the game's settings (and back).
- Recommended (v1.0.16): Half + Lowest latency, slightly steadier; Refresh rate + Lowest latency with the automatic frame cap on (the defaults) works well too.

### Exodus (demo)

- v1.0.66, RTX 5080, 4K, DLSS: the game draws its HUD flat into its HUD texture and shows it on the screen smaller and slightly bent, and draws two icons at the bottom left straight onto the frame afterwards. With **Capture the HUD from the game's drawing** on, set under it: **HUD curve** 0.075, **HUD scale across** 0.919, **HUD scale down** 0.922, **HUD move right** 1.47 %, **HUD move down** 0.18 % (`FrameWarpHudCurve=0.075`, `FrameWarpHudScaleX=0.919`, `FrameWarpHudScaleY=0.922`, `FrameWarpHudMoveX=1.470`, `FrameWarpHudMoveY=0.180`), and **Also what's drawn after it** on. The HUD then stays still with frame warp; the crosshair and the markers in the scene are drawn into the scene and move with it.
- **Motion blur** can't be turned off in the game's settings. To turn it off: press Win+R, type `%LOCALAPPDATA%\Exodus (Demo)\Saved\Config\Windows` and press Enter, open `Engine.ini` in Notepad, and add under `[SystemSettings]` (add the header if it isn't there):

  ```
  [SystemSettings]
  r.MotionBlurQuality=0
  r.DefaultFeature.MotionBlur=0
  ```
- **Each time the game starts, turn DLSS off and on again once** in its settings: until then frame warp measures the motion from the picture instead of using the game's motion vectors.
- Letterboxed cutscenes pause frame warp (**Pause frame warp in letterboxed cutscenes**, on by default), as intended.
- With **CRT-Standalone** (v1.0.71): without **Apply CRT-Standalone after frame warp**, turn on **Snap moves** (up and down to the scanline width, across to the mask's width) — moved flashes otherwise show fine diagonal lines (the scanlines moved by fractions of a pixel). The hand-off keeps them still too, but together with frame warp it took the game from about 45 to 31–33 fps at 4K here; each alone costs about 4–6 fps. **Soften uncertain fill** at 0.5 hides the outline copies beside moving things, and **Also what's drawn after it** works with it since v1.0.71.

### Control: Resonant

- **v1.0.79: DLSS frame generation works**, at Refresh rate with the automatic frame cap. The driver's Reflex counted the presenter's own presents and held the game at about 30 fps with the graphics card half idle; **Free FG when Reflex holds it** (on by default) switches its low latency mode off meanwhile: 69 fps in the same spot with no cap.
- v1.0.64, RTX 5080, 4K: without frame generation the game can't hold 60 fps. At Refresh with the automatic frame cap it ran 37–57 fps with the graphics card at 99%: refreshes missed in most 10-s windows (up to 115), and the strobe flickered, with frame warp and with Queue one refresh ahead. The presenter's own share was 1–1.5 ms per frame.
- **DLSS Balanced and Quarter** (30 fps at 120 Hz): the card at 79–91%, no missed refreshes in 10 minutes, with frame warp's interpolation (even pacing) and with filling missing frames alike. DLSS Quality ran past the game's video memory budget: 6–20 fps until it was lowered.
- Best feel (v1.0.65): **Quarter** with frame warp's **interpolation** and **Apply with Reflex's limit**. With Reflex's frame limit the game's frame took 12–17 ms from its start to the present; with the presenter's own cap about 92 ms at the same 30 fps. Filling missing frames instead feels more responsive (interpolation shows each frame one frame later) but moves more choppily; with **Even pacing** on, turning **Ease off as the motion slows** off made it steadier.
- Also possible (v1.0.71), on a faster card or with more headroom: **Custom** cap with `CapDivisor=3` (40 fps at 120 Hz) and frame warp with **Even pacing**. Quicker to respond than the Quarter cap, and 40 fps doesn't divide into the 60 Hz strobe, so Even pacing is what keeps its frames moving evenly. On the RTX 5080 at 4K, DLSS Balanced, the card ran at about 90% but now and then reached 100%, and the game then fell to single-digit fps for a moment -- as with DLSS Quality going past the game's video memory budget (above).
- **Frame rate cap (v1.0.73): 35 fps with Reflex's frame limit** (the default) and frame warp's Even pacing. The game held 35 fps at 1 frame ahead with the graphics card at 91–100%, about 12–15 ms from its simulation to the present. With the presenter's hold at the frame start instead, about 85 ms at the same 35 fps. If the card reaches 100% often, 33 fps leaves more headroom.
- Turn on **Also 16-bit float HUD** under **Capture the HUD from the game's drawing**, so frame warp keeps the HUD still. Since v1.0.65 its prompt boxes and button hints too (they are added to the HUD texture in later passes); a faint blue glow beside the button hints still moves. **Ease off when the controller and mouse let go** (v1.0.64) reads a DualSense directly here.

### Clive Barker's Hellraiser: Revival

- **Recommended (v1.0.79, full game, 4K, DLSS), one of these two:**
  - **With DLSS frame generation: Refresh rate + automatic frame cap.** It holds a steady 60 (30 rendered) with the graphics card at about 40%. It works since v1.0.79.
  - **Without frame generation: Game frame cap Frame rate, set to 60, with Automatic**, and **frame warp with Even pacing**. It moves between 36 and 45 fps as areas get heavier. Leave **Pace Reflex games itself** on Automatic: where the driver's Reflex holds the game back it brought 43 to 52 fps. Lower DLSS one step if the graphics card stays full.
  - With either: the **HUD capture** settings below, and the **CRT hand-off** if you use CRT-Standalone with frame warp.
- The game crashed once right after starting with frame generation in a test build of v1.0.79; not since, in three runs, but the cause isn't known for certain.
- **The demo** (v1.0.72 test build, 4K, DLSS, Reflex, RenoDX, without frame generation): **Refresh rate with the automatic frame cap**. The game's Reflex reports say a frame takes about 4 ms, but uncapped it holds only 67–109 of 120 fps, so the cap steps down to one game frame per strobe cycle (60 fps) and its tries at Refresh rate keep failing, as they should.
- **Frame warp** (fill missing frames) is worth having on in the demo: at the 60 fps cap the game still missed about one strobe cycle every 2 seconds (up to 18 a second in heavy scenes), and frame warp filled 1,068 of 1,101 in 30 minutes with the game's own motion vectors and depth, for about 0.05 ms of the presenter's time per refresh. Camera cuts the game flags are left as they are.
- The automatic frame cap works only while BFI is on: with BFI off (e.g. at the start) it waits, and it picks up as soon as BFI is switched on (logged since v1.0.72).
- **The full game, v1.0.72: Custom cap at 3 refreshes per game frame (40 fps at 120 Hz) with frame warp's Even pacing.** At 60 fps the full game drops frames in heavier areas whatever the DLSS setting (its own CPU stalls and render thread, not the GPU), which shows as frame-time spikes; at 40 fps it holds steady, with room for DLSS Quality. Frame warp rather than interpolation: interpolation waits for the next frame, about 40 ms behind at 40 fps.
- **Frame rate cap (v1.0.73): 45 fps with frame warp's Even pacing, held by the presenter at the frame start** (turn off **Hold it with Reflex's frame limit**). The game held 45.0 fps at 1 frame ahead (dips to 41–44 with the graphics card at 98–100%). Reflex's frame limit stuttered here. The game's own frame times vary by more than a strobe cycle, so about one flash a second still shows a frame a cycle early or late; Even pacing evens most of it out. At 50 fps the card was at its limit and frames ahead went to 2.
- **Automatic frame rate cap (v1.0.77), Frame rate at 60, with frame warp:** moves between 36, 40 and 45 fps by itself, in one or two steps when an area gets heavier. 40 and 45 are as even as 36 while the graphics card has room. Before v1.0.77 it stayed at a rate too long with the card full, and could stay at 36 for good.
- **Earlier setups (v1.0.76, full game, 4K, DLSS):** the game's own frame times have spikes (its CPU stalls and streaming), so pick one of these two:
  - **With frame warp:** Frame rate cap at **45 fps**, frame warp (fill missing frames) with the game's own motion, the **HUD capture** settings below and the **CRT hand-off** for CRT-Standalone. Frame warp fills the flashes the 45 fps leaves on the 60 Hz strobe. It needs GPU headroom: preparing the game's motion takes 1.7–2.7 ms a frame at 4K, so at 60 fps the game drops to 49–56 fps with it.
  - **Without frame warp:** **Refresh rate** + **Automatic frame cap** (steps down to 60 fps), Frame pacing **Smooth** with **Catch up after a hitch** (`SmoothCatchUp=1`). In a 52 s test it showed 7 repeated flashes, all in one hitch, and none otherwise. With **Lowest latency** the game is released only 18–20 ms before its flash, which leaves 0–2 ms for its spikes: 0.4–1 repeated flashes a second at a full 60, and bursts of 4–11 a second in heavier areas.
- **HUD:** the game hands over no HUD-less picture without DLSS frame generation, so turn on the **HUD capture** and, under it, **Find full-screen passes drawn indexed** (`HudCaptureIndexedPasses=1`), then **restart the game** -- the HUD is found only from the next start. Without it the HUD capture finds nothing here and the HUD moves with the picture. Works with `r.HDR.UI.CompositeMode` at 0 or 1.
- If the frame pacing feels uneven at a steady 60 fps, try unticking **Hold at the frame start** in the automatic frame cap settings (`AutoCapAtFrameStart=0`) and see how it feels: the cap then holds the game at its Present, as the Half cap does, for a few ms more latency.
- **HDR:** add these lines to the game's `Engine.ini` (in its `Saved\Config\Windows` folder under `%LOCALAPPDATA%`), under `[SystemSettings]` (add the header if it isn't there):

  ```
  [SystemSettings]
  r.AllowHDR=1
  r.HDR.EnableHDROutput=1
  r.HDR.Display.OutputDevice=3
  r.HDR.Display.ColorGamut=2
  r.HDR.UI.CompositeMode=1
  ```
  and with RenoDX's **Unreal Engine Extended** mod, set it to **Fix Native HDR** in its settings in ReShade.

### Returnal

- **v1.0.79: DLSS frame generation works**, at Refresh rate with the automatic frame cap. **Not with RenoDX:** the generated frames lose the bright highlights the real ones have, so white parts such as the suit flicker. It happens with BFI off as well, and not without RenoDX: use one or the other.
- **v1.0.39, ReflexAlign:** where the game's frames finish doesn't always follow the frame start, so in some sessions ReflexAlign went round the strobe cycle (−72 ms, +188 ms); since 1.0.39 it then switches off for the session. With it settled: 1.03 frames missing a second, 32.9 ms from release to flash, 27 flashes a minute (1.0.38: 1.13, 33.2 ms, 39). With RenoDX's DLSS 5 neural rendering add-ons loaded the GPU load is high; try without them if flashes bother you.
- Before v1.0.79, FG off: frame generation caused menu freezes and flickering UI elements, and with v1.0.13 bright highlights flicker under BFI (the lit refresh mixes real and generated frames unevenly).
- v1.0.19: the presenter applies Reflex frame limits in the game's Reflex sleep call, including the game's own 16,666 µs limit, so they no longer collapse it (the driver's limit counted the presenter's own presents). Before: any Reflex frame limit collapsed the game to 7–8 fps, including the game's own 16,666 µs limit, which it switches on and off by itself. From v1.0.14 the automatic frame cap notices the collapse, takes the limit out (the game's own too) for the rest of the session and caps with the presenter instead: a steady 60 fps without FG. Without a Reflex limit nothing paces DLSS-G here, which is another reason to keep FG off.
- Remaining flashes (about 5 per minute) coincide with the game's own GPU hitches of 100–276 ms. Buffer reuse (v0.27) removed the presenter's own GPU stalls.
- A realtime GPU queue needs Steam itself run as administrator (v0.81); not yet measured in this game.
- **HUD capture (v1.0.73):** the game draws its HUD into a 4K texture of its own (with `r.HDR.UI.CompositeMode=1` in `Engine.ini`), but only when something on the HUD changes: looking at the ground it redrew it twice in 10 s. Since v1.0.73 the last copy is used until the game draws into it again. With RenoDX, leave its **B8G8R8A8_TYPELESS** resource upgrade on: turned off, as advised here before v1.1.0, the picture goes dark at low health, and the HUD is captured with it on as well. The window over an object (e.g. "Proximity Translocator") is drawn into the scene, not the HUD texture, so it moves with the world. A green or magenta flash at the start of a session is the game's scene copy being tried and dropped (with RenoDX it doesn't match the frame). Don't add Unreal's Slate settings (`Slate.EnableRetainedRendering=0` and the like) to `Engine.ini`: with them, closed menus stayed over the picture as held parts.
- **Change frame generation only from the main menu, or restart the game after changing it.** Turning it off during play left the game's own GPU work at 45–110 ms a frame (10–12 ms before), at 15–25 fps, until a restart; turning it on again made it worse. The same happens without the presenter (v1.0.20 and v1.0.21).

### Pragmata

- **v1.0.79: frame generation reaches a full 60.** The driver's Reflex held 2x DLSS frame generation at 52-53 fps with the graphics card at about 75%; with **Free FG when Reflex holds it** (on by default) it runs at 60, checked twice in one session. Frame generation still hands its frames over in bunches at times (up to half of the flashes repeated with Lowest latency pacing, with and without this), so use **Smooth** pacing with it, as below.
- **v1.0.39, no frame generation, ReflexAlign:** ReflexAlign moved the frame start 27 ms within a minute without the frames following it, so it switches itself off for the session ("alignment went round the strobe cycle" in `ReShade.log`). After that: 0.40 frames missing a second, 36.5 ms from release to flash (38.5–38.8 ms before).
- Uses REFramework (loads as `dinput8.dll`); its harmless memory-probe exceptions appear at the top of `BFIPresenter_crash.txt`.
- Steam's overlay hooks on Present and ResizeBuffers1 hung and crashed the game until v0.34, which calls DXGI directly past them.
- **BFI starts only after the game rebuilds its swap chain**, also with frame generation on: turn on **Resize the game to start BFI** (`PresenterResize=1`, v1.0.31; the Manager sets it for this game), or change the resolution once in the game's settings (and back), or switch the display mode to windowed and back to borderless.
- **Before v1.0.19, with frame generation: Half + Frame pacing Smooth (v1.0.16).** With DLSS FG at about 30 rendered fps, every flash showed the next generated frame (60 of 60 a second), at about 108 ms from the game's input to the flash.
- Refresh rate + Smooth is the next best: also 60 of 60, but frame generation delivers about 65 a second, so about 5 a second are dropped (small skips), at about 117 ms. Refresh + Lowest latency repeated a frame on about 40% of flashes.
- **v1.0.19: the automatic frame cap holds Refresh with frame generation.** The collapse under Reflex frame limits (50 → 8 fps) came from the driver counting the presenter's own presents; the presenter now applies the limit in the game's Reflex sleep call. 2× frame generation: 60 presented from 30 rendered, 57–60 new frames a second, about 21–28 ms from release to flash; 3× at Half with Reflex's limit: 60 of 60 from 20 rendered, about 23–30 ms. Earlier, Half + Smooth was the recommendation.
- **With frame generation use Smooth pacing (v1.0.28).** DLSS frame generation hands its frames over evenly in some sessions and in bunches in others (three within a few ms, then a gap), with no change in settings: with Lowest latency the same setup showed 60, 25, 37 and 59 new frames a second in four sessions. Lowest latency shows only the newest frame of a bunch; Smooth shows each one in order (40–58 a second in the same bunched session, against 20–30), for about one strobe cycle more latency. Refresh cap with the automatic frame cap, or Half with Apply with Reflex's limit; 2× is easier on the pacing than 3×.
- **Remove ShortFuse's DLSS 5 add-on:** even set to off, it made DLSS frame generation deliver its frames in bunches (three within a few ms, then a 40 ms gap), so only 20–45 new frames a second reached the flashes.
- Before v1.0.14, DLSS Frame Generation dropped to about 15 base fps (shown as 30) with the presenter, because Reflex pacing misread the presenter's presents. OptiScaler limited the frame rate in a v1.0.15 test.

### The Elder Scrolls IV: Oblivion Remastered

- **Recommended (v1.0.79, 4K, DLSS, no frame generation):**
  - **Game frame cap: Frame rate, set to 60, with Automatic** and **Hold it with Reflex's frame limit** on (the default). It runs at 60 indoors and moves between 40 and 48 outdoors.
  - **Frame warp with Even pacing**, **Edge dilation** 1-2 (**Self-tune** settled there; 10 is far too much), and **Capture the HUD from the game's drawing** on.
  - **Pace Reflex games itself: Automatic** (the default). The driver's Reflex held the game back: 34 fps with it, 49 with the presenter's pacing in a standing test. In play it switched itself on when the game fell short, and 40, later 45 fps held.
  - **CRT hand-off** if you use CRT-Standalone with frame warp; it costs less than before.
  - Close other programs that use video memory (e.g. a browser): the game is close to its limit at 4K.
- **Frame generation off.** It is very buggy in this game and shows a lot of artifacts.
- **Automatic frame rate cap (v1.0.74), Frame rate at 45:** moved between 40 and 45 by itself (about a third of the time at 45 in a 7-minute run), now and then trying 48 and going back. 45 is at the edge here (42–47 fps with the graphics card at 77–85%: the game's CPU side), so it steps down to 40 in heavier spots and up again after 15 s with room. Frequent hitches in this game don't drop the rate on their own.
- **Automatic frame rate cap, v1.0.78:** outdoors the game itself falls to 29–35 fps with the graphics card at 65–75%, so the cap goes to 30 there, tries 36 now and then and goes back. The same with a fixed 45, so it isn't the cap.
- **Frame rate cap (v1.0.73) with Reflex's frame limit (the default):** 10–24 ms from the game's simulation to its present. Outdoors and in towns the game is limited by the CPU (29–37 fps under a 40 fps cap with the graphics card at 63–78%), so use 30 there; 40 holds in lighter areas.
- **Without frame warp (v1.0.17): 2 frames per cycle with Half + Frame pacing Smooth + Apply with Reflex's limit**, especially with DLSS 5. Just-in-time release is at its limit most of the time here: the game's frames take nearly the whole cap interval, so there is no room left to release them later, and Reflex's own frame limit paces them more evenly.

### Control

- Needs G-SYNC off. With it on, the display held 120 Hz in light scenes but dropped to 90–104 Hz once the game fell to about 52 fps (GPU near its limit): VRR followed the presenter's slightly late presents and the strobe flickered. G-SYNC off fixed it (v0.54); the G-SYNC-off freeze seen around v0.11 no longer happens.

### Resident Evil 4 (2023)

- **v1.1.0: starts again in SDR.** With REFramework and Steam's overlay, the game stopped at its start when the presenter switched its SDR picture to HDR10 (`SdrToHdr=1`, the default).
- After Alt+F4 the process once stayed open and had to be ended in Task Manager (v1.1.0, with REFramework, RenoDX and OptiScaler's files in the folder); whether the presenter has a part in it isn't known. Quit from the game's menu.
- With OptiScaler loaded, the GPU hung after a while (device hung, at either presenter queue priority). With OptiScaler removed and only ReShade, no hangs so far.
- Crashed on its first frame inside Steam's Present hook until v0.39.
- Runs at about 47 fps, so Half leaves about 12 lit refreshes per second repeating a frame unevenly, seen as flashes and judder. **Quarter** (a steady 30) shows every frame lit exactly twice and removes them.
- Loads REFramework (as `DINPUT8.dll`); its harmless memory-probe exception appears in `BFIPresenter_crash.txt`.

### Marvel's Spider-Man 2

- **Recommended: without frame generation and without ray tracing**, for the smoothest and cleanest picture. Set the game to **exclusive fullscreen**: BFI then starts with the game and there are no issues. By the frame rate the game holds: below 120, Half + Lowest latency (or Smooth); close to 120, Refresh rate + Lowest latency with the automatic frame cap.
- **With frame generation: borderless** (the game's "Fullscreen" option, not "Exclusive fullscreen"), and **change the resolution once in the game's settings (and back) to start BFI**. Refresh rate with the automatic frame cap (v1.0.20): 3× held 120 presented from 40 rendered, and when the game dips the cap steps down with Reflex's frame limit.
- **Frame generation in exclusive fullscreen doesn't work with the presenter:** it locks at 30 presented / 15 rendered, with the GPU idle most of each frame and frame generation stalling for seconds at a time. Without the presenter it runs fine there.
- Ray tracing is very heavy, even on an RTX 5080.

### Sifu

- DirectX 11 game, runs through the add-on's own presenter. Use a borderless window.

### God of War (2018)

- **v1.0.79, 4K, DLSS, frame rate cap:** **45 fps with Even pacing off** holds best (graphics card at 87-90%), about 47 ms from frame start to flash. **40 fps with Even pacing on** is the most even. At Refresh rate it ran at 50-56 fps with the card full, about 64 ms. The automatic cap moves between 40 and 45.
- DirectX 11 game, runs through the add-on's own presenter. Use a borderless window.
- **v1.0.58: frame warp and interpolation take the game's own motion vectors and depth** from its DLSS calls (DLSS Quality tested), with the DLSS 5 DX11 bridge loaded or not. Before, DX11 games used the motion measured from the picture. If the overlay still shows warp after switching to interpolation mid-session, restart the game.
- **Reflex: turn it on (with markers) in the game's menu.** From v1.0.58 the presenter picks it up on its own (`DX11GamePresent` automatic) and the frame limit runs at the game's Reflex sleep.

### No Rest for the Wicked

- Froze on a resize after a one-second loading pause: the presenter dropped the frames it held and the game waited forever for a frame slot. Fixed in v0.61.

### Mirror's Edge Catalyst

- DirectX 11. Crashed on exit in exclusive fullscreen; works in a borderless window.
- **With Windows Auto HDR, lower Gain (below 1.0) or Auto HDR's intensity** (Settings > Display > HDR). The game's large, very bright areas (white rooftops and sky) push the lit refresh high enough to trigger the TV's own ABL, which shows as flicker. The game's swap chain is SDR, so the presenter outputs SDR and Auto HDR expands it afterwards: the ABL guard only works on HDR output and can't see it, and its budget has no effect here (v1.0.20).

### Grip

- Didn't load with v0.64 (the add-on unregistered itself when the engine reloaded ReShade). Fixed in v0.65.

### Prince of Persia: The Lost Crown

- Unity game held at 60 fps in every mode before v0.64, because frame slots came back only at the 60 lit picks. Runs at 120 since.

### ABZÛ

- Lit refreshes sometimes repeated a frame and then skipped one, when the expected frame finished a moment after the pick. v0.66 waits up to 3 ms for it.

### The Midnight Walk

- **DLSS needs an `Engine.ini` edit.** Without it the game's DLSS options have no effect (the engine stays on its own anti-aliasing). Add at the bottom of `%LOCALAPPDATA%\TheMidnightWalk\Saved\Config\Windows\Engine.ini`:

  ```ini
  [SystemSettings]
  r.TemporalAA.Upscaler=1
  r.AntiAliasingMethod=4
  r.NGX.DLSS.Enable=1
  r.Streamline.InitializePlugin=1
  r.Streamline.DLSSG.Enable=1
  t.Streamline.Reflex.Enable=1
  r.FidelityFX.FSR3.UseNativeDX12=1
  r.FidelityFX.FSR3.UseRHI=0
  ```

  `r.AntiAliasingMethod` defaults to 2 (TAA), which is why the upscalers do nothing.
- **Recommended (v1.0.15): Half + Apply with Reflex's limit + Frame pacing Lowest latency**, no in-game limit, frame generation off, DLSS Balanced. 1.7% of flashes off-cadence against 15.6% with the presenter's own Half cap (the engine hands frames over too irregularly for just-in-time release), ~35 ms release to flash. The engine's frame delivery is the reason: in most games leave the option off.
- **Alternative (v1.0.14):** the game's own 60 fps limit (it sets Reflex's frame limit), frame generation off, DLSS Balanced; presenter Game frame cap Refresh rate, Automatic frame cap on, Frame pacing Lowest latency, automatic frames ahead. A new frame on about 98% of flashes, ~36 ms release to flash. Uncapped, the engine hands over frames unevenly even at a full 120 fps (about half the flashes repeat or skip), and heavier DLSS modes (Quality, DLAA) vary more from frame to frame, so repeat/skip pairs come back.
- Smooth with the v1.0.3 default (`SmoothCatchUp=0`) shows every frame once at 60: no repeats or skips, against about one of each a second with catch-up on.
- Camera-rotation judder that remains in every mode is the game's own. Half + Lowest latency is the best combination; v0.69 releases the game in time for the lit refresh (frames \~5 ms old when shown).

### Cuphead

- Light enough for Later release: frames take \~1.5 ms, so the game is released \~3 ms before each refresh instead of 8.3 ms. Release to display went from 16.7 to 11.3 ms, with no extra repeats.

### Obduction

- Frames need \~4 ms CPU plus GPU time, so at Half they finished right at the pick: repeat-then-skip at Half, frames held 1 then 3 cycles at Quarter. Just-in-time release (v0.75/v0.76) cut uneven lit refreshes at Half to 0.3 %.
- Brief flashes were the driver stalling the game's frame copy for 50–70 ms while the presenter waited on a lock. Fixed in v0.77.
- Lowest latency + Refresh at 120 fps has \~7 ms less latency than Half + just-in-time (16.7 vs 23.8 ms release to display).

### Hades II

- **Without RenoDX, BFI starts only with Resize the game to start BFI** (`PresenterResize=1`, v1.0.31; the Manager sets it for this game): the game never resizes its swap chain on its own, and BFI waits for that. RenoDX's swap chain upgrade did the resize for it. Changing the display mode once also works.
- At 5K DSR the GPU was at its limit at 120 fps: dips to 94–112 fps and uneven lit refreshes. At 4K it holds \~118 fps cleanly.
- The "does not match the strobe" warning was on permanently at 120 fps until v0.78.

### Indiana Jones and the Great Circle (Vulkan)

- **v1.1.0:** the HUD stays still, and the frame rate cap holds: the game presents from three threads, and ran at 47 fps under a 36 fps cap. **Without frame generation BFI still pauses often** at 4K on a 16 GB card: video memory is at its limit there, and the presenter's queue gets no priority because the game uses the compute family itself. Use 2× frame generation, or lower **Texture Pool Size** first.
- **v1.0.79:** 2x frame generation holds a steady 60 with the frame rate cap too, not only at Refresh rate, and is found again within seconds after the game's menu, where it is switched off. Without frame generation the automatic frame rate cap settled at 40-45 fps (47-49 uncapped, 4K, ray reconstruction).
- **Recommended: keep video memory below the budget, with headroom.** Lower **Texture Pool Size** (and DLSS Performance at 4K on a 16 GB card) until the game stays a few hundred MB under the budget Windows gives it; Ctrl+Shift+K writes the use and the budget to `BFIPresenterVK.log`, and the presenter warns in the status box when the game goes over. Over the budget the GPU stalls now and then: presentation slows, the swap chain gets rebuilt again and again (automatic recovery), frame generation drops its generated frames and the Reflex frame limit is lost, with BFI flickering. Then 2× frame generation + Refresh rate cap + automatic frame cap, 3 presenter buffers.
- Flashes 10–20 times a minute at Half, more at Refresh: with the GPU fully loaded, the presenter's draw sometimes misses its vblank and the present call blocks a refresh. Frame generation doesn't help.
- Queue one refresh ahead (VK 0.8.2) doesn't hold here: the NVIDIA Vulkan present path accepts only one pending present, with 3 or 4 buffers. "Prefer native" present method made it worse.
- Earlier flashes: a lower Texture Pool Size (VRAM paging stalls the GPU at 16 GB, confirmed in v1.0.24, see above), lower settings, Dark frame floor 0.1–0.15.
- 1.0.11: with exclusive fullscreen for the presenter's swap chain (on by default) it stays steady, also after alt-tab, which used to bring the flashes back for good.
- **v1.0.23: 2× frame generation + Refresh rate cap + automatic frame cap.** The layer caps frame generation with the game's Reflex frame limit: a steady 30 rendered / 60 presented, a new frame on every flash, about 55 ms from frame start to the GPU. 3× (20 rendered for 60) lagged badly and presented unevenly, so 3× stays at the Refresh cap (about 115 presented, frames dropped unevenly).
- **v1.0.24: keep video memory under its budget.** At 4K with 2× frame generation on an RTX 5080 (16 GB) the game ran 150–250 MB over the budget Windows gives it. Every 20–90 s presentation slowed (late image returns), frame generation stopped presenting its generated frames, the Reflex frame limit went off and BFI paused and resumed (flicker); after checkpoint reloads it stayed that way until the swap chain was rebuilt. With **Texture Pool Size** lowered (low here, DLSS Performance) it stays about 300 MB under and the limit holds through loads and reloads; other settings can go up while the presenter's video memory warning stays off. 3 presenter buffers (each 4K buffer is about 33 MB).
- **v1.0.40: the Reflex limit keeps its place in the strobe cycle and starts frames closer to their flash.** 2× frame generation, automatic frame cap: 26 ms from release to flash, steady for minutes (33 ms with the place where the limit happened to start; on the PC's clock it drifted from 21 to 27 ms in 4 minutes toward the next burst of repeated frames). Short bursts of repeated frames remain where frame generation drops its generated frames for 2–3 s (presentation slowing), as before.
- **v1.0.58: CRT hand-off in HDR.** The game is native HDR: set CRT-Standalone's `PIPELINE=2` (HDR10). The presenter draws the pattern on a compute queue of its own (the game uses the compute family itself); the layer rebuilds the swap chain by itself when the hand-off is turned on. Opening ReShade's window adds about 170 MB of copies, enough to push the game over its video memory budget: they are freed 5 s after the window closes, so keep Texture Pool Size one step lower while tuning in the window.

### shadPS4

- Runs through the Vulkan layer: install the layer once and put `BFIPresenter.ini` (section `[BFI]`) next to the emulator's .exe.

### Silt

- Unity game on Steam that uses Epic Online Services. The EOS SDK in the game folder loads Epic's overlay helper, `EOSOVH-Win64-Shipping.dll`, from a shared Epic folder elsewhere on the PC, even without the Epic launcher. The overlay hooks Direct3D 12 and crashed the DX11 presenter's own present about a second after BFI started.
- Fix: rename that file (e.g. to `EOSOVH-Win64-Shipping.dll.off`). Since v1.0.3 `ReShade.log` prints its full path. EOS keeps working; only Epic's pop-ups are gone, in every game that uses them, until it is renamed back.

### The Rogue Prince of Persia

- DirectX 11. **Set the display mode to borderless (windowed) fullscreen.** In exclusive fullscreen the game switches to windowed and recreates its swap chain; the presenter got stuck in its present at that moment, which first hung the game and then (v1.0.3 test build) crashed it. Borderless works.
- Since v1.0.3, if the presenter gets stuck like this in any game, BFI switches off for the rest of the session and the game continues; the overlay says so. Restart the game to use BFI.

### Alan Wake

- 32-bit DirectX 9. Works with `BFIPresenter.addon32` (v1.0.3) and the 32-bit ReShade 6.8 or newer, which creates the game's device as Direct3D 9Ex for the add-on. The game runs windowed (borderless at full size) even when set to fullscreen.
- Before v1.0.3 the game showed "DEVICE_CREATE_ERROR - Invalid call" (9Ex in exclusive fullscreen) and then "D3DXCreateTextureFromFileInMemoryEx failed" (D3DX refusing managed textures on 9Ex); both are handled now.
- Don't use DXVK + the 32-bit Vulkan layer: BFI flickered (SDR) or the screen stayed black (HDR10), and the CRT shader's decay flickered the same way through DXVK. CRT-Standalone doesn't compile under ReShade's DirectX 9 path; use the presenter's BFI.

### BAJA: Edge of Control HD

- 32-bit DirectX 11: works with `BFIPresenter.addon32` (v1.0.3) and the 32-bit ReShade.

### Twelve Minutes

- 32-bit Unity game on DirectX 11. Use `BFIPresenter.addon32` with the 32-bit ReShade installed for DirectX 10/11/12.
- Through DXVK and the 32-bit Vulkan layer it first froze (fixed in v1.0.3: present fences, kernel vblank) and then flickered with BFI and even with the CRT shader's decay alone; frames did not reach the screen one per refresh. Don't use DXVK for this game.

### Burnout Paradise Remastered

- 32-bit DirectX 11. Works with `BFIPresenter.addon32`, also together with the Luma HDR add-on (an earlier v1.0.3 test build hung when Luma set the HDR colour space).

### Dead Cells

- 32-bit DirectX 11. With ReShade 6.5.1 the game crashed at start (a stack overflow inside the Steam overlay); it works with ReShade 6.8.

### Lara Croft and the Guardian of Light

- 32-bit DirectX 9. Works with `BFIPresenter.addon32` (v1.0.3) and the 32-bit ReShade 6.8 or newer; the game runs windowed (borderless at full size).

### Wreckfest

- DirectX 11. **Set `DX11GamePresent=1` in `BFIPresenter.ini`.** Without it the game's GPU frames got slower and slower while the presenter ran (14 ms to over 100 ms within a minute, down to 5 fps, with the GPU reported busy at only 70 W); the game ran fine without the add-on. With the setting the game's own swap chain presents each frame too (hidden under the presenter's window) and the game holds 120 fps.
- An earlier test build presented through the overlay hooks and the game crashed when the Steam overlay set itself up; v1.0.3 presents past them.

### Jusant

- **Recommended with frame generation (v1.0.13+): DLSS FG 2×, Game frame cap Refresh rate, Automatic frame cap on, Frame pacing Lowest latency.** The automatic frame cap steps down to one presented frame per strobe cycle with Reflex's frame limit, and the presenter shows 60 even frames a second from 30 rendered, about 20–30 ms from release to flash.
- Without frame generation: Unreal's frame pipeline hands finished frames over with a varying delay (10–33 ms), so a fixed 120 Hz strobe shows some judder at any setting; this is the engine, not the presenter. Queue one refresh ahead removes the flashes.
- **v1.0.40, switching frame generation on and off in one session:** the game turns Reflex's low latency mode on only with frame generation. With 2× frame generation: 22–23 ms from release to flash, 0.6 frames missing a second once settled (the frame limit at the game's Reflex sleep, moved closer to the flash once). Without it (Reflex low latency off, so the driver's limit): 35 ms, 0.45–0.9 missing a second. Frame generation is both smoother and about 12 ms quicker here.
- **Without frame generation, turn NVIDIA Reflex on in the game's settings** (it is a separate option there; the game only turns it on by itself with frame generation): the frame limit then runs at the game's Reflex sleep, about 30 ms from release to flash instead of 35. With ReflexAlign (on by default) the first minute or two stuttered (3.5–5.6 frames missing a second) while it searched for a start time the game's varying frame times could keep, moving 20 ms in all; settled, 0.6 a second. With **`ReflexAlign=0`** (the coarse alignment, one move to 5 ms before the flash) there was no such phase: 29 ms, 1.0 a second, at most 1.9 in any 30 s. Recommended for this game without frame generation; with 2× frame generation it stays the quickest (24 ms, 0.6–0.7 a second).
- With RenoDX, use the UE Extended RenoDX mod. The older RenoDX Unreal Engine mod (0.2025.622) removed the GPU device a few minutes in (DXGI_ERROR_INVALID_CALL, each time right after it hooked a new render target) and hung the GPU at start-up on ReShade 6.8.0; with UE Extended the game no longer crashes.

### Kena: Bridge of Spirits

- **Recommended (v1.0.16): Game frame cap Refresh rate with the automatic frame cap on** (the defaults): it runs smoothly.
- Earlier versions left a stutter that looked like the engine's own; with the automatic frame cap it no longer shows.

### Replaced

- The first start after installing crashes: ReShade creates `ReShade2.ini` on that start, and from the second start the game runs. Start it once more after the crash.
- Otherwise it works great with the presenter. For HDR with a CRT look: the AutoHDR add-on by MajorPainTheCactus with Pumbo's AdvancedAutoHDR shader, plus CRT-Standalone. With AutoHDR, CRT-Standalone must run in Pipeline 1 (`PIPELINE=1`, Soop scRGB).

### Red Dead Redemption 2

- Use the game's Vulkan renderer with the Vulkan layer installed, and put `BFIPresenter.ini` next to `RDR2.exe`.

### PT-PC

- A Vulkan game: use the Vulkan layer (`BFIPresenter.ini` next to `pt.exe`) and nothing else in the folder. Manager 1.2.0 took it for a DirectX game (the SDL library next to it names every renderer) and installed ReShade as `dxgi.dll` and the DX add-on; with those, NVIDIA's Vulkan driver presented through a hidden DXGI swap chain that ReShade, the add-on and RTSS all hooked, and the game crashed in the driver half a second after BFI started.
- ReShade runs through its own Vulkan layer: in the manager, **Turn on** in the game's ReShade row (it writes the `ReShade.ini` next to `pt.exe` that the layer needs; a folder with only `ReShadePreset.ini` and `reshade-shaders` doesn't load it). The BFI Presenter (Vulkan) tab is then in ReShade's overlay. Without ReShade, edit `BFIPresenter.ini`: the layer picks up the change while the game runs.
- With ray tracing on: Half + Lowest latency + Just-in-time release for smooth motion.

### DriveClub-PC

- **Keep shadows with the object (v1.0.77): on** (`FrameWarpKeepShadows=1`). The car's shadow flickered behind it on moved flashes; with it on the shadow stays in place.
- **Not the automatic frame rate cap (v1.0.74).** Below 60 its frame times break up (40, 45 and 48 fps looked uneven, 30 unplayable); keep it at 60 as below, with frame warp filling the odd missing frame. In Vulkan the presenter's images sometimes come back late from Windows after a few minutes ("presentation slowed" in the log, a flicker, and a swap chain rebuild), also at Refresh rate and without the HUD capture; not solved yet.
- **Motion vector scale 1 (v1.0.76; 0.667 before).** **Check the motion vector scale** found its vectors right at 1.0 (0.667 was 45–75% worse in every window with motion). What 0.667 had shortened was the car's lower outline sliding down the road on moved flashes -- the road just below the bumper is nearer than the bumper, and Edge dilation gave the car's edge the road's motion. With **Keep contact edges** (on by default since v1.0.76) that is gone, so set **Motion vector scale** back to 1 (`FrameWarpGameMotionScale=1`) in its `BFIPresenter.ini`. With frame interpolation (Automatic) the road under the car comes from the next frame and the exhausts no longer double; with frame warp a short still strip of road stays under the bumper (that road isn't in the frame). Self-tune: Edge dilation centred at 2.0–2.5. With **Keep the HUD still (HUD capture)** only the speedometer and route arrow are held still.
- **Game frame cap Off (1.0.55).** With the presenter's frame cap on, the game fell to 30 fps after a while and stayed there: with the automatic frame cap, with the Refresh rate cap on top of the game's own 60 fps limit, and with the game unlocked (it then slowed down and broke). With the cap off and the game's own 60 fps limit it runs with no dropped frames or slowdowns, frame warp on. Only this game has shown it so far.

### Mortal Shell

- **Keep the GPU below 99 %, or turn Queue one refresh ahead on (1.0.56).** About once every 10 s the game's GPU work held the GPU for about 26 ms in one piece; the presenter, already at realtime GPU priority, waited behind it and the display skipped 4 refreshes: a flash. With DLSS 5 (OptiScaler NR) and DLSS Performance at 4K the GPU stays under 99 % and it runs clean; Balanced takes it straight to 99 % and the flicker starts. Queue one refresh ahead hands each present over a refresh earlier, so most of a stall passes before anything shows late (about 8 ms more latency; Queue the dark refresh with the lit one isn't used then).
- The swap chain's statistics weren't ready in the first second here, so before v1.0.57 the hitch guard went by the presenter's own timing for the whole session (9 pauses in 6 minutes); since v1.0.57 it switches to the statistics once they answer. Queue one refresh ahead: **Automatic** (v1.0.57) turns it on only while the stalls keep coming.

### DOOM Eternal

- The game didn't start with ReShade, but the Vulkan layer doesn't need it: install the layer and put `BFIPresenter.ini` next to `DOOMEternalx64vk.exe` (not `idTechLauncher.exe`).
- Without ReShade there's no settings window. Edit `BFIPresenter.ini` and press **Ctrl+Shift+R** in the game to reload it; **Ctrl+Shift+B** turns BFI on and off, **Ctrl+Shift+M** switches BFI / Variable MPRT, **Ctrl+Shift+S** toggles rolling scan. `BFIPresenterVK.log` next to the ini shows the status.

### OpenGL games (v1.0.3)

- The add-on takes each finished OpenGL frame after ReShade's effects and shares it with its own Direct3D 11 device through NVIDIA's `WGL_NV_DX_interop2`, so OpenGL needs an NVIDIA GPU. The game's swap interval is set to 0 so its own SwapBuffers doesn't wait for vblank (`OpenGLSwapInterval0=0` turns that off).
- **Need for Speed: Porsche Unleashed** (32-bit): **recommended with the [NFS5 Enhanced](https://github.com/iArtorias/nfs5_enhanced) mod (v1.2.0)**, which brings its own Direct3D 11 renderer. Install 32-bit ReShade (with full add-on support) next to the game's exe with `BFIPresenter.addon32`, and run the presenter at **Refresh rate + Lowest latency**. Add the CRT-Standalone shader for the full retro look (`ENABLE_DECAY=0`, as for every game with the presenter). Earlier, with the unofficial patch in OGL3 mode, the presenter was blocked (presents of 20–46 ms) until the game's NVIDIA profile had *Vulkan/OpenGL present method* set to *Prefer layered on DXGI swapchain*, and the engine's own stutter remained, so that route isn't recommended.
- **Legacy of Kain: Soul Reaver 1 & 2 Remastered:** works together with the DLSS 5 add-ons, which lower the frame rate well below 120. With DLSS 5 use Half + Lowest latency; without it the game holds 120, so use Refresh + Lowest latency + Later release. Frame pacing Smooth stutters more in this game.
- **Heretic II** (32-bit): works with `BFIPresenter.addon32`.
- **DOOM 3: BFG Edition** (32-bit): the presenter's presents blocked for 30–45 ms and held the game at about 30 fps until the game's NVIDIA profile had *Vulkan/OpenGL present method* set to *Prefer layered on DXGI swapchain* (the Manager sets it when installing). Runs at full rate after that.
- **BFI says it is running, but nothing changes on the screen:** the same NVIDIA setting is missing, or it was made for the wrong .exe (a launcher instead of the game). Without it the driver can show the game's own picture over the presenter's. Seen in The Curse of Monkey Island Remastered.

### DARQ

- 32-bit Unity game on DirectX 11: `BFIPresenter.addon32` with 32-bit ReShade (as `dxgi.dll`). Holds 120 fps at the Refresh rate cap.
- **Needs v1.0.18 or newer.** About a second after starting, the game makes a second swap chain for its window (4× MSAA, then 2×) while the first still exists; before v1.0.18 the presenter stayed on the first one and the game hung at start. ReShade opens a second set of settings for the new swap chain (`ReShade2.ini`).
- **ReShade itself can misbehave in this game:** after clicking into a field in ReShade's overlay, the mouse moved and a "1" was typed on their own, and mouse and key input can react late. It happens without the presenter too, and only in this game. Change effect settings by dragging the sliders instead of clicking into the number fields, or edit the preset file with the game closed (e.g. `PreprocessorDefinitions=ENABLE_GEOMETRY=1,ENABLE_DECAY=0` at the top for CRT-Standalone's screen curvature).

### Clive Barker's Undying

- 32-bit, run through dgVoodoo (Direct3D 11 output) with `BFIPresenter.addon32`. The game's fullscreen setting used to end up windowed with the add-on; since v1.0.3 the window is made borderless over the monitor automatically (`BorderlessFullscreen=1`).
- With G-SYNC on, VRR engaged on the borderless window and the game dropped to about 101 fps. Set G-SYNC off for the game (Fixed refresh) with Vertical Sync Force on, or use Queue one refresh ahead.
- If the mouse stops working, change the input setting in `Undying.ini`.
- When dgVoodoo changes display mode (or on quit) the presenter can get stuck; BFI then switches off for the session and the game continues.

### FlatOut: Ultimate Carnage

- 32-bit DirectX 9, works with `BFIPresenter.addon32` and the 32-bit ReShade 6.8+. With Half the game kept running at about 100 fps instead of 60, and capping it at 60 in NVIDIA Profile Inspector made it stutter. Play it at Refresh + Lowest latency.

### Celeste

- The default Windows build runs on XNA (Direct3D 9, 32-bit), and ReShade never loads in it, whatever its name or bitness (`ReShade.log` keeps the setup's placeholder text).
- Use the FNA build instead: Steam → Properties → Betas → **opengl**. Add `--graphics D3D11` to the launch options (the game's `log.txt` then says `FNA3D Driver: D3D11`) and install ReShade as `dxgi.dll` (Direct3D 10/11/12) with the bitness the manager shows. BFI Presenter then works as in any DX11 game.
- The game is locked at 60 fps: use the Half cap.

### BFI shader (game-clocked BFI as a ReShade effect, v1.0.5)

The shader runs the presenter's strobe inside ReShade, one game frame per sub-frame, so the game's own VSync does the pacing. **Use it only when the game holds a rock-steady 120 fps and its engine stutters with the presenter.** Otherwise the presenter is better: with the shader every late game frame shows a lit or a dark frame twice (a flash), which the shader's hitch guard can only soften.

- **Works:** Blasphemous at 120 Hz with NVIDIA Smooth Motion (the game is locked at 60 fps; the presenter can't be used with Smooth Motion, and plays it at Refresh + Lowest latency without it). Moons of Madness at its locked 120 fps (it flickers a little, no more than CRT-Standalone's decay did), though the presenter at Half + Lowest latency is now recommended there.
- **Likely fine, not yet tested with the shader** (CRT-Standalone's decay ran cleanly in them, and they hold 120 fps): Hades, Hades II, FAR: Lone Sails, Layers of Fear 2, Cocoon, Cuphead, Guacamelee! 2, Hollow Knight, Prodeus, Tony Hawk's Pro Skater 1 + 2, Jotun. The presenter works in all of them too.
- **Not recommended:** Stray and Sifu: CRT-Standalone's decay flashed a lot there; use the presenter.
- **Doesn't help:** Ori and the Blind Forest: Definitive Edition: the stutter at 120 comes from the game's own 60 Hz simulation. Use the presenter at Half + Lowest latency.
- The BFI Presenter Manager installs it with **Install as → BFI shader** (it removes the add-on, copies the shader into ReShade's shader folder and turns it on as the last effect in the active preset) and suggests it for the games recommended above. By hand: see [shader/README.md](../shader/README.md).

## Known issues across games

- **Below 60 fps, motion judders.** The strobe shows 60 lit images per second; a game at 45 fps repeats frames. Clarity is unaffected.
- **Frame generation:** use the Refresh rate cap with the automatic frame cap, not Half: in Reflex games it steps down with Reflex's frame limit, which since v1.0.19 is far quicker than Half even when frame generation only reaches about 60 fps (Alan Wake 2 with 3×). Without Reflex, Half + Smooth shows every generated frame at about 60 fps. DLSS FG (2×–4×) works in Alan Wake 2, Onimusha, Control (Control-FG mod), Silent Hill 2, Directive 8020 and Until Dawn; OptiScaler FSR FG in Shadow of the Tomb Raider. Lossless Scaling's frame generation doesn't work with BFI: it captures the strobed picture on its own clock, so depending on the phase it multiplies the lit or the black refreshes, and drifts between them (earlier versions of this list said it mostly worked). Games that collapsed under the driver's Reflex limit (The Witcher 3, Returnal, Pragmata) hold it since v1.0.19; the presenter still drops the limit for the session if a game collapses.
- **Game hitches show as single flashes:** when the whole GPU stalls for 100 ms or more, no refresh can be presented on time. With the GPU at its limit, shorter stalls of one to four refreshes flash too (God of War Ragnarök, Indiana Jones). GPU headroom helps everywhere; in DirectX, a realtime presenter queue (launcher run as administrator) removed them.
- **Video memory:** the presenter adds about 0.3 GB at 4K (twice that with 16-bit HDR). Games already at the limit can collapse in performance.
- **Overlays:** in DirectX games the RTSS OSD and the Steam overlay don't draw on the strobed frames by default (their hooks are bypassed for the presenter's own presents since v0.34). `ShowOverlays=1` (v1.0.9) sends the presents through them again in 64-bit DirectX games (not 32-bit or OpenGL games); turn it off if a game crashes. Vulkan games show them anyway. Any RTSS or driver frame limiter must stay off.
- **APIs:** Direct3D 12, 11 and 9 through the add-on (64-bit, and 32-bit Direct3D 11 and 9 with `BFIPresenter.addon32`; Direct3D 9 needs ReShade 6.8+). OpenGL through the add-on on NVIDIA GPUs (`WGL_NV_DX_interop2`, 64- and 32-bit). Vulkan through the Vulkan layer (64- and 32-bit), which also covers DirectX 9–11 games run through DXVK.
- **Below the cap's frame rate, motion is uneven.** The overlay warns when strobe cycles step unevenly for more than a moment and says whether the game is below the cap. At \~100 fps on 120 Hz, Half with just-in-time release gives even motion.
