# BFI Presenter

[![Support me on Ko-fi](https://ko-fi.com/img/githubbutton_sm.svg)](https://ko-fi.com/artzox) [![YouTube: @artzoxs](https://img.shields.io/badge/YouTube-%40artzoxs-FF0000?style=for-the-badge&logo=youtube&logoColor=white)](https://youtube.com/@artzoxs)

**New to BFI? Watch the explanation first:**

[<img src="https://img.youtube.com/vi/BK8gqKJGqdE/maxresdefault.jpg" alt="Video: BFI explained" width="480">](https://youtu.be/BK8gqKJGqdE)

[More videos](docs/videos.md)

**Variable MPRT strobing for PC games on fixed-refresh displays: the motion clarity of black frame insertion without giving up brightness.** Developed and tested on a 120 Hz OLED (Sony A95L); higher refresh rates work the same way, with more refreshes per strobe cycle and a real rolling band for rolling scan at 240 Hz and above.

Classic black frame insertion (BFI) shows each frame for one refresh and then blacks out the next. Motion gets sharper because each image is on screen for less time (a lower MPRT, motion picture response time), but the screen is dark half the time, so the picture loses half its brightness.

BFI Presenter implements the **Variable MPRT** method described by [Blur Busters](https://blurbusters.com) instead. Each pixel's light for the whole strobe cycle is front-loaded into the lit refresh, up to the panel's ceiling, and only what doesn't fit spills into the following refresh:

- **Dark and mid-tone pixels**, nearly all of a typical image, fit in the lit refresh and get the full motion-clarity gain of BFI.
- **Bright highlights** that would clip spill over, so they stay on screen a little longer (a variable MPRT per pixel) instead of being dimmed or clipped.
- **Brightness is kept.** At `Gain 1.0` the average light matches the game without strobing. In HDR the panel's headroom (`DisplayPeakNits`) leaves room for most content to fit entirely in the lit refresh, and an **ABL guard** keeps the boosted refresh within an OLED's full-screen power budget so the panel doesn't dim it.

On top of that comes the Blur Busters CRT-simulator approach: **rolling scan with phosphor fade**. The strobe can be split into horizontal bands lit in turn from the top down, each row fading out like CRT phosphor after the simulated beam passes, so the screen never goes fully dark and flicker is softer. At 120 Hz this alternates two halves with the fade hiding the seam; at 240 Hz and above it becomes a real rolling band.

### Why a presenter

Software strobing usually runs on the game's frame clock, so any late frame leaves a lit or dark refresh on screen too long: a flash. BFI Presenter takes over presentation and runs the strobe on the **display's own vblank clock**. A late game frame becomes a repeated image (a CRT-like stutter) instead of a flash, and the game is paced to the strobe so each frame lands on the refresh that shows it.

### Features

- **Strobe:** Variable MPRT (the default) or classic BFI with hue-preserving highlight roll-off (Ctrl+Shift+M switches); frames per cycle, gain, dark-frame floor, sine and inverted cycles; rolling scan with phosphor fade or a soft seam.
- **Missing frames filled:** when the game has no new frame for a flash, the last one is moved to where the motion is now, or a picture is drawn between two frames, chosen automatically in games that hand over their motion vectors (DLSS games). The HUD is held still.
- **HDR:** SDR, scRGB and HDR10 output with a display-peak ceiling and the ABL guard.
- **Pacing:** game frame cap at Refresh / Half / Quarter, Smooth or Lowest-latency pacing, just-in-time release so each frame finishes right before its lit refresh (or, as an opt-in for Reflex games with irregular frame delivery, Reflex's frame limit), automatic frames ahead, hitch guard.
- **APIs:** Direct3D 12, 11 and 9 and OpenGL through a ReShade add-on; Vulkan (and DXVK) through a Vulkan layer. Works with the game's own frame generation (DLSS FG, FSR FG, XeSS FG) at the Refresh cap. Lossless Scaling's frame generation doesn't work with BFI: it captures the strobed picture on its own clock, so depending on the phase it multiplies the lit or the black refreshes, and drifts between them.
- **Settings** live in the ReShade overlay and in one `BFIPresenter.ini` per game.

## Tested games

**121 games and emulators run with BFI Presenter**: 114 tested on an RTX 5080 with a Sony A95L at 120 Hz, and 7 more reported working by users. Each entry says what it needs: a setting, frame generation on or off, the start-up quirk to work around.

| | Some of the games |
| --- | --- |
| **Direct3D 12** | Alan Wake 2, Control, God of War Ragnarök, Marvel's Spider-Man 2, Silent Hill 2, The Witcher 3, Shadow of the Tomb Raider, Returnal, Pragmata, Resident Evil 4, Oblivion Remastered |
| **Direct3D 11 / 9, OpenGL** | Mirror's Edge Catalyst, Hades II, Cuphead, Burnout Paradise Remastered, FlatOut: Ultimate Carnage, Celeste |
| **Vulkan** | Indiana Jones and the Great Circle, DOOM Eternal, Red Dead Redemption 2, PCSX2, RPCS3, shadPS4 |
| **Frame generation** | DLSS FG (2×, 3×), FSR FG and XeSS FG through OptiScaler: Alan Wake 2, Control, Onimusha, Silent Hill: Townfall, Riven |

**[Full list with per-game settings →](docs/tested-games.md)** · [Tested by users](docs/tested-games.md#tested-by-users) · The [Manager](manager/README.md) shows each game's entry in its **Tested** column.

Got a game running? Post it in [Post your successful game runs](https://github.com/artzox/BFI-Presenter/discussions/68) with your GPU, display and settings, and it goes on the list with your name.

## Which download do I need?

Each [release](../../releases) has two packages with the same version number:

| Package | For | What's in it |
|---|---|---|
| `BFIPresenter-DX-v<version>.zip` | **Direct3D 12, 11 and 9 and OpenGL** games, 64- and 32-bit (Direct3D 9 needs ReShade 6.8+; OpenGL needs an NVIDIA GPU) | `BFIPresenter.addon64` / `BFIPresenter.addon32` (ReShade add-ons), example ini, `BFIPresenter_Shader.fx` (the BFI shader, see below) |
| `BFIPresenter-Vulkan-v<version>.zip` | **Vulkan** games, emulators (PCSX2, RPCS3, shadPS4…), and **DirectX 8–11** games run through [DXVK](https://github.com/doitsujin/dxvk) — 64- and 32-bit | `BFIPresenterVK.dll` / `BFIPresenterVK32.dll` (a Vulkan layer), installer, a ready `BFIPresenter.ini` to copy into games |

Both read the same `BFIPresenter.ini` with the same keys, so one ini works for either.

**The BFI shader** (`BFIPresenter_Shader.fx`, in the DX zip) is the same strobe as a ReShade effect, clocked by the game's own frames instead of the display's. It is a fallback for games that hold a rock-steady 120 fps but whose engine stutters with the presenter, or that reach 120 only with NVIDIA Smooth Motion, which the presenter can't use (Blasphemous). Otherwise use the add-on: with the shader every late frame flashes. See [shader/README.md](shader/README.md) and the [tested-games list](docs/tested-games.md#bfi-shader-game-clocked-bfi-as-a-reshade-effect-v105).

**Or let the app do it:** `BFIPresenterManager.exe` (on the same release page) finds your Steam, Epic, GOG, Xbox and other games, works out whether each needs the 64-bit or 32-bit add-on or the Vulkan layer, checks that ReShade is there (also as `ReShade64.dll` behind OptiScaler), and installs, updates or removes BFI Presenter with a backup of every replaced file. See the [manager README](manager/README.md).

## Quick start

**Requirements:**

- Windows 10/11.
- [ReShade](https://reshade.me) 6.4 or newer, the build with full add-on support. The DX add-on needs it; the Vulkan layer also runs without ReShade (settings then come from the ini alone).
- The display at a **fixed refresh rate** for the game (tested at 120 Hz). The presenter's steady presents usually hold it there; where they don't, set G-SYNC off (and Vertical Sync Force on) in the game's NVIDIA profile. The overlay warns when VRR takes over.
- NVIDIA Vertical Sync never "Force off" or "Fast Sync", and no frame limiter acting on the game (RTSS limit 0, NVIDIA Max Frame Rate off).

**Direct3D 12 / 11 / 9 and OpenGL games** (the same add-on covers all of them)

1. Install ReShade for the game's API (for OpenGL, ReShade's DLL is `opengl32.dll`), then copy `BFIPresenter.addon64` into the game folder, next to ReShade's DLL (`BFIPresenter.addon32` for a 32-bit game, with the 32-bit ReShade). OpenGL needs an NVIDIA GPU.
2. The add-on creates `BFIPresenter.ini` next to itself on first start. (`BFIPresenter.example.ini` explains every setting.)
3. Start the game and open the ReShade overlay: the **BFI Presenter** tab shows the status and all settings. BFI starts at the game's first swap-chain resize; if it doesn't, change resolution or display mode once.

**Vulkan games**

1. Run `install_vulkan_layer.bat` once (no admin rights needed).
2. Copy `BFIPresenter.ini` from the package next to the game's `.exe`. The layer stays inactive in any game without this file, and it doesn't create one itself.
3. Start the game: the ReShade overlay gets a **BFI Presenter (Vulkan)** tab, and `BFIPresenterVK.log` appears next to the ini.

**Recommended settings:**

- **Method Variable MPRT, Gain 1.0** for full brightness (Gain 0.5 keeps the lit refresh as the game drew it, at half the average brightness; the default is 0.8). In HDR, set `AblGuardBudgetNits` to the panel's full-white brightness (250 for the Sony A95L).
- Game holds 120 fps: Refresh cap + Lowest latency (the defaults).
- Game holds 60 or more but not 120: leave the Refresh cap and the automatic frame cap on (it steps down to one frame per strobe cycle by itself), or pick Half.
- **With frame generation** (DLSS FG, FSR FG, XeSS FG; not Lossless Scaling, see above): the **Refresh** cap when frame generation's output is well above the strobe rate (Half would throw half the generated frames away). In NVIDIA Reflex games (DX) keep it at Refresh with the automatic frame cap on, also when the output is only about the strobe rate: it steps down with Reflex's frame limit, one presented frame per strobe cycle, and since v1.0.19 that is far quicker than Half (Alan Wake 2 with 3×: about 42 ms from the game's frame start to the GPU against about 140 ms). Without Reflex (and in the Vulkan layer), when the output is only about the strobe rate (e.g. 60 at 120 Hz: 2× at about 30 rendered fps, 3× at about 20), **Half + Smooth** gives every generated frame a flash. Lossless Scaling worked with its VSync set to 1/2.
- **The formula:** strobe rate = refresh rate ÷ frames per cycle, and the game needs at least that many fps for a new image on every flash (with frame generation, count the final fps, generated frames included). E.g. 120 Hz ÷ 2 = 60 fps, 240 Hz ÷ 2 = 120 fps.

More in the [DX reference](dx/README.md#recommended-setups).

If you use a CRT shader with its own BFI (for example CRT-Standalone), turn that off (`ENABLE_DECAY=0`) so the two don't stack.

> [!WARNING]
> **LCD monitors (IPS, VA, TN): turn on "LCD: prevent image retention" (`LcdPhaseSwap=1`).** With an even number of frames per cycle every lit refresh gets the same LCD drive polarity, and long sessions can leave a temporary ghost of the image. The option moves the strobe to the other refresh from time to time, so this evens out: **Immediate** fades and shifts it every few seconds, **Gradual** slides it slowly with no fade or stutter (see the [settings guide](docs/settings-guide.md)). OLED displays don't need it.

> [!IMPORTANT]
> **Special K's SDR-to-HDR (HDR retrofit) does not work with the presenter.** Special K applies its HDR processing, and draws its menu, in its own Present hook, and the presenter takes the game's frames before that hook runs. The image then reaches the display unprocessed but flagged as HDR, and looks heavily over-contrasted, and Special K's menu doesn't open. For SDR games in HDR use **RTX HDR** or a ReShade AutoHDR effect (for example the AutoHDR add-on with [Pumbo](https://github.com/Filoppi)'s [AdvancedAutoHDR](https://github.com/Filoppi/PumboAutoHDR)) instead, and turn Special K off for that game (in SKIF, stop global injection or blacklist the game's `.exe`).

## Documentation

- [DX add-on reference](dx/README.md): how it works, every overlay setting, ini-only keys, hotkeys, files written, known limits.
- [Vulkan layer reference](vulkan/README.md): install, DXVK, log checks, Vulkan-only keys.
- [Settings guide](docs/settings-guide.md): every setting in plain words, what you'd notice and when to change it.
- [Videos](docs/videos.md): BFI and BFI Presenter explained.
- [Tested games](docs/tested-games.md) and per-game notes.
- [Latency estimates](docs/latency.md) for the main setups.
- [Changelog](CHANGELOG.md).

## Tools

In the release's `BFIPresenter-Tools` zip:

- [Log analyzer](tools/log-analyzer/README.md): an offline page. Drop in a session's timing logs and `ReShade.log` to see, per setting, how many flashes showed a new frame, repeated or skipped one, the latency, and which setting ran most evenly. **Copy summary** gives Markdown for an issue.
- [Motion test](tools/motion-test/README.md): `BFIMotionTest.exe`, a small Direct3D 12 program with moving test patterns that ReShade and the presenter hook like a game, to compare settings on the same picture on any display.
- [Test game](tools/test-game/README.md): `BFITestGame.exe`, a small 3D game with its own motion vectors, for frame warp, interpolation, the HUD and the automatic frame rate cap on known scenes and loads. The `nvngx.dll` with it is a stand-in for NVIDIA DLSS written for this program (it does no upscaling): don't copy it into a real game.

## Updating many games

Use the [manager app](manager/README.md): point it at the new release (**Check GitHub**, or **Use folder...** with both zips extracted into one folder) and press **Update outdated**. Every replaced file is backed up, and **Undo last change** puts it back per game.

The older PowerShell scripts (`scripts/Find-BFIPresenter.ps1`, `scripts/Update-BFIPresenter.ps1`) stay in the repository for anyone who prefers them, but are no longer part of the release zips.

## Building from source

| Part | MinGW-w64 (Linux, WSL, MSYS2) | Visual Studio |
|---|---|---|
| DX add-on | `dx/build_mingw.sh` | `dx/build_msvc.bat` from an x64 Native Tools prompt |
| Manager app | `manager/build_mingw.sh` | — |
| Motion test | `tools/motion-test/build_mingw.sh` | — |
| Test game | `tools/test-game/build_mingw.sh` | — |
| Vulkan layer | `vulkan/build_mingw.sh` (64- and 32-bit; recompiles the shaders if `glslangValidator` is installed) | — |

All headers needed are in [`third_party`](third_party/README.md).

## Repository layout

```
dx/          DX add-on source, build scripts, reference
vulkan/      Vulkan layer source, GLSL shaders, manifests, installer, reference
manager/     BFIPresenterManager.exe source (finds games, installs and updates)
shader/      BFIPresenter_Shader.fx (the BFI shader: game-clocked BFI as a ReShade effect)
scripts/     Find-/Update-BFIPresenter.ps1 (older command-line updater)
docs/        tested games, latency estimates
tools/       log analyzer page, motion test program, test game, picture test
third_party/ ReShade, Dear ImGui and Vulkan headers
BFIPresenter.example.ini   shared settings reference
```

## Acknowledgements

- **[Mark Rejhon](https://github.com/mdrejhon) and [Blur Busters](https://blurbusters.com)**, for the ideas much of BFI Presenter is built on, and for advice along the way:
  - **Variable MPRT**: front-loading each pixel's light into the lit refresh and spilling what doesn't fit into the next one;
  - the **CRT beam simulator** approach, created with **Timothy Lottes**: rolling scan with phosphor fade, and the **LCD Saver**, which the Gradual mode follows, including the hold-then-slew variant for 2:1 strobing;
  - **[TestUFO](https://testufo.com)**, the inspiration for the motion test;
  - advice in the issues on low-ratio strobing, HDR brightness boosting, OLED VRR flicker and making the tool simpler to set up ([#57](https://github.com/artzox/BFI-Presenter/issues/57), [#67](https://github.com/artzox/BFI-Presenter/issues/67)).

  BFI Presenter's code is written from scratch from those descriptions; no Blur Busters code is used.
- **[Pumbo](https://github.com/Filoppi)**, for [AdvancedAutoHDR](https://github.com/Filoppi/PumboAutoHDR): the SDR to HDR conversion's gamut expansion follows its "Extra HDR saturation" (itself after Unreal Engine), and its gamma choices and expansion by luminance were the model for the others.
- **[ShortFuse](https://github.com/clshortfuse)** (Carlos Lopez), for [RenoFX](https://github.com/clshortfuse/renofx): the SDR to HDR conversion's **RenoFX HDR Boost** is a port of its C-infinity inverse tone mapping and LMS hue restore (MIT licence; the notice is in [THIRD-PARTY-NOTICES.txt](THIRD-PARTY-NOTICES.txt), included in both downloads, and in the shader code). Suggested by [J3b240](https://github.com/J3b240) ([#112](https://github.com/artzox/BFI-Presenter/issues/112)).
- **[crosire](https://github.com/crosire)**, for [ReShade](https://reshade.me) and its add-on API, which the DirectX and OpenGL presenter runs on, and **Omar Cornut**, for [Dear ImGui](https://github.com/ocornut/imgui).
- **[unrefined803](https://github.com/unrefined803)**, for the split comparison: one side of the screen without BFI, from their motion-vector BFI demo ([#111](https://github.com/artzox/BFI-Presenter/pull/111)).
- **[TheWeaklessOne](https://github.com/TheWeaklessOne)**, for ac-unity-dlss (MIT): the layout of Assassin's Creed Unity's camera data, from which its motion vectors are made.
- Everyone who tested games, sent logs and reported issues.

## Licence

BFI Presenter is free software under the [GNU General Public License v3.0](LICENSE): you may use, study, share and modify it. If you distribute a modified version, you must release its source under the same licence. The vendored headers in [`third_party`](third_party/README.md) keep their own (permissive) licences.

## Safety

Strobing flickers at 60 Hz by design (rolling scan with phosphor fade softens it). If you are sensitive to flicker or flashing images, take care, and use the hotkey (Ctrl+Shift+B by default) to turn the strobe off.

## Antivirus warnings

A few antivirus engines (on VirusTotal usually 2–3 of about 70) flag the manager app, the motion test or the release zips as a trojan or as "malicious". These are false positives: the files are built from the source in this repository, and nothing in them is hidden. They get flagged because:

- they are **not code-signed**, and new files have no download reputation yet; Windows SmartScreen shows "Windows protected your PC" for the same reason (**More info** → **Run anyway**);
- they are built with **MinGW** as static, stripped executables, a kind of file heuristic and machine-learning engines are suspicious of;
- the **manager** does things malware also does: it downloads from GitHub and a few mod sites (BFI Presenter releases, ReShade versions, the RenoDX, Luma and REFramework lists, PCGamingWiki), unpacks zips, writes DLLs named like system DLLs (`dxgi.dll`, `dinput8.dll`) into game folders, edits the games' NVIDIA driver profiles and adds one per-user registry entry for the Vulkan layer (all listed above under *No warranty*);
- the **add-on** hooks the game's swap chain inside the game's process, as ReShade itself does.

If you want to be sure:

- download only from this repository's [Releases](https://github.com/artzox/BFI-Presenter/releases) page;
- or build the files yourself (see [Building from source](#building-from-source));
- if Microsoft Defender quarantines a file, you can restore it and report it as a false positive at [Microsoft's file submission page](https://www.microsoft.com/en-us/wdsi/filesubmission); other vendors have their own forms;
- if you see a detection, please open an issue with the file, its version and **the engine names and detection names**. Names ending in `!ml`, or labelled "ML", "Static ML" or a bare "Malicious", come from machine-learning models guessing from the file's shape (Microsoft's `Trojan:Win32/Wacatac.C!ml` is a common one for unsigned programs); a generic name such as `Trojan.Win32.Agent` from a single engine is the same kind of guess. A named malware family from several major engines would be worth a closer look.

## No warranty — use at your own risk

BFI Presenter is provided "as is", without warranty of any kind, and the author is not liable for any damage or loss arising from its use, as set out in sections 15 and 16 of the [GPL](LICENSE). You install it into your own games, together with third-party tools such as ReShade, and you are responsible for your own hardware, drivers and settings.

What it does and doesn't touch: it only changes the frames a game shows while it runs. It does not change clocks, voltages, firmware, boot settings or the display's own settings. The manager writes only to game folders (every replaced file is backed up, with undo), one per-user registry entry for the Vulkan layer, ReShade's own files (`ReShade.ini`, its preset, the `reshade-shaders` folder, `ReShadeApps.ini`), the games' NVIDIA driver profiles (the settings NVIDIA Profile Inspector changes) and its own folder in `%LOCALAPPDATA%\BFIPresenter`.
