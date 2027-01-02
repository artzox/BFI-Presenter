# Changelog

BFI Presenter has two parts, released together with one version number:

- **DX** — the ReShade add-on for Direct3D 12, 11 and 9 and OpenGL games (`BFIPresenter.addon64`, `BFIPresenter.addon32`).
- **Vulkan** — the Vulkan layer for Vulkan games and DirectX 9–11 games run through DXVK (`BFIPresenterVK.dll`).

Entries are tagged **[DX]**, **[Vulkan]**, or **[DX] [Vulkan]** when they apply to both. Before 1.0.0 the two were versioned separately (DX 0.x, Vulkan 0.x.y); their histories follow the 1.0.0 entry.

## [Manager 1.3.28] — 2027-01-02

- **[Manager] CRT-Standalone and Film-Standalone can be added when installing.** Tick them in the install question: they are downloaded from GitHub and copied into ReShade's shader folder, ready to be turned on in ReShade's list (Home key). Each game's **Shaders** line shows the installed versions and has **Add**, **Update** and **Remove**. Presets and settings stay.
- **[Manager] Games with a launcher.** Where the .exe named like the game only starts another one, ReShade, BFI Presenter and the NVIDIA settings now go to the real game (The Curse of Monkey Island Remastered: `bin\scummvm.exe`). ScummVM is set up as an OpenGL program.

## [1.1.0] — 2027-01-02 (Manager 1.3.27)

**Happy New Year! One of the biggest updates yet: a completely new settings window, missing frames that fill themselves, and a HUD that stays still without any setting up.**

### A new settings window

Rebuilt from the ground up, and the same in DirectX and Vulkan games. The [settings guide](https://github.com/artzox/BFI-Presenter/blob/main/docs/settings-guide.md#the-settings-window) shows every tab with pictures.

- **[DX] [Vulkan] Simple and Full.** **Simple** shows the settings most people need, each with a line of help under it, and opens the rest of a section with one click. **Full** shows all of them and explains the one you point at. The choice is kept for all games.
- **[DX] [Vulkan] A status box at the top.** Whether the flashes are on time, the frame rate, the graphics card's load, the delay, how missing flashes are filled and what limits the game. When something is wrong it says what, often with a button that fixes it, and a click on a line opens the settings it is about.
- **[DX] [Vulkan] Four clear tabs:** **Picture**, **Frame pacing**, **Fill missing frames** and **Help**. Settings that can't be used at the moment aren't shown, and many have shorter, clearer names.
- **[DX] [Vulkan] Undo, and a reset beside everything you changed.** The bottom line says how many changes aren't saved yet, with **Reload ini**, **Undo** and **Save** next to it.
- **[DX] [Vulkan] Shortcut keys can be changed.** Under **Help**: click a key and press the new one. It counts for all games; for one game only, set it in its `BFIPresenter.ini` (`KeyBfi=Ctrl+Shift+B` and so on).
- **[DX] [Vulkan] Help in one place.** The guide, the videos, the tested games, the on-screen display, and everything for a bug report: mark a moment, timing log, cost test, log folder.

### Filling missing frames, the HUD and everything else

New settings files start with the automatic settings. A file from an older version keeps what you had: turn on **Try the default settings** (Fill missing frames) to compare, or choose **Automatic** yourself.

- **[DX] [Vulkan] New: missing flashes filled automatically.** **Fill them with: Automatic** (`FrameWarpFillAuto`): repeats the last frame while the game has one for every flash, moves it (frame warp) when a few are missing, and uses Halfway when many are. It works in games that hand over their motion vectors (DLSS games); elsewhere it repeats the last frame, and frame warp can still be chosen by hand.
- **[DX] [Vulkan] New: Halfway.** `FrameWarpHalfway`, between frame warp and interpolation: every flash comes half a game frame later, and in return no picture is guessed further ahead than half a frame. Quick turns are steadier and a stop snaps back less.
- **[DX] [Vulkan] New: the HUD held still automatically.** **Keep the HUD still: Automatic** (`HudAuto`) uses what the game hands over, else the game's own HUD texture, else what stands still in the picture. Games known to need something special are set up already. If a game crashes or freezes soon after the capture began, it is switched off for that game and the window offers to try again.
- **[DX] [Vulkan] New defaults.** Gain 0.8 (0.5 before), **Furthest ahead** 1.0 (0.8 before), and for new settings files the two Automatic choices above.
- **[DX] [Vulkan] Interpolation draws from both frames.** `FrameWarpInterpolateBoth` (**Draw from both frames**, on by default): each place is taken from the frame that shows it, so gaps between an arm and the body, hair, thin things and shadows look cleaner, and the HUD stays out of it. It costs a little more graphics card time and goes back to the simple way for a while if that gets too much.
- **[DX] Filling costs less.** A moved flash takes about half the graphics card time it did, and frame warp much less video memory where the HUD comes from the game's own texture (47 instead of 189 MB for it at 4K).
- **[DX] Frame warp leaves the game its video memory.** `FrameWarpLoadPause`: it waits while a level loads with the memory full, and comes back only when there is room. The window says how much is missing. **Ignore low video memory** turns the waiting off.
- **[DX] Even pacing pauses while the graphics card is full.** `FrameWarpEvenPause`: only the missing flashes are filled then, if that brings frames back.
- **[DX] [Vulkan] The automatic frame rate cap is harder to mislead.** Hitches no longer lower the rate while the game has clear room, it waits longer after a load, and it keeps its rate when the game changes its resolution. In DirectX it tries 2 frames ahead before a lower rate (Returnal made 30 fps at the 36 and 40 fps rates).
- **[DX] Until Dawn no longer held at 10 fps without frame generation.** The driver's Reflex limit isn't used in games that don't call their Reflex sleep; the presenter's own cap holds them. The game now runs with good frame pacing with **Fill them with: Automatic** and Lowest latency, also with DLSS 5 neural rendering.
- **[DX] [Vulkan] Frame generation held back by Reflex is freed more reliably.** A first try that changed nothing is repeated after 30 seconds and whenever frame generation starts again (Directive 8020: 48 to 60 fps). Where it helped once, it is switched at once in the next session.
- **[DX] Frame warp with frame generation: no doubled outlines.** The generated frames use the motion of the right rendered frame, told by the picture, and the HUD layer works on them too. For games where **Game's motion vectors** is on **Always**.
- **[DX] HUD capture: fewer things held by mistake.** Scene parts no longer stand still in strips or patches, a wide glow around the HUD moves with the scene, aiming no longer holds most of the picture (The Callisto Protocol, Returnal), and black shapes that never show are ignored (The Last of Us Part I).
- **[DX] HUD parts beside the HUD texture.** Dead Space's crosshair is held still, and its counter and The Callisto Protocol's ammunition ring, shown on the weapon, move with the weapon. Better than before, not perfect yet.
- **[DX] DirectX 11 games: the HUD taken from the game's own HUD texture**, as in DirectX 12.
- **[DX] [Vulkan] HUD under a lens effect.** Where a shader bends the finished picture, the held HUD follows it; it lay up to 27 pixels beside the HUD shown.
- **[DX] [Vulkan] ReShade's clock and frame rate, and its window, stay still on filled flashes.** So do a game's menus.
- **[DX] Assassin's Creed Unity: motion for characters and camera.** The game has no motion vectors, so they are made from its depth and camera, and what moves by itself is measured from the picture. The layout of the game's camera data comes from [TheWeaklessOne](https://github.com/TheWeaklessOne)'s ac-unity-dlss, thank you!
- **[DX] No waiting for shaders at the first start.** They are ready inside the add-on.
- **[DX] Fix: Resident Evil 4 stopped at its start in SDR.** With REFramework and Steam's overlay, the presenter's switch to HDR10 and the overlay called each other without end. It could happen in any SDR game with 10-bit colour and the same combination.
- **[DX] Fix: crash in God of War (2018) at the start with another DLSS add-on.**
- **[DX] DirectX 9: the game no longer waits for the graphics card at every frame.** `DX9Wait=1` brings the old way back.
- **[Vulkan] Frame rate caps hold games that present from several threads.** Indiana Jones ran at 47 fps under a 36 fps cap.
- **[Vulkan] Games no longer get stuck at a low rate.** **Queue the dark refresh** could restart over and over, and its own pauses were taken for a frame limiter (inFAMOUS in RPCS3 stayed at 30 fps, now 60).
- **[Vulkan] The HUD is taken from the game's own HUD layer where it has one** (Indiana Jones), and looked for in the picture elsewhere.
- **[Vulkan] Rebuild the swap chain now.** A button beside **Rebuild the swap chain by itself** (was **Recover automatically**), the same as Ctrl+Shift+O.
- **[DX] [Vulkan] On-screen display:** shows how missing flashes are filled, and **Random** puts it in another corner at each start, to protect an OLED screen.
- **[DX] [Vulkan] For bug reports:** frame capture (Ctrl+Shift+G) also in DirectX 11 games with DLSS and in Vulkan games.
- **[Manager] 1.3.27:** the tested games list of this release.
- **[Docs]** Settings guide: the new window with pictures of every tab, where to find each setting, and the new names. Example ini. Tested games: HUD results with Automatic, Assassin's Creed Unity, Resident Evil 4, Indiana Jones, Until Dawn, Directive 8020, The Last of Us Part I, Dead Space, The Callisto Protocol, Returnal (with RenoDX, leave its B8G8R8A8_TYPELESS upgrade on: turned off, as advised before, the picture goes dark at low health).

## [1.0.79] — 2026-12-24

**Merry Christmas! Games that NVIDIA Reflex held back run faster, DLSS frame generation works in more of them, and frame warp's edges are cleaner.**

- **[DX] [Vulkan] Frame generation no longer held back by Reflex.** `FrameGenReflexFix` (**Free frame generation when Reflex holds it back**, on by default): the driver's Reflex times a game by the presents it sees, and those are the presenter's own, repeats included. Control: Resonant with DLSS frame generation stayed at about 30 fps with the graphics card half idle; it now reaches 69 in the same spot. Onimusha: Way of the Sword went from 31 to a full 60, Pragmata from 53. The driver's low latency mode is switched off only when this happens, and on again if the frame rate doesn't rise.
- **[DX] Reflex games paced by the presenter where that helps.** `ReflexOwnPacing` (**Pace Reflex games itself**, Automatic by default, DirectX 12, without frame generation): the same hold without frame generation. Oblivion Remastered ran at 34 fps with room on the graphics card, now at 49. Automatic tries it for about 11 seconds when a game is short of its rate with the card under 88% busy, and keeps it only if the frame rate rises. The window says whether it is in use, or why not.
- **[DX] [Vulkan] Automatic frame rate cap: a full graphics card alone no longer lowers the rate.** It stepped down after 3 seconds at 97%, even when the game held its rate: God of War (2018) went from 45 to 36 fps and ran at 55 right after without the cap. Now frames must fall short or be skipped as well.
- **[DX] [Vulkan] Automatic frame rate cap: 58 or 59 on the slider counts as 60.** It stopped at 48 before, because 60 is the next rate. Without Automatic the slider is exact, as before.
- **[DX] Frame warp: follows the motion as it slows or speeds up.** **Ease off as the motion slows** only held a moved flash back when the camera stopped. Its successor, **Follow the motion as it slows or speeds up** (same ini setting, on by default), also moves it further when the camera gets going, so the next frame doesn't jump ahead. If a steady turn shakes in a game with uneven frame times, lower its **Strength**.
- **[DX] [Vulkan] Frame warp: the right motion more often.** On walls and roads, and in the gap behind a moving character or car, moved flashes picked a neighbour's motion too often.
- **[DX] Frame warp: smoother outlines.** `FrameWarpSmoothEdges` (**Smooth the edges of what is moved (test)**, on by default): outlines of characters and objects looked stepped on moved flashes. Edge dilation also leaves less of a rim.
- **[DX] Frame warp: a dark rim over the screen.** Some games darken the edges of the picture with their HUD (Oblivion Remastered). The scene under it was taken for HUD and stood still outside an ellipse; it now moves with the rest.
- **[DX] Frame warp: menus over a still scene don't flicker.** In God of War Ragnarök's menus with the HUD capture on.
- **[DX] CRT hand-off: faster, and no black screen.** The finished picture is shown with a small shader of its own, and flashes that show the same picture aren't drawn again. The driver prepares the hand-off's shaders in the background; the screen could go black for seconds before.
- **[DX] Reflex's reports come back after frame generation is switched off.** They could stay missing for the rest of the session, and what depends on them with them.
- **[DX] Games aren't held while the shaders are made.** The first start after an update can take up to about half a minute before BFI begins; the game now goes on loading meanwhile.
- **[DX] DLSS frame generation recognised by NVIDIA's updated plugin too.** It has another file name (Hellraiser: Revival). Its self-tune and pacing now wait until frame generation is ruled out; the graphics card had hung there once, which hasn't come back in three runs, but the cause isn't proven.
- **[Vulkan] Frame generation found more reliably.** Also while presentation is slowed and after its frame limit was given up, and again within seconds after a game's menu switched it off (Indiana Jones). Its limit now works with the frame rate cap as well, not only at Refresh rate.
- **[DX] [Vulkan] For bug reports: cost test.** Ctrl+Shift+T while standing still: parts of the presenter are switched off in turn for a few minutes, and a text file beside the log says what each costs. Tones mark the start and the end.
- **[DX] For bug reports: frame capture.** Ctrl+Shift+G writes six game frames with their motion to files beside the log (DirectX 12).
- **[Docs]** Settings guide and example ini: the new settings and hotkeys, the automatic frame rate cap's rules, what Even pacing costs. Tested games: frame generation now listed as working in Control: Resonant, Hellraiser: Revival and Returnal (Returnal not together with RenoDX: highlights flicker, also without BFI); new recommended settings for Oblivion Remastered and Hellraiser: Revival; God of War (2018) and Ragnarök, Pragmata, Onimusha: Way of the Sword, Until Dawn, Silent Hill: Townfall, Days Gone, Indiana Jones.

## [Manager 1.3.26] — 2026-12-23

- **[Manager] Test game.** A button in the **Tools** row: it gets BFI Test Game on first use, adds it to the game list for installing ReShade and BFI Presenter, and starts it.
- **[Manager] Tools from a zip next to the Manager.** A `BFIPresenter-Tools` zip in the Manager's folder is used when it is newer than the one on GitHub, e.g. on a PC without internet.
- **[Tools] BFI Test Game.** A small 3D game with its own motion vectors, for trying frame warp, interpolation and the HUD settings on scenes known to be hard: a car from behind, a running character, a fence in fast turns. It can load the graphics card or the CPU by a set time per frame, and its **cap test** (P, about 9 minutes) runs through twelve such loads and writes down which rate the automatic frame rate cap picked and how soon it settled.
- **[Tools] Picture test.** For development (`tools/picture-test`): renders known scenes through frame warp and interpolation and compares them with what the picture should have been, against a saved baseline.

## [1.0.78] — 2026-12-23

**The automatic frame rate cap keeps working while BFI is paused, goes back up sooner, and no longer stays at a rate the game can't quite hold.**

- **[DX] [Vulkan] Automatic frame rate cap: steps down while BFI is paused.** The hitch guard pauses BFI when refreshes are missed, and the cap waited until it was over. With the graphics card full that could last: in a test with a known load the cap stayed at 60 with the game at 32 fps, and BFI was off for minutes. After 4 steady seconds with the card full it now steps down during the pause too, and BFI comes back.
- **[DX] [Vulkan] Automatic frame rate cap: goes up in one step.** It went up one rate every 15 s, over a minute from 30 back to 48 fps after a heavy area. It now goes straight to a higher rate that clearly fits (20% to spare, 25% at the strobe rate).
- **[DX] [Vulkan] Automatic frame rate cap: goes up sooner once the load has fallen.** The heaviest moments of the last 30 s also counted when they were from before the game got lighter. After 10 s in a row with clearly lighter frames only those 10 s count now, so the first step up comes after about 10 s instead of 24-30.
- **[DX] [Vulkan] Automatic frame rate cap: doesn't stay just short of 36 fps.** Where the next rate is far below (36 to 30 fps) a game up to 10% short is left alone, so that a short dip doesn't cost a rate, but it stayed at 33 of 36 fps with the graphics card full for as long as the load did. After 12 s of that it now steps down.
- **[DX] [Vulkan] Frame warp: Ease off as the motion slows no longer shakes a steady turn.** A small drop in the motion counted as slowing down: frames taking a little longer and shorter by turns, or a point moving slower toward the middle of the picture as the camera turns, had the moved flash held back every other time. Up to 20% less motion is now left alone, a real stop is still held back, and background coming out from behind something near is no longer mistaken for slowing down.
- **[Docs]** Settings guide and example ini: the automatic frame rate cap's new rules. Tested games: The Witcher 3 and Oblivion Remastered.

## [1.0.77] — 2026-12-22 (Manager 1.3.25)

**The automatic frame rate cap reacts to a full graphics card and settles sooner, shadows can stay with a car or a character, and what you change in the settings window is no longer lost.**

- **[DX] [Vulkan] Automatic frame rate cap: steps down when the graphics card is full.** It stepped down only once the frame rate had fallen short; with the card at 95-100% the frames already came unevenly (Hellraiser: Revival: about 13 s at 40 fps before it went to 36). It now steps down after 3 of the last 4 seconds at 97% or more, except where the next rate is far below (36 to 30 fps).
- **[DX] [Vulkan] Automatic frame rate cap: steps down to a rate with some room.** It picked the rate the game just about read, which didn't hold either: 60, 48, 45, then 40 fps took about 17 s of uneven frames. It now leaves about 7%, so it usually gets there in one or two steps.
- **[DX] [Vulkan] Automatic frame rate cap: goes up only if the heaviest moments fit too.** The average of the last seconds decided, so a step up in a light spot failed seconds later. The heaviest moments of the last 30 s must now fit the next rate as well (one stutter isn't counted); after 60 s with room on average it tries anyway.
- **[DX] [Vulkan] Automatic frame rate cap: a small shortfall doesn't take it far down.** Where the next rate is far below (36 to 30 fps), it steps down only when the game is 10% short: 34 of 36 fps for 3 s took it to 30 and back up seconds later (Hellraiser: Revival, four times in 4 minutes).
- **[DX] Automatic frame rate cap: goes up again in games that wait inside their submit.** In Hellraiser: Revival the wait for the cap itself is part of the submit time Reflex reports, so no higher rate ever seemed to fit and it stayed at 36 fps. That wait is now left out, and the graphics card's load counts beside Reflex's own GPU time, which read about 15% low there.
- **[DX] [Vulkan] Frame warp: Keep shadows with the object (test).** `FrameWarpKeepShadows` (**Keep shadows with the object (test)**, off by default): a shadow or reflection stays with a car or a character while the ground under it moves away, but the game's motion is the ground's, so moved flashes carried the shadow off and it flickered behind the car. Where light and dark stayed in place between two game frames, a moved flash now keeps them there and moves only the ground's texture. DriveClub-PC: the flicker is gone. It costs about 0.3-0.5 ms of GPU time per game frame at 4K, so turn it on only in a game that shows it. HUD that isn't captured can leave a faint edge beside it on moving ground. Needs the game's motion with its depth.
- **[DX] [Vulkan] Frame warp: no dark line under a car.** With **Keep contact edges with the object**, a dark copy of a car's lower edge could show on the road a few rows below it, further down the faster the road moved. The ground's slope is now taken into account.
- **[DX] [Vulkan] ReShade's window stays still.** While it is open, frame warp and frame interpolation moved parts of it along with the scene, above all with the HUD capture on. It is now kept as rendered, and the scene beside it is filled from the frame without the window.
- **[DX] [Vulkan] Automatic edge dilation: goes by the motion on the screen.** A character the camera follows stands still on the screen while the background passes behind him, and got a wide rim of background he didn't need. The reach now follows the smaller of the two motions: on the screen, or against what is behind.
- **[DX] [Vulkan] Edge dilation: up to 10.** 5 before. 2-3 suits most games, as the most for **Automatic edge dilation** too; 10 smears far too much in a real game (Oblivion Remastered). Self-tune still goes up to 5.
- **[DX] [Vulkan] Self-tune rests once it has settled.** Its scoring cost 1.0-1.4 ms of GPU time in Hellraiser: Revival all the time. After about 24 s of motion without a change it now rests for 2 minutes, checks again, then rests for 4, 8 and at most 10. **Measure only** never rests.
- **[DX] Changes not saved are kept when the resolution changes.** The settings file was read again with every new swap chain (a new resolution or display mode), and what was changed in the settings window and not saved was lost.
- **[DX] Edits to the settings file are picked up while the game runs.** `AutoReloadIni` (**Pick up changes to the ini**, on by default): `BFIPresenter.ini` saved in an editor is read within a second or two, as the Vulkan layer already did.
- **[DX] [Vulkan] Only what changed is taken, and only what changed is saved.** An edited file changes only the settings edited in it, so unsaved changes in the settings window stay; on Vulkan the whole file was read. **Save** writes only what you changed. **Reload ini** and Ctrl+Shift+R read everything and drop unsaved changes.
- **[DX] Changed defaults in existing settings files.** Only fixes are switched, once, where the file still has exactly the old default (`ReflexAlign`, `GameFrameStatistics`), and the settings window now says so and can put them back. **Furthest ahead** at 1.0 is no longer changed to 0.8.
- **[DX] The log gives the GPU time of each part of the game's motion.** HUD mask, motion, self-tune and scale check, and HUD layer, every 10 s.
- **[Manager] Backups: how many to keep.** Under **Backups**: **Keep last** (3 per game by default, or all). When a change to a game goes through, that game's older backups are deleted. The row shows how much space they take, with **Delete old** and **Delete all**.
- **[Manager] Downloads are checked.** A download that was cut off, or doesn't match the SHA-256 GitHub lists for it, is refused with a message instead of being installed.
- **[Manager] Video guide.** A button that opens the list of videos in your browser.
- **[Docs]** Settings guide and example ini: the automatic frame rate cap's new rules, Keep shadows with the object, Self-tune's rests, Edge dilation and Automatic edge dilation, the settings file. Tested games: Hellraiser: Revival, Riven and DriveClub-PC.
- **[Tools]** A test for reading and saving the settings file (`tools/ini-test`).

## [Manager 1.3.24] — 2026-12-20

- **[Manager] What's new: long entries no longer split inside a word.** An entry without a short bold title was cut at 120 characters for its title, wherever that fell, so a word was split between the title and the text below it ("drop" / "ped"). It is now cut at the last space before that, with "..." at the end of the title and the start of the text.
- **[Manager] What's new: fractions shown.** The window's font has no characters for fractions such as 3/5 and 2/3, so they showed as "?" (the 36 fps entry of 1.0.76); they are now written out with a slash.

## [1.0.76] — 2026-12-20

**Edge dilation can tune itself, the motion vector scale can be checked, and a car's lower outline no longer slides down the road.**

- **[DX] [Vulkan] Frame warp: Self-tune (test).** `FrameWarpSelfTune` (**Self-tune (test)**, under **Edge dilation**, DX12 and Vulkan 64-bit, off by default): every third game frame the frame is moved on with three reaches -- one depth texel less than the centre, the centre and one more -- and each is compared with the next game frame where outlines move. The errors are summed over 3 s windows and shown in the settings window and the log.
  - **Measure only** changes nothing on screen; the centre is the **Edge dilation** set.
  - **Adjust Edge dilation** moves the centre half a texel toward a side at least 0.5% better, in three windows in a row with real motion (where moving the frame clearly beats leaving it; near-still windows leaned toward less), up to 5. It starts from **Edge dilation** and is kept per game (`SelfTuneDilateHalf` in `BFIPresenter_learned.ini`; **Forget this game** clears it).
  - **Prefer less dilation** (`FrameWarpSelfTuneLean`, default 0.5, 0–2 texels): what is used is the centre less this -- the scores count every misplaced pixel alike, while under BFI the strip dilation drags along shows more than a thin outline.
  - Three small extra passes every third game frame; not with frame generation. Where it settled: The Witcher 3 around 1.0–1.5, Oblivion Remastered 1.5–2.5, DriveClub-PC 2.0–2.5.
- **[DX] [Vulkan] Frame warp: Check the motion vector scale (measure only).** `FrameWarpGameMotionScaleCheck` (**Check the motion vector scale (test)**, under **Motion vector scale**, DX12 and Vulkan 64-bit, off by default): every third game frame the game's vectors at 0.5, 0.667, 1, 1.5 and 2 times move the frame on by one game frame and are compared with the next game frame wherever the picture moves; every 5 s each scale's error against 1.0 is shown -- the lowest is the scale the game needs. Nothing on screen changes. DriveClub-PC and Oblivion Remastered: 1.0.
- **[DX] [Vulkan] The self-tune and the scale check are scored on the frame from before ReShade's effects.** Where there is one: a CRT mask, scanlines and grain stay put on screen while the picture moves, so after them every moved candidate scored worse than none and the differences were lost (DriveClub-PC's scale check said "too little motion to tell" in almost every window).
- **[DX] [Vulkan] Frame warp: Keep contact edges with the object (test).** `FrameWarpContactEdges` (**Keep contact edges with the object (test)**, under **Motion vector scale**, on by default): where a car or a foot meets the ground the two are almost the same distance away, and from a chase camera the road just below the bumper is a little nearer than the bumper.
  - **Edge dilation** takes the motion only of something at least 3% nearer, and not of a surface that keeps coming nearer past the edge (the ground): it gave the car's lower edge the road's motion, and the outline slid down the road on moved flashes, a moving shadow under the car (DriveClub-PC).
  - **A match in the next frame allows 15% of the move as well as 2 pixels:** fast road seen in perspective changes its motion along the move itself, so none of it matched at speed, and frame interpolation filled the whole band from the frame before -- copies of the car's exhausts, doubled.
  - **Frame warp:** road coming out from under something that moves with the camera, which the frame never showed, stays in place instead of being filled with copies of the car (a short still strip). **Show it** (`FrameWarpVectorsDebug`) tints it magenta.
  - DriveClub-PC: the shadow gone with frame interpolation; The Witcher 3 and Oblivion Remastered: no change to be seen.
- **[DX] [Vulkan] Automatic frame rate cap: 36 fps.** 3/5 of the strobe rate (36 fps with a 60 Hz strobe, 3 game frames per 5 flashes) between 1/2 and 2/3: a game just short of 40 steps down by a tenth first instead of a quarter (Riven, Oblivion Remastered, The Witcher 3: switching between 30, 36 and 40 was seamless).
- **[DX] [Vulkan] Automatic frame rate cap: steps down on skipped frames.** It stepped down only when the game's rate fell short; a game that held its rate on average but skipped a frame or two every second stayed there and stuttered (a Vulkan test game at 45 and 60 fps). It now also steps down after 3 of the last 5 seconds with 2 or more skipped frames (at the strobe rate itself, missed cycles), and a second with a skipped frame doesn't count toward a step up; the strobe rate itself needs 15% to spare (5% for the others).
- **[DX] [Vulkan] Automatic frame rate cap: 8 s after a hitch.** 3 s before; it waits this long before it judges again: a game still catching up after a load dropped a step for one slow second (Oblivion Remastered: 40 to 30, then a visible snap as it settled).
- **[DX] [Vulkan] BFI off: the automatic frame rate cap and frame warp's Only from use a 60 Hz reference.** With BFI off every refresh is a cycle: the automatic cap built its rates from 120 Hz and started at 60 fps, above the 45 set, and **Only from** asked for 90 fps at its default 75%; a lowered value let frame warp switch on and off around the game's rate. Frame warp and frame interpolation are made for BFI: with BFI off every refresh is a cycle to fill, about twice the GPU work (Oblivion Remastered: 30 fps fell to 21).
- **[Vulkan] The frame rate cap is also held at the game's Reflex sleep.** Where the game calls it, as the DX add-on holds it at the frame start: held only after the game's present, the game's Reflex sleep still started each frame when the GPU was ready, so its frames began unevenly (36 fps held, yet it didn't look even, in a Vulkan test game). Where the game's sleeps don't come once per frame, it is left to the hold after the present.
- **[Vulkan] Frame generation found from Reflex sleeps only near a whole ratio.** A Vulkan test game slept irregularly (41–46 sleeps at 60–70 fps); 1.5–1.7 presents per sleep read as frame generation 10 times in 2 minutes, and each time the automatic frame rate cap went off and started again at 60. It now needs 2×, 3× or 4× within 0.2, and after it is found and lost 3 times within 3 minutes it isn't looked for again that session.
- **[Docs]** Settings guide: two pictures -- Edge dilation per depth texel at 0, 1–2 and too much, with the self-tune's three reaches; and Keep contact edges with the object from a chase camera (frame warp and frame interpolation), with the motion vector scale check. Self-tune, Check the motion vector scale, Keep contact edges with the object; the automatic frame rate cap's 36 fps and its new rules; Only from and frame warp with BFI off. Example ini: the same. Tested games: DriveClub-PC at Motion vector scale 1 with Keep contact edges with the object.

## [1.0.75] — 2026-12-18 (Manager 1.3.23)

**Zoom in for the screen edges, and the motion measured from the picture where a game's vectors move a character like the scenery.**

- **[DX] [Vulkan] Frame warp: Zoom in (screen edges).** `FrameWarpZoom` (**Zoom in (screen edges)**, under **Screen edges**, 0–8%, off by default): every flash is zoomed in a little, moved or not, so a margin around the screen is hidden and a moved flash takes what a pan brings in from there -- real picture instead of the fade, mirror or repeat (those still cover a pan wider than the margin). 2–3% to start; more costs a little sharpness (the zoomed picture is read like a moved flash, Catmull-Rom). The whole picture is zoomed, HUD included, so HUD at the screen's corners is cut a little. With CRT-Standalone in ReShade, use its geometry zoom instead (zooming here would scale its mask and scanlines too); with the CRT hand-off the mask is drawn after the zoom.
- **[DX] [Vulkan] Frame warp: Measured motion where the game's is wrong (test).** `FrameWarpMeasuredWhereWrong` (off by default): with the game's motion, the motion is also measured from the picture, and where the two disagree on the whole of something in front of what lies behind it, the measured motion is used. For a game whose character stutters while the scene moves smoothly: in a Vulkan test the character's vectors moved him like the scenery, so each moved flash put him in the wrong place and the next real frame put him back.
  - **Decided in a pass of its own:** once per pair of frames, at 1/8 of the frame, where the two motions disagree, something clearly farther lies within 160 px (the game's depth), and most of the thing in front disagrees too (at least 60% of the points on it out to 64 px) -- a swinging skirt or a leg, where the game's vectors hold the animation, doesn't count (The Witcher 3, Oblivion Remastered: left on the game's vectors). Faded in and out over frames.
  - **Per pixel by depth:** only pixels clearly nearer than what lies behind take it, so the switch follows the outline in the game's depth, not the pass's cells; walls, ground and fog keep the game's vectors.
  - Frame warp and frame interpolation; **Edge dilation** at 5 helps. Leave it off where characters move as smoothly as the scene.
  - `FrameWarpVectorsDebug` (**Show where it is used**, under it): moved flashes tinted orange where the measured motion is used, yellow where the two disagree and the game's is kept.
- **[Manager] The DX zip found by its name in either form.** From 1.0.72 the release's DX zip was named `BFIPresenter-1.0.7x-DX.zip`, and the Manager only looked for `BFIPresenter-DX`: it showed "add-on -" and didn't update DX games. It now finds "-dx" anywhere in the file name. The release zips are named `BFIPresenter-DX-vX.zip` and `BFIPresenter-Vulkan-vX.zip` again.
- **[Manager] A release kept here is used only if it has every part.** A release downloaded while its DX zip wasn't found was kept with the Vulkan layer only, and used from then on (its version matched the release), so the DX add-on never came. A kept release now counts only if it has every part the release on GitHub has; otherwise it is downloaded again.
- **[Docs]** Settings guide and example ini: Zoom in (screen edges); Measured motion where the game's is wrong and its tint.

## [1.0.74] — 2026-12-18

**The frame rate cap can pick its rate by itself: the highest rate on the strobe cycle the game holds right now.**

- **[DX] [Vulkan] Frame rate cap: Automatic.** `CapFpsAuto` (**Automatic: the highest rate the game holds now**, under the frame rate cap, off by default): the rate is picked from simple fractions of the strobe rate (1/2, 2/3, 3/4, 4/5 and 1×: 30, 40, 45, 48 and 60 fps with a 60 Hz strobe), up to the **Frame rate** set, so the flashes keep a steady pattern and each new rate goes straight to frame warp's Even pacing. **Frame rate** becomes the highest it goes, and where it starts. The overlay shows the rate in use ("now 40 fps", and "(automatic)" in the **In use** line).
  - **Down:** when the game falls short (3 of the last 4 s under 95% of the rate, or the median of the last 3 s under 97.5% -- 5 s when a stutter is among them), straight to a rate the game reads. Where the rate below is far (40 to 30 fps), only under 95% counts. Not within 3 s of a load or a hitch.
  - **Up:** after 15 s with the game's frames fitting the next rate with 5% to spare (by Reflex's reports where the game has them, else by the GPU load and the presenter's hold); one second off in the 15 is forgiven.
  - **A step up that fails** goes back to the rate it came from and isn't tried again for 1 minute, then 2, 4, 8 (at most 10). Where the GPU was the limit (90% busy or more), the next try also needs lighter frames, for 2 minutes after that wait; where it had room (Witcher 3 in towns: 34 fps of 40 with the GPU at 62–78%), only the wait applies. A rate held for 2 minutes forgets its failed tries. With the game over its video memory budget it doesn't step up, and a try spoiled by it isn't counted.
  - **[Vulkan] At the strobe rate** the game is capped as one frame per strobe cycle (the cap Refresh rate steps down to), counted on the presenter's refreshes: at 60 fps the frame rate cap, held after the present, read 53–56 fps and stepped down to 48 in DriveClub-PC, where Refresh rate holds a straight 60.
  - Frame generation makes it stand aside, as the frame rate cap does.
  - Made for games whose frame rate varies by area and that still pace well at 40–45 fps (Oblivion Remastered, The Witcher 3, Riven). A game that holds close to 60 and falls apart below it is better at Refresh rate with frame warp filling (DriveClub-PC); a game limited by stutters at a fixed rate (Hellraiser: Revival at 45).
- **[DX] [Vulkan] Frame rate cap: the warnings use the rate in use.** "The game is below the cap's frame rate" and the amber **In use** line compared the game with the **Frame rate** slider (30 of 60 fps with the automatic cap at 30). They now use the rate in use; with Automatic only at its lowest rate, as above it the cap steps down itself. "Game frames reach the strobe unevenly" is no longer shown at the frame rate cap, where a flash without a new frame is expected and frame warp fills it.
- **[DX] [Vulkan] Frame rate cap: a note when the rate is above the strobe rate.** A **Frame rate** above the strobe rate (e.g. 180 fps with a 120 Hz strobe at 240 Hz, 2 frames per cycle) makes frames that are never shown; the overlay now says so, and with Automatic that it goes up to the strobe rate.
- **[DX] [Vulkan] Frame warp at the frame rate cap: Only from gives way to the rate set.** **Only from** (75% of the strobe rate by default) stopped frame warp at 40 fps on a 60 Hz strobe (67%) and at the automatic cap's 30 (50%) unless it was lowered by hand. At the frame rate cap frame warp now keeps working down to 90% of the rate set, and with Automatic down to 90% of its lowest rate.
- **[DX] [Vulkan]** Frame warp's and Even pacing's tooltips name both uses: a few missing frames just under the strobe rate, and Even pacing with the frame rate cap for a steady lower rate.
- **[DX]** The **Frame rate** slider's tooltip shows on the slider again (it showed on the checkbox below it).
- **[DX] [Vulkan]** The timing log writes the frame rate cap's rate in use and whether Automatic picked it (`cap_fps`, `cap_fps_auto`, at the end of the DX reflex CSV and the Vulkan log CSV).
- **[Tools]** Log analyzer: the frame rate cap. Each rate gets a row of its own (e.g. "Frame rate cap 40 fps (automatic)"); a flash without a new frame counts as expected where the rate's pattern has one, and only repeats beyond that and skips count against the cadence; a finding sums up the automatic frame rate cap (changes of rate, time at each rate, steps up that didn't hold and why); frame warp with Even pacing is reported as the flashes it moved. Older DX logs take the rate from the game's frame rate.
- **[Docs]** Settings guide and example ini: the automatic frame rate cap. Settings guide: frame warp's sections revised for its two uses (a few missing frames near the strobe rate; Even pacing with the frame rate cap at 30–48 fps or any rate the game holds), a starting point for games that can't hold 60, and three pictures of which flashes are moved and at what latency -- frame warp with and without Even pacing, frame warp against frame interpolation (fill-only and Even pacing), and both with the frame rate cap and its Automatic rate. Tested games: The Elder Scrolls IV: Oblivion Remastered, The Witcher 3 (the automatic cap, and its video memory filling up after about 6–7 minutes in some areas), Riven (2023) and DriveClub-PC (Refresh rate rather than the automatic cap).

## [1.0.73] — 2026-12-17

**A frame rate cap of your own: the game held to e.g. 45 fps, between the steps the other caps give, for frame warp's Even pacing.**

- **[DX] [Vulkan] Game frame cap: Frame rate.** `CapGameToRefresh=6` with `CapFps` (20–240 fps, default 45): the game is held to that frame rate, like a frame limiter, e.g. 45 or 50 fps where 60 drops frames and 40 leaves headroom. DX holds it at the game's frame start, or with Reflex's frame limit in Reflex games; Vulkan right after the game's present. A new image then comes on some flashes and not others, so use it with frame warp's **Even pacing** (the overlay warns without it).
  - **On the strobe cycle:** where the rate is a simple fraction of the strobe cycle (e.g. 30, 40, 45 or 48 fps with a 60 Hz strobe), the releases are kept in step with it, so the pattern of flashes doesn't drift; on the PC's clock alone, frames crossed the lit refresh's pick every so often (at 40 fps the 1-2-1-2 pattern broke for 16% of frames in a Vulkan test). A late frame is never held back for the next step.
  - **Even pacing goes as far as the rate needs:** at this cap a picture may be moved up to one whole game frame ahead, whatever **Furthest ahead** is set to; a lower limit cut short the last flash before a new frame and the motion stepped unevenly.
  - **[DX] With Reflex:** in games with NVIDIA Reflex, Reflex's frame limit holds it (**Hold it with Reflex's frame limit**, `CapFpsWithReflex`, on by default, its own choice apart from Half and Quarter's opt-in `CapWithReflex`): usually much quicker (Control: Resonant at 35 fps: 11–27 ms from simulation to present against about 85 ms with the presenter's hold). Turn it off where it stutters (Hellraiser: Revival).
  - **Frames ahead:** the automatic setting goes to 2 when the game stays more than 10% short of the cap for 5 s (not below half of it, e.g. during a load), and back to 1 once it holds 97% of the cap with more than 6 ms to spare per frame for 10 s; the time in Reflex's sleep counts as spare time.
  - **Frame generation:** while it is active the frame rate cap stands aside and the game is capped as at Refresh rate (the automatic frame cap: one presented frame per strobe cycle).
- **[DX] HUD capture: a HUD texture the game redraws only when its HUD changes.** Returnal draws into its HUD texture only when something on the HUD changes (twice in 10 s looking at the ground) and blends the same texture over every frame in between; the capture used a copy at most 0.1 s old, so most frames had none and the HUD moved with the scene. Once a game is seen doing this, its last copy is used until it draws into the texture again or clears it with nothing in it, for the session, and it is copied again right before the frame goes to the screen; other games copy as before.
- **[DX] HUD capture with RenoDX.** RenoDX's resource upgrades make the game draw into RenoDX's own copies of its textures, so the HUD texture captured here stays empty and the scene copy differs from the whole frame (the whole picture held still for 10 s or more). The log now names RenoDX when it is loaded (set its **B8G8R8A8_TYPELESS** upgrade to Off, in its Advanced settings, then restart the game), and a scene copy that differs from all of the frame is dropped after about 6 s.
- **[DX] [Vulkan] Automatic frames ahead: a cap change lets it try 1 again.** Once it had needed 2 twice within a minute it stayed at 2 for the session, also after a change to a cap the game holds easily (Oblivion Remastered: locked at Refresh rate, then 32 and 40 fps at 63–81% GPU stayed at 2). Changing the cap or its rate now clears that.
- **[Docs]** Settings guide and example ini: the frame rate cap; HUD capture in Returnal and with RenoDX. Tested games: Control: Resonant (35 fps with Reflex's frame limit), Clive Barker's Hellraiser: Revival (45 fps with the presenter's hold), The Elder Scrolls IV: Oblivion Remastered (30 fps outdoors, 40 indoors, with Reflex's frame limit) The Witcher 3 (30 fps with Reflex's frame limit, without frame generation) and Returnal (HUD capture with RenoDX's 8-bit upgrade off).

## [1.0.72] — 2026-12-16

**The HUD capture works in Clive Barker's Hellraiser: Revival, and a crash with the CRT hand-off after closing ReShade's window is fixed.**

- **[DX] HUD capture: Find full-screen passes drawn indexed.** `HudCaptureIndexedPasses` (**Find full-screen passes drawn indexed**, under **Capture the HUD from the game's drawing**, off by default): the HUD capture finds the HUD by the full-screen pass that puts the finished scene into a frame-sized target before the HUD is drawn into it. Hellraiser draws that pass as an indexed triangle, which the capture didn't count, so it found nothing and the HUD moved with the picture. With this on, such a triangle counts where the game's viewport covers the whole target (a blurred box behind the HUD's text, drawn the same way into a small viewport, stays part of the HUD). Restart the game after turning it on. Off by default: in the Exodus demo it made copies at the wrong moments and hung the GPU when DLSS was switched off and on.
- **[DX] HUD capture: the HUD mask compared in the copies' own encoding.** The HUD mask from the capture's copies before and after the HUD used whatever way of comparing was kept for the game. Where that was one made for DLSS's output (Hellraiser: "HDR10 frame against a linear scRGB picture"), one copy was decoded from PQ and the other not, the bright parts of the picture counted as HUD and almost the whole frame was held still while moving (motion looked strobed). The two copies are now always compared as they are, and the mask takes in the HUD's soft glow and coloured fringe as well, so they don't move with the scene and get drawn out into streaks by Soften uncertain fill; the HUD layer holds two pixels beside the HUD (one before).
- **[DX] CRT hand-off: crash after closing ReShade's window.** Five seconds after ReShade's window closes, the copies made for it are freed. That happened on the game's thread while the presenter could be recording a frame that used them, and the driver then read freed memory on the presenter's thread (Hellraiser: an access violation at the same moment as "the copies made for ReShade's window freed"). Those textures are now released only after the presenter has finished any frame that may use them.
- **[DX] CRT hand-off: its switch logged only in use, with a margin.** "CRT hand-off: most flashes are moved by frame warp" and back were logged with the hand-off off too, where they change nothing. The switch now goes on above 60% of flashes moved and off again below 45% (it flipped every few seconds with Even pacing near 60%).
- **[DX] Automatic frame cap: why it stops and starts, in the log.** The game frame cap at the start, each change of it, whether the automatic frame cap is in use or not and why (switched off, the cap isn't Refresh rate, BFI off, one refresh per flash, refresh rate not measured, frame generation without Reflex reports, the frame limit for frame generation), and when the frame limit is wanted on or off.
- **[Vulkan]** Version 1.0.72; no changes.
- **[Docs]** Tested games: Clive Barker's Hellraiser: Revival (the full game; the demo's notes kept) with its HDR setup in `Engine.ini` and RenoDX, the 40 fps setup with Even pacing (at 60 fps the full game drops frames in heavier areas), and the HUD capture with Find full-screen passes drawn indexed; the Exodus demo with CRT-Standalone; Control: Resonant with a Custom cap of 3 (40 fps) and Even pacing where there is headroom. The settings guide and example ini: Find full-screen passes drawn indexed.

## [1.0.71] — 2026-12-14

**Frame warp no longer switches on and off at its lower limit, and Soften uncertain fill and the HUD hold work with CRT-Standalone.**

- **[DX] [Vulkan] Frame warp: a margin below Only from.** Once on, frame warp stays on down to 5 points below **Only from (% of the strobe rate)**, so a game whose frame rate wobbles right at the limit no longer switches it on and off every few seconds (Riven at 24–25 fps against a 60 Hz strobe read 39–41% against 40). The limit now goes down to 30% (40 before).
- **[DX] Soften uncertain fill with CRT-Standalone: no white dots.** The smear laid the HUD layer on as a moved pixel does, taking off the HUD of the place it would have come from — with CRT-Standalone that layer is faintly see-through in specks all over (its grain), and each speck turned the smear into a white dot. Only the HUD of the place shown now goes on top. The smear's taps are also the same at every pixel (no per-pixel jitter), each weighted down by its brightness, and any out of range are left out.
- **[DX] Also hold what's drawn after the HUD texture with CRT-Standalone.** It found what the game drew after its HUD where the finished frame differs from the game's own scene copy — with CRT-Standalone's mask, scanlines and grain that was everywhere, the whole picture was held still and frame warp moved nothing (the Exodus demo: as choppy as without it). The comparison now uses the frame from before ReShade's effects; the HUD's colour stays the finished frame's (with the CRT hand-off, the earlier one's, as the CRT is drawn after frame warp) — taking it from before the effects without the hand-off left the CRT's mask as dots around the moving crosshair and HUD.
- **[Docs]** Only from's new range and margin; with CRT-Standalone without the hand-off, Snap moves remove the moiré of scanlines moved by frame warp, and the hand-off's cost together with frame warp (the Exodus demo at 4K: 45 fps without it, 31–33 with it).

## [1.0.70] — 2026-12-13

**Soften uncertain fill now smears along the motion, and a swap chain wrapped by another `dxgi.dll` is left alone instead of crashing the game.**

- **[DX] Soften uncertain fill: a smear along the motion.** `FrameWarpSoftFill` no longer takes a round blur of everything around the place: background coming out from behind something moving is smeared along that thing's move against the background, from samples as far away as the background only (the moving thing's own edge is what was copied before), as long as the move, with a little noise between pixels so no bands show. With **Screen edges** at 2 (repeat), the strip a pan brings in is smeared inward and faded in over a few pixels; fade (0, default) still looked best. God of War Ragnarök: the outline copies beside Kratos turn into a soft streak, better than 1.0.69's blur; 0.5 is a good starting point (default stays off). After the edge blur of [chasmlol's reflex2-framewarp-reshade](https://github.com/chasmlol/reflex2-framewarp-reshade) (MIT).
- **[DX] A swap chain wrapped by another `dxgi.dll` is left alone.** With FINAL FANTASY VII REMAKE and Luma's own `dxgi.dll`, which loads `ReShade64.dll` itself, the swap chain below ReShade is a wrapper made at run time (the log: "implemented by unknown"). It took the presenter's queue at the game's first resize and refused it at the next, and the game crashed (1.0.68) or lost its device (1.0.69) — also with BFI switched off at that resize. Such a swap chain is no longer managed: the game runs as without BFI, the overlay says why, and `ManageUnknownSwapChain=1` tries anyway. 1.0.69's note that its frame check stops this crash was wrong: the game's frames did reach the presenter. That check stays as a safeguard. Thanks to teezaken for the testing and logs (issue #165).
- **[Vulkan]** Version 1.0.70; no changes.
- **[Docs]** The settings guide and example ini: Soften uncertain fill as a smear, with 0.5 to start, and the section on a mod's own `dxgi.dll`.

## [1.0.69] — 2026-12-12

**Frame warp can soften the background it uncovers, and a mod's own `dxgi.dll` that sends the game's frames around the presenter switches BFI off instead of crashing the game.**

- **[DX] Frame warp: Soften uncertain fill.** `FrameWarpSoftFill` (**Soften uncertain fill**, 0–1, off by default, under **Moving the last frame**): background coming out from behind something moving, which the game's frame doesn't show yet, is filled with a small blur instead of sharp copies of the moving edge (repeated outlines and torn streaks beside a character, which BFI shows sharply on every moved flash). Higher is a wider blur. Frame warp only. Control at 35–37 fps: the fill beside a moving character less noticeable. Two other fill tests tried alongside it (keeping the sharp filter from overshooting on edges, and edges following the picture's outline instead of the game's motion grid) showed no visible benefit and were left out.
- **[DX] A mod's own `dxgi.dll`: BFI off instead of a crash.** With FINAL FANTASY VII REMAKE and a Luma `dxgi.dll` that loads `ReShade64.dll` itself (issue #165, thanks to teezaken for the report and logs), the game's frames went past the presenter's hook straight to DirectX while the presenter presented the same swap chain, and the game crashed in D3D12 as the presenter started. The presenter now compares ReShade's presents with the ones that reach its hook; when several in a row don't, it switches BFI off for the session, says so in the overlay, and logs which modules sit in the swap chain's path. Luma's ReShade add-on versions (ReShade as `dxgi.dll`) are not affected.
- **[DX] HUD texture settings greyed out when not in use.** **Also hold what's drawn after the HUD texture** and the HUD curve, scale and move sliders are greyed out, with a note, while the HUD isn't taken from the game's own HUD texture (God of War Ragnarök: they did nothing there, as its HUD comes from elsewhere).
- **[Vulkan]** Version 1.0.69; no changes.
- **[Docs]** The settings guide and example ini: Soften uncertain fill, and a mod's own `dxgi.dll` under the compatibility switches.

## [1.0.68] — 2026-12-11

**Turning off Show what frame warp holds still is saved.**

- **[DX] Show what frame warp holds still: turning it off is saved.** The checkbox (v1.0.66) was never written to the ini, so where `FrameWarpHudLayerDebug=1` was set there, the green and magenta tint came back at every start however often it was turned off. Turning it off now writes `FrameWarpHudLayerDebug=0` at once (and **Save** writes it while it's off); turning it on still lasts only for the session.

## [1.0.67] — 2026-12-11

**The HUD capture no longer pauses itself after a while with Also hold what's drawn after the HUD texture on.**

- **[DX] HUD capture: no pause with Also hold what's drawn after the HUD texture.** With `HudCaptureAfterHud` on, its copies of the game's last target and the copy of the game's scene taken before its HUD textures are blended in went into the same copy, in different formats (the Exodus demo: 10-bit and 16-bit float). When both ran, the copy was made anew each second, and after 6 times in 10 s the HUD capture paused itself for the rest of the session ("HUD capture paused for this session: the textures it copies keep changing size or format"), in the Exodus demo after about 45 minutes. The scene copy is no longer taken while the option is on (its copies take its place). Tested for about an hour in the Exodus demo; with the option off nothing changes.

## [1.0.66] — 2026-12-11

**Frame warp can hold a HUD the game bends, scales or moves onto the screen, and what it draws onto the frame after its HUD texture.**

- **[DX] HUD capture: HUD curve, scale and move.** `FrameWarpHudCurve`, `FrameWarpHudScaleX`, `FrameWarpHudScaleY`, `FrameWarpHudMoveX`, `FrameWarpHudMoveY` (**HUD curve**, **HUD scale across**, **HUD scale down**, **HUD move right**, **HUD move down**, tests, under **Capture the HUD from the game's drawing**): for a game that draws its HUD flat into its HUD texture but shows it on the screen bent from the middle out (a curved display or visor), smaller, larger or moved. The presenter reads the HUD texture where the game puts each point on the screen, so what frame warp holds still lines up with the HUD; with the defaults (0 and 1) the HUD texture is read as before. The Exodus demo: its HUD panels doubled with frame warp, the held parts flat and straight while the HUD on screen curved; now held where they are shown. Remembered per game.
- **[DX] HUD capture: also hold what's drawn after the HUD texture.** `HudCaptureAfterHud` (**Also hold what's drawn after the HUD texture**, off by default, a test): for a game that draws part of its HUD straight onto the frame after blending its HUD texture in (the Exodus demo: two icons at the bottom left). The presenter follows the target the game copies to the screen at the end of each frame and copies it before the first draws a later command list makes into it and again when the game is done with it; what those last draws add is held still too. Remembered per game; with it off the HUD capture works as in v1.0.65.
- **[DX] Frame warp: Show what frame warp holds still.** A checkbox under **Capture the HUD from the game's drawing** for `FrameWarpHudLayerDebug` (green where the HUD layer holds the HUD, magenta where only the HUD mask does), for setting the sliders above. Not saved: off again at the next start.
- **[Docs]** The settings guide and example ini: the new HUD settings. The tested-games list: the Exodus demo (its HUD settings, motion blur off through `Engine.ini`, DLSS turned off and on once per launch); Control Resonant: Quarter refresh with frame warp's interpolation and Reflex's frame limit, Ease off as the motion slows off with even pacing.

## [1.0.65] — 2026-12-10

**Frame warp keeps Control Resonant's prompts and button hints still too.**

- **[DX] HUD capture: a HUD texture drawn into again after its copy is copied again.** The game's HUD texture was copied the first time the game switched it from a render target; Control Resonant draws its HUD into the same texture in several passes, with its prompt boxes and button hints made in small textures of their own and added in the later ones, so those weren't in the copy and frame warp moved them with the scene (a doubled prompt box while turning the camera). Now a HUD texture bound again in the same frame is copied again when the game is done with it (at most 8 times a frame), and the last copy is the one used. The 10-s HUD capture log line counts these. Control Resonant: the prompt boxes, icons and button hints held still; a faint blue glow beside the button hints still moves (it isn't in the HUD texture, most likely added by the game's last pass).
- **[Docs]** The settings guide and the tested-games list: Control Resonant's HUD.

## [1.0.64] — 2026-12-10

**Frame warp can ease off the moment the controller and mouse let go, reading a DualSense directly, and the HUD capture no longer gives up on a game's HUD texture while its HUD is hidden.**

- **[DX] [Vulkan] Frame warp: ease off when the controller and mouse let go.** `FrameWarpInputEase` (**Ease off when the controller and mouse let go**, off by default, a test, 64-bit), right below **Ease off as the motion slows** (Vulkan: above **Snap moves**): as soon as both sticks are back in the middle and the mouse rests, a filled flash is moved less and less, instead of waiting for the game's frames to show the camera slowing, so a stop overshoots and snaps back less at lower frame rates. A stick pulled back counts as letting go before it reaches the middle, and flicking the right stick the other way stops the move for 100 ms. **How quickly** (`FrameWarpInputEaseMs`, default 60 ms): Oblivion Remastered at 30–40 fps was choppy at 40 and hardly different from off at 80. Read only: the mouse where the game reads its raw input, a controller where it reads XInput (every XInput DLL, also one loaded later), and a DualSense, DualSense Edge or DualShock 4 directly over USB or Bluetooth, also through the DS5Dongle; Windows hands each program its own copy of the controller's reports, so the game loses nothing. Where no input is seen for 3 s (a game that reads its input some other way), flashes are left alone. Every 10 s the log says how many moved flashes it eased off. Oblivion Remastered (Xbox mode) and Control Resonant (native DualSense, 30 fps): stops a bit cleaner. Vulkan: the controller read directly in Indiana Jones and the Great Circle (DualSense Edge) and with a DualShock 4.
- **[DX] [Vulkan] Frame warp: whole pixels.** `FrameWarpWholePixels` (**Whole pixels**, off by default, a test): a moved flash takes each pixel whole from the game's frame instead of blending it from the pixels around the spot it moved to, so it stays as sharp as a flash shown as rendered; fine detail steps by whole pixels. Oblivion Remastered: backgrounds behind branches perhaps a little sharper, a little more aliasing. Idea from [xPoiler's Reshade-Asynchronous-Reprojection](https://github.com/xPoiler/Reshade-Asynchronous-Reprojection).
- **[DX] HUD capture: stays on the game's HUD texture while its HUD is hidden.** Where that texture stayed empty for 3 s, the frame was copied before and after the HUD instead; in Oblivion Remastered with its HUD hidden, the copy before the HUD took the moon's pass, and the moon was held still in the middle of the moving sky. A game that has drawn its HUD there in at least half of its frames now keeps to it: an empty texture means no HUD on screen. Oblivion Remastered and The Witcher 3: no more copies of the frame.
- **[Docs]** Settings guide and example ini: `FrameWarpInputEase`, `FrameWarpInputEaseMs`, `FrameWarpWholePixels`, the HUD texture kept; the tested-games list: Control Resonant at DLSS Balanced and Quarter refresh with frame warp (at Refresh it kept the graphics card at 99%, and the strobe flickered).

## [1.0.63] — 2026-12-10

**Frame warp keeps Control Resonant's HUD still, and the game's frame statistics report its frames the way a real swap chain does.**

- **[DX] HUD capture: a 16-bit float HUD texture.** Control Resonant draws its HUD into a frame-sized 16-bit float texture of its own and never clears it with a clear call, so the HUD capture didn't find it, and frame warp moved the objective text with the scene (a doubled copy while turning the camera). **Also look for a 16-bit float HUD texture (can crash)** (`HudCaptureFloat`, under **Capture the HUD from the game's drawing**, off by default) takes such a texture as the HUD texture when the game draws only small things into it (text, icons); one that gets a full-screen pass is left alone for the session. It goes by the texture's size and format alone, so a wrong pick can freeze or crash a game: then set `HudCaptureFloat=0` in `BFIPresenter.ini` before starting it again. Control Resonant: the HUD mostly held still. Returnal: no change.
- **[DX] Frame warp: the HUD mask from DLSS's output through Streamline too.** In games without a HUD-less picture, DLSS's output stood in for one only where the game called DLSS directly; a game calling it through Streamline (Control Resonant, with ray reconstruction) had no HUD mask at all. Its output is now copied after the Streamline call as well.
- **[DX] Frame statistics: each frame at the refresh it was first shown.** `GameFrameStatistics=2` (the new default; an ini with 1 is moved to 2 once): the newest frame shown is reported at the refresh it first appeared, until a newer one is shown, as a real swap chain reports it; before, it was reported at the latest refresh every time. Found with Control Resonant, whose DLSS frame generation reads these well over a thousand times a second.
- **[DX] `FrameWarpHudLayerDebug`: the HUD mask tinted magenta** where no HUD layer is used (green still shows the HUD layer).
- **[DX] Known issue: Control Resonant's DLSS frame generation.** On an RTX 5080 (driver 616.56) it drops to about 30 fps a few seconds after it starts, with G-SYNC off and Vertical Sync forced on in the game's profile, and also with v1.0.11, which ran it in [#26](https://github.com/artzox/BFI-Presenter/issues/26): its pacing waits on the graphics card, and without the presenter it runs normally. Play it without frame generation, with frame warp and **Also look for a 16-bit float HUD texture** on.
- **[Docs]** Settings guide and example ini: `HudCaptureFloat`, `GameFrameStatistics=2`, the magenta HUD mask; the tested-games list: Control Resonant.

## [1.0.62] — 2026-12-09

**The CRT hand-off in HDR games fixed and cheaper, a Riven crash fixed, frame warp's motion from the picture steadier, and the ABL guard more careful with saturated colours.**

- **[DX] CRT hand-off: no more contrasty picture with `PIPELINE=2`.** The pass that takes the picture back from CRT-Standalone's SDR sandwich into HDR was built only with grain, the noise floor, gamut expansion or the corners switched on in the shader; with all of them off, the picture stayed in the sandwich and was shown as HDR10 (007 First Light: crushed shadows, glaring highlights). It is now always built for `PIPELINE` 1 and 2.
- **[DX] [Vulkan] CRT hand-off in HDR games at any `PIPELINE`.** `PIPELINE=0` in an HDR game no longer stops the hand-off: the pattern is drawn as CRT-Standalone itself draws it at 0. `PIPELINE=2` (HDR10) or `1` (scRGB) draws it more accurately at the cost of some GPU time; the tooltip and the log say so instead of requiring it. A `PIPELINE` of 1 or 2 that doesn't match the game's frames still isn't drawn.
- **[DX] [Vulkan] CRT hand-off: one pass fewer.** With sharpen, soften, grain, the noise floor, gamut expansion and the corners all off, the pattern pass goes back into HDR itself and the last pass isn't drawn (Vulkan: in SDR games too). 007 First Light: `PIPELINE` 0 and 2 now run at the same fps.
- **[DX] Riven: no crash from its videos.** The HUD capture and its probe followed command lists of every device ReShade reports, including Media Foundation's own D3D11 device playing Riven's videos: a texture copy of the video was taken for one of the game's D3D12 resources (an access violation, the game hanging after it, and an error on exit). They now follow only the game's own device.
- **[DX] [Vulkan] Frame warp: the motion measured from the picture is steadier.** `FrameWarpPictureMatch` (ini only, test, default on): each small patch is compared without its own brightness, so flickering lights, fades and flashes no longer spoil the match, and the motion found for the frames before is tried too, so a fast pan beyond the first search's reach is followed (Vulkan: at the coarsest level). Ideas from [LumeniteFX](https://github.com/lumenitefx/LumeniteFX)'s LumaFlow. Assassin's Creed Unity: clearly better. Only where the game's own motion isn't used.
- **[DX] [Vulkan] ABL guard: colours counted by their brightest channel.** `AblGuardColor` (**Count colours by their brightest channel**, default on): a saturated red or blue costs an OLED more power per nit than white, so a large coloured area could trip the panel's own dimming before the guard lowered the ceiling. Each area now counts by the larger of its brightness and its brightest colour channel: the ceiling comes down sooner in such scenes, never later; white and grey scenes are unchanged. Prompted by [abl-not](https://github.com/VictorNicolasLO/abl-not)'s note that ABL depends on colour.
- **[DX] Log: frame generation below ReShade.** Where a frame-generation component is loaded and the game's frames go on to another module below ReShade, the log says that its generated frames may be made after the presenter and not strobed (only the rendered frames are: e.g. 75 of 150 fps with 2x), and how to let OptiScaler load ReShade instead ([#155](https://github.com/artzox/BFI-Presenter/issues/155), Elden Ring, reported by [@mondhersmida87](https://github.com/mondhersmida87)).
- **[Docs]** Settings guide and example ini: the CRT hand-off at any `PIPELINE`, `FrameWarpPictureMatch`, `AblGuardColor`.

## [1.0.61] — 2026-12-07

**Fixes from Returnal, Townfall and other games: Reflex's frame limit is no longer dropped after a hitch, the HUD mask and HUD capture behave better, and a GPU hang with OptiScaler is avoided.**

- **[DX] [Vulkan] Reflex's frame limit kept after a hitch.** The check that drops Reflex's frame limit for the session when a game collapses under it (Returnal: 60 fps to 7.5 the moment it went on) started over at every hitch, so a game GPU-bound at 30 fps for a few seconds after one (Returnal, 54 fps before) was read as a collapse: Reflex's limit and the game's own were gone for the session, and the game stayed at 30 with them off. Now it counts only within 20 s of the limit going on (DX), and only a real collapse, under 30% of one frame per strobe cycle.
- **[DX] Frame warp: no GPU hang with OptiScaler.** In games without a HUD-less picture, DLSS's output is copied right after the DLSS call for the HUD mask. Where OptiScaler makes that call in the game's place, the output and its state are OptiScaler's, and the copy hung the GPU now and then in the first seconds (Townfall with OptiScaler's XeSS frame generation). It isn't made there now (the log names the module that calls DLSS); `FrameWarpHudFromDlss=2` (ini only) makes it anyway, and the HUD capture keeps the HUD still instead. Where the game calls DLSS itself, nothing changes.
- **[DX] HUD mask: off where it covers the middle of the picture.** Compared by structure with DLSS's output, Townfall's mask held 13-16% of the picture still in patches, and frame warp and interpolation looked broken. Besides covering more than 35% of the picture, more than 10% of its middle (where a HUD has little) for 5 checks in a row now switches it off for the session. The frame warp check logs both.
- **[DX] HUD capture: the copies around the HUD again when the game's HUD texture stays empty.** Once a game had drawn into a HUD texture of its own (Unreal Engine's way), the copies of the frame before and after the HUD stopped for the session, also where the game's HUD isn't drawn there: Townfall's HUD then moved with the scene. After 3 s with that texture empty, the frame is copied before and after the HUD again, until something is drawn into it.
- **[DX] HUD layer from the game's HUD texture: all or nothing.** See-through parts of the HUD were taken out of the scene only in part, and the rest moved with it: Townfall's button prompts doubled with a shifted copy of their soft edges and shadow. What the game's HUD texture has anything in (from an alpha of 0.004) is now held as rendered, with 4 pixels around it; the same for the layer from the HUD capture's scene copy. The scene behind see-through HUD parts no longer moves.
- **[DX] Diagnostics:** `Diagnostics=2` no longer switches on the D3D12 debug layer (switched on after the game's device exists, it removed the device: Townfall crashed at once). Switched on in Windows' DirectX Control Panel instead, its messages are written to `BFIPresenter_debug.txt` with `Diagnostics` 1 or 2.
- **[Docs]** Settings guide and example ini: the HUD mask's new rule and `FrameWarpHudFromDlss=2`, the HUD capture's fallback and all-or-nothing layer, the debug layer through the DirectX Control Panel.

## [1.0.60] — 2026-12-06

**Frame warp keeps the HUD still without frame generation: the HUD is found in the game's own drawing in DX12, DX11 and Vulkan games, and the game's motion vectors can be scaled for a game whose vectors are off.**

- **[DX] Capture the HUD from the game's drawing (HUD capture).** Most games hand Streamline their HUD only with DLSS frame generation on, so without it the HUD layer (1.0.59) had nothing to lay back, and the HUD mask showed the HUD's pixels as rendered while the scene around and under them moved (the HUD shook and broke up on filled flashes). With `HudCapture=1` (**Capture the HUD from the game's drawing** under **HUD** in the settings window, off by default), the presenter finds the HUD in the game's own drawing on DX12 and DX11 (64-bit), with the game's own motion:
  - **A HUD texture of the game's own** (Unreal Engine and others: a texture the size of the frame the HUD is drawn into and blended over the scene with): copied as it leaves render target, up to two a frame, and its transparency is the HUD layer's; with the game's copy of its scene before that layer, the HUD is taken out as it was blended, see-through parts included. The Witcher 3: the HUD perfectly steady; Oblivion Remastered, Onimusha, Mortal Shell, Directive 8020 (a faint glow along some lines stays), Control (its crosshair better).
  - **The frame copied right before and after the HUD**, where the game draws it over the finished frame (God of War Ragnarök, 007 First Light; God of War on DX11): where the two differ is HUD. A see-through part is held as rendered (the scene behind it doesn't move) unless the frame shown is the copy itself, where it is taken out wholly. God of War Ragnarök's see-through HUD parts look better than with 1.0.59's layer.
  - On DX11 the layer is drawn on the game's context at its Present, and a frame without one uses the one drawn last.
  - It steps aside where the game hands over its own HUD buffers, adds to them what they leave out (Control's crosshair), and pauses itself for the session where what it copies keeps being remade (more than 6 times in 10 s), or stops using the game's scene copy where it doesn't match the frame shown (Returnal, possibly with another add-on: its HUD doubled). A few full-screen copies a frame on the GPU, no added latency.
  - Not usable in Returnal (turn it off there); Ratchet & Clank: Rift Apart only partly (its HUD is blended in its last tonemapping pass); 007 First Light improved, with grainy outlines around characters.
- **[Vulkan] Keep the HUD still (HUD capture).** `HudCapture=1` (**Keep the HUD still (HUD capture)** under the game's own motion in the settings window, off by default; 64-bit, with the game's own motion): where a game draws its finished picture into a target with one full-screen draw and then its HUD into the same target in passes of its own (DriveClub-PC), the target is copied before and after the HUD passes, between render passes on the game's own command buffers; where the two differ is HUD. Where a game draws its HUD into a transparent target of its own and blends it over the picture at the end (Indiana Jones and the Great Circle), that target is found (only small draws, never drawn whole) and copied after its last pass; where it has colour or alpha is HUD. The HUD is marked in the game's motion, and frame warp and frame interpolation neither move it nor take a moved pixel from it. With frame generation the generated frames' presents use the last copies (up to 0.1 s). The game's colour targets are made so they can be copied at every start (`HudCaptureTargets=1`, ini only), so it can be turned on while the game runs. DriveClub-PC: only its speedometer and route arrow are found (the rest of its HUD is blended into the picture before the first copy).
- **[DX] [Vulkan] Motion vector scale.** `FrameWarpGameMotionScale` (**Motion vector scale** under the game's own motion, 0.25–2, default 1): the game's motion vectors times this. DriveClub-PC's vectors are in screen pixels while it says they are at its render size, 1.5 times too much: moved and in-between frames shrank and grew as the car drove forward, the car and HUD bouncing toward the screen's edges. 0.667 there. A **Reset** button sets it back to 1, and a note shows while it isn't 1.
- **[DX] [Vulkan] Log how the game draws its HUD.** A button in the settings window writes to the log what the game's command lists (DX12, DX11) or command buffers (Vulkan) of 3 frames, a second apart, do with the frame and targets its size: render targets, draws, clears, copies. For finding where a game draws its HUD.
- **[DX] [Vulkan] Back to 3 presenter buffers when video memory runs out.** 4 presenter buffers were only offered with video memory to spare, but a game that went over its budget later (Returnal) kept them. Now the over-budget warning in the settings window says so with 4 in use and offers **Use 3 presenter buffers** (one full-size image less, about 33 MB at 4K, 66 MB in HDR; from the game's next resize or restart), and the log says so too.
- **[DX] [Vulkan] `FrameWarpHudLayerDebug=1`** (ini only) tints green what the HUD layer or the HUD capture holds still.
- **[DX] The HUD layer is 16-bit float for 10-bit frames** (8-bit stays 8-bit): the HUD's colour taken out of a 10-bit HDR frame lost precision.
- **[DX] [Vulkan] Automatic edge dilation** is no longer a test.
- **[DX] [Vulkan] Settings window:** the HUD options grouped under **HUD**; **Also with frame generation** moved up under the game's own motion (it decides the motion for frame interpolation too); the HUD mask shown as standing by while the HUD layer works.
- **[Docs]** Settings guide and example ini: the HUD capture, the motion vector scale, the HUD probe; tested games: the HUD capture per game, DriveClub-PC's motion vector scale.

## [1.0.59] — 2026-12-05

**Frame warp lays the game's own HUD back on top of the moved scene where the game hands it over (God of War Ragnarök with frame generation: the HUD perfectly steady), and the HUD mask remembers how it matches each game.**

- **[DX] Lay the HUD back on top (HUD layer).** Where a DX12 game hands Streamline its HUD -- its colour and transparency (God of War Ragnarök), its transparency with a HUD-less picture, or a HUD-less picture alone in the frame's own format -- a layer of the HUD's colour and transparency is drawn at the game's Present, and the presenter moves the scene under the HUD and lays the HUD back on top where it was, see-through parts included. Before, the HUD mask's pixels were shown as rendered: the scene under and around the HUD stayed behind, and the HUD shook and broke up on filled flashes. Most games hand these over only with DLSS frame generation on; with frame generation, the layer is used on the rendered frames (with **Also with frame generation** on). A HUD buffer that stays valid until the Present is read there, not when it is tagged (early in the frame it can hold the HUD before). `FrameWarpHudLayer`, **Lay the HUD back on top** in the settings window (default on), with what the layer is made from. About 95 MB of video memory at 4K for an 8- or 10-bit frame. Elsewhere the HUD mask is used as before.
- **[DX] The HUD mask's way of comparing is kept per game** (with **Remember per game**). Where the game's HUD-less picture matches the frame only by structure (007 First Light), each session first went through the other ways for about a minute with the mask over 99% of the picture -- nearly nothing was moved; the next session starts with the one that settled (`HudMaskCompare` in `BFIPresenter_learned.ini`).
- **[DX]** The Streamline probe names the HUD buffers (types 23 and 69).
- **[Vulkan]** No changes.
- **[Docs]** Settings guide and example ini: the HUD layer, the HUD mask kept per game; tested games: God of War Ragnarök's HUD with frame generation.

## [1.0.58] — 2026-12-04

**Frame warp uses the game's own motion in DX11 games with DLSS, the CRT hand-off works in HDR games, and edge dilation can set its own reach (test).**

- **[DX] Frame warp with the game's own motion in DX11 games.** A DX11 game that calls DLSS directly (e.g. God of War) hands DLSS its motion vectors and depth on its D3D11 context; they are copied there at the call, and the motion texture is drawn on the game's context at its Present, before the frame is handed to the presenter. Before, DX11 games always used the motion measured from the picture. Same settings and pass as DX12 (edge dilation, the ease, frame generation); the HUD isn't kept still on this path. Where another add-on already hooks those DLSS calls with an absolute jump (God of War's DLSS 5 DX11 bridge), the presenter's hook now goes in front of it instead of giving up.
- **[DX] Reflex in DX11 games.** NVIDIA's driver keeps a DX11 game's Reflex off while the game's own swap chain never presents, which with the presenter it didn't: God of War, with Reflex on in its menu, was told low latency was off every frame and never slept in Reflex. `DX11GamePresent` now defaults to automatic (2): once the game sends Reflex markers, its own swap chain presents too (as with `DX11GamePresent=1`), and the presenter reads the game's Reflex reports with the device the game's calls use.
- **[DX] Crash log: nothing written with less than 64 KB of stack left.** Where another module's crash had already nested exception upon exception (Oblivion Remastered, a driver fault under another add-on's Present hook and then Streamline's own handler faulting), writing the record ran the thread out of stack, and the last line in `BFIPresenter_crash.txt` was a stack overflow in the add-on instead of the real cause.
- **[DX] [Vulkan] CRT hand-off in HDR games.** With CRT-Standalone's `PIPELINE=2` (HDR10) or `PIPELINE=1` (scRGB), the presenter undoes the shader's Soop After step on the frame, draws the pattern, sharpen, soften, grain and noise floor in the shader's SDR sandwich, and does Soop After again before gamut expansion and the corners, as the shader does. Vulkan: 10-bit textures for HDR10 games (as the frame, and as DX), 16-bit float for scRGB ones. A `PIPELINE` that doesn't match the game's frames is named in the log and the settings window instead of the pattern going missing.
- **[Vulkan] A compute queue of the presenter's own where the game uses the compute family itself.** Before, the presenter's GPU work went to the graphics queue there (Indiana Jones and the Great Circle), and the CRT hand-off, which needs the compute path, was off. It now takes a queue of its own in that family at the ordinary priority (raising it would raise the game's compute work too). The settings window says so when the hand-off can't be used for want of it.
- **[Vulkan] CRT hand-off: the copies made for ReShade's window are freed 5 s after it closes.** While the window is open, the hand-off keeps copies of the finished frame so the window is shown without the pattern (about 170 MB at 4K); they stayed until the game next made its swap chain, and in a game near its video memory budget (Indiana Jones and the Great Circle) that pushed it over for the rest of the session.
- **[DX] [Vulkan] Automatic edge dilation (test).** `FrameWarpGameDilateAuto`, off by default: the reach set for edge dilation becomes the most, and around each edge it is 1 depth texel plus how far the thing in front moves against what is behind it, times how far frames are being moved (frame warp's ahead, or interpolation's step back). The settings window shows how far frames were moved lately.
- **[Docs]** Settings guide and example ini: DX11 games with the game's own motion, the CRT hand-off in HDR games, automatic edge dilation.
- **[Docs]** Tested games: God of War (2018) with the game's own motion and Reflex, Indiana Jones and the Great Circle with the CRT hand-off in HDR.

## [1.0.57] — 2026-12-04

**The overlay names the graphics card when it holds the strobe up, and Queue one refresh ahead can turn itself on only while that keeps happening.**

- **[DX] [Vulkan] GPU load and the presenter's waits behind it.** Under the status line, the settings window shows how busy the graphics card is (Windows' own GPU counters, as Task Manager shows them, on any graphics card) and the game's share of it, and how often in the last 10 s the presenter's refreshes had to wait behind the game's GPU work for longer than a refresh, with the longest wait. The line turns amber when that happens or the card is at 97 % or more. The OSD's GPU load comes from the same counters (NVIDIA's NVML is still used where they aren't available). The DX reflex log and the Vulkan timing log have them as `gpu_load`, `gpu_game`, `gpu_stalls_10s`, `gpu_wait_max_ms`.
- **[DX] [Vulkan] Queue one refresh ahead: Automatic.** `QueueAhead=2` turns it on once refreshes are being missed (3 of the last 10 s, loading screens not counted), stays on while the GPU is at 90 % or more, and goes off after 30 s without a missed refresh once the GPU stays below 90 % (its busiest second of the last 10; Mortal Shell: DLSS Balanced 94–100 %, Performance ~85 %). Where the GPU's load can't be read, it goes off after a minute without a missed refresh or a long GPU wait. The OSD adds ", queue one ahead (automatic)" after the release-to-flash time while it is on (", queue one ahead" when set to On): that time goes up by a refresh or more then. It doesn't turn on while VRR, a frame limiter or a VSync override holds the presenter. The settings window shows "(on now)" or "(off now)", and the log notes each switch. Off stays the default: the extra refresh of latency is added only when you choose it. Found in Mortal Shell: at DLSS Balanced the card sits at 99 % and holds the presenter up for ~26 ms about every 10 s.
- **[DX] [Vulkan] Flash hints and warnings by cause.** When the graphics card is what holds the refreshes up, the flash hint says so with its numbers and offers 4 presenter buffers first (each refresh then waits on a buffer the GPU finished longer ago; no added latency), then Queue one refresh ahead as Automatic or On. When the card has room and the presenter isn't waiting on it, the last hint points at background programs, overlays and the CPU instead of the GPU. "Below the cap's frame rate" shows the GPU load; "frames reach the strobe unevenly" no longer blames the GPU when it has room. The DX frame-limiter warning names NVIDIA's Max Frame Rate as well as RTSS.
- **[DX] Hitch guard: the swap chain's statistics tried until they answer.** They are checked in the first second; where they weren't ready yet (Mortal Shell), the guard went by the presenter's own timing for the whole session. It now keeps trying and switches to them when they answer, so one stall that skips several refreshes counts once (as since 1.0.55) and pauses BFI less often. The log says when it switches.
- **[Vulkan] CRT hand-off: each pass's GPU time.** With the timing log on, the log lists every 10 s what each pass costs per drawn picture (the frame as shown, pattern, sharpen, soften, grain, tail) and their total, as DX does; the timing log has the total per refresh (`crt_gpu_ms`).
- **[Vulkan] CRT hand-off turned on while the game runs.** The swap chain is now rebuilt once for it, since its passes are made with the swap chain; before, CRT-Standalone handed its pattern off and nothing drew it until Ctrl+Shift+O or a restart. The settings window says so until the passes are there.
- **[Docs]** Settings guide, example ini; tested games: Mortal Shell's note corrected (the statistics weren't ready in the first second, not hidden by ReShade).

## [1.0.56] — 2026-12-03

**ReShade's window shows its own colours again in HDR10 games that turn SDR to HDR off; edge dilation goes in half steps up to 5.**

- **[DX] Fixed: ReShade's window in HDR10 games that turn SDR to HDR off.** The presenter's SDR to HDR sets the HDR10 colour space on a game's 10-bit buffers. When the game then outputs HDR itself, ReShade compared the new colour space with the buffers' (already HDR10), saw no change and kept drawing its window as SDR into the HDR10 picture: dark grey to black, its blues saturated, its text at full brightness (Directive 8020). The presenter now tells ReShade the colour space it missed, and the log says so.
- **[DX] [Vulkan] Edge dilation in half steps up to 5.** `FrameWarpGameDilate` and **Edge dilation** in the settings window go from 0 to 5 in steps of 0.5 (0–3 in whole steps before); a whole number reaches as far as before. In the tests 2–3 hid outlines best (God of War Ragnarök, Oblivion Remastered, The Witcher 3); the finer steps are for games in between.
- **[DX] [Vulkan] Frame interpolation's debug tint without the pushed-forward motion.** `FrameWarpInterpolateDebug=1` tinted only with `FrameWarpInterpolateSplat=1`; it now also tints without it: magenta where a pixel is taken from the frame before, cyan where it isn't found in the newer frame and the background's motion is used.
- **[Docs]** Settings guide and example ini: edge dilation's half steps, the debug tint.

## [1.0.55] — 2026-12-02

**The hitch guard pauses BFI only for refreshes that were really missed, and no longer for a single stall.**

- **[DX] [Vulkan] Hitch guard: only refreshes that were really missed count.** It counted a refresh as missed whenever one turn of the presenter's loop took over 1.5 refreshes. With the GPU busy, handing a refresh to it took 4–9 ms and the loop 12.6–17 ms while every refresh still made its vblank: in South of Midnight 193 such turns in 24 s with none missed, and BFI paused the whole time. DX now reads the swap chain's statistics (a refresh the display showed without a new present); Vulkan counts a vblank the presenter woke after more than 1.5 refreshes (2.5 after a QueueDarkRefresh pair) or a present made after the vblank it was meant for. The loop's timing stays the fallback where neither can be used.
- **[DX] [Vulkan] Hitch guard: one stall counts once.** A stall that skipped several refreshes at once (in South of Midnight the GPU held the presenter's work for 27 ms, 4 refreshes, every few seconds) counted as several misses and paused BFI for 1.5 s after it was already over. It now counts once; three within half a second still pause BFI, and loading screens pause it as before. Tested in South of Midnight and Oblivion Remastered (DX) and Uncharted (Vulkan).
- **[Docs]** Settings guide and example ini: what counts as a missed refresh.

## [1.0.54] — 2026-11-28

**The Vulkan layer can apply CRT-Standalone after frame warp, so its mask and scanlines no longer break up into moiré on moved flashes; frame interpolation can push the game's motion forward as well as search for it (off by default).**

- **[Vulkan] Apply CRT-Standalone after frame warp.** `CrtStandaloneHandoff`, off by default, as the DX add-on since 1.0.49: with `BFI_PRESENTER_HANDOFF=1` in CRT-Standalone's preprocessor definitions, it stops before its mask and scanlines, and the presenter draws them after frame warp on the screen's own pixels, with halation, glow and the passes after them (sharpen, scanline soften, grain, noise floor, gamut expansion, corner rounding). Uncharted with frame interpolation's even pacing showed curved bands of moiré, as nearly every strobe cycle is moved; with the hand-off they are gone. Its settings stay in CRT-Standalone's window and are read every frame, in ReShade's performance mode from the preset. ReShade's window is shown without the pattern while it is open. CRT-Standalone's code is compiled into the layer with every switch on; a switch that is off is given its off value. Unlike DX, the presenter draws the CRT picture for every new picture right before its flash: at 4K on an RTX 5080 about 2.5 ms of its GPU time (0.3 ms without), and about 230 MB of video memory. For now 64-bit, 8-bit SDR games, the presenter's realtime compute queue, and CRT-Standalone's `PIPELINE=0` and `ENABLE_SCANLINE_SS=0`; elsewhere the frame is shown as usual and BFIPresenterVK.log says why. Read when the presenter starts.
- **[DX] [Vulkan] Frame interpolation: the game's motion pushed forward.** `FrameWarpInterpolateSplat`, ini only, off by default. Each in-between picture searched back along the game's motion for where each pixel was in the newer frame; with frames far apart (35–45 fps) the search often missed the edge of a moving character, and an outline showed beside it. With it on, the newer frame's motion is also pushed forward to the moment shown (where two points land on one place, the nearer wins), and those motions are tried alongside the search's, each checked the same way. In Uncharted the outline around the character is steadier; in Oblivion Remastered fine detail broke up in fast camera turns (pieces of the sky in the character's hair), so it stays off. `FrameWarpInterpolateDebug=1` tints where each pixel came from (magenta the frame before, yellow the search).
- **[Docs]** Settings guide: the CRT hand-off on Vulkan (what differs from DX, its cost, video memory and limits), the pushed-forward motion. Example ini: `CrtStandaloneHandoff` on Vulkan, `FrameWarpInterpolateSplat`, `FrameWarpInterpolateDebug`.

## [1.0.53] — 2026-11-28

**Frame interpolation's even pacing goes by the frames' times, so a game whose frames come unevenly still steps evenly; the timing log, on-screen display and log analyzer show frame interpolation.**

- **[DX] [Vulkan] Frame interpolation's even pacing goes by the frames' times.** Even pacing placed each strobe cycle by game frame number, as if every frame took the same time; Uncharted's frames come 16 or 24 ms apart (its frame cap's 120 Hz grid), so the game time shown advanced 12–22 ms from one strobe cycle to the next, and the outline at the edge of the character changed from flash to flash. Each strobe cycle now shows the moment a little behind the game's newest frame, placed between the two frames presented around it: in the timing log every step is 16.7 ms (spread 0.08 ms, against 2.8 ms by number), and the picture is about 9 ms less behind (23 ms against 32 ms median); Oblivion Remastered at 42–48 fps, its frames 18–26 ms apart, steps evenly too (97% of steps within 2 ms). How far behind follows the newest frame's age over the last 2 s, changes by at most 0.15 ms per strobe cycle so the picture keeps the speed of time, and after a hitch goes back in one step. Also for Automatic's even pacing. `FrameWarpInterpolateByTime=0` (ini only) goes back to frame numbers; the log has a line every 10 s on how far behind it was, and the log CSV has `ip_pos`, the point between frames shown on each refresh (the DX log CSV also gets `ip`).
- **[DX] [Vulkan] Timing log: frame interpolation.** The DX reflex CSV has, per second, `ip_state` (-3 off, -2 no game motion, -1 frame generation, 0 ready, 1 only the missing frames, 2 even pacing), `ip_between` (strobe cycles drawn between two frames) and `ip_asis` (on a frame as rendered); the Vulkan log CSV has `ip` per refresh (2 drawn between two frames, 1 a frame as rendered, 0 not behind, -3 off).
- **[DX] [Vulkan] Repeated flashes with frame interpolation.** A strobe cycle counts as repeated by its game frame's number, but frame interpolation often draws one frame twice at different points (two strobe cycles between one pair of frames, or a half step and then the frame itself), so the on-screen display showed about as many repeats as without it. While frame interpolation is in use, the on-screen display now counts only strobe cycles that lit the same picture again; the timing log has them as `pic_repeats` (DX reflex CSV, per second) and `pic_rep` (Vulkan log CSV, per refresh). The frame-number count stays as it was for the frame cap and Reflex alignment, which read the game's timing from it.
- **[DX] [Vulkan] On-screen display and settings window: how many strobe cycles frame interpolation draws.** "frame interpolation: 54 of 60 cycles drawn between frames" per second, with the mode and "one frame behind" on the line below, and the same count in the settings window's status line.
- **[Tools] Log analyzer: frame interpolation.** Seconds with it in use get a row of their own (not "frame warp waiting"; Repeated after warp shows the strobe cycles that lit the same picture again), and a finding says how long it was in use, in which mode, how many strobe cycles it drew between frames, and release to flash with it against without in the same session. Each row also says whether frame warp was moving the last frame, waiting or off (DX from the reflex CSV; Vulkan from BFIPresenterVK.log), and Vulkan rows no longer read "frame generation on" for the Reflex frame limit without it.
- **[DX] [Vulkan] Fixed: the Frame interpolation tooltip** showed a stray number where it gives the percentages.
- **[Docs]** Settings guide: even pacing by time and `FrameWarpInterpolateByTime`, the on-screen display's interpolation count. Example ini: `FrameWarpInterpolateByTime`. Log analyzer README: what it reports for frame interpolation.

## [1.0.52] — 2026-11-27

**Fixed: a game that changed its swap chain during the first start could crash.**

- **[DX] Fixed: a crash on the first start in a game that changes its swap chain early.** The presenter's shaders are compiled the first time (5–8 s on a fast CPU, longer while a game loads, then kept in `BFIPresenter_shaders.bin`), and the presenter waited for them without being able to stop. Cyberpunk 2077 resized its swap chain twice within its first second: the presenter didn't stop within 5 s, BFI switched itself off, the game's resize failed and the GPU device was removed (issue #142). The presenter now stops while it waits, and starts again with the swap chain; the log says when it waits for its shaders. Reproduced in 007 First Light with the shaders held back 20 s (`ShaderTestDelayMs`, a diagnostic ini switch): 1.0.51 crashed on a black screen, 1.0.52 starts BFI once they are ready. Thanks to Bashlator for the report and logs.

## [1.0.51] — 2026-11-27

**Frame interpolation: a missing frame can be drawn between the two finished frames around it, for one frame of latency, instead of moving the last frame on.**

- **[DX] [Vulkan] Frame interpolation.** `FrameWarpInterpolate`, **Frame interpolation** in the settings window, default Off; DX12 and Vulkan 64-bit games where frame warp uses the game's own motion vectors, without frame generation. Frame warp's fill moves the last frame along its motion, and where something moving uncovers the background it has nothing to show there: a ghost edge trails behind it. With frame interpolation, at the first missing frame the presenter falls one game frame behind and draws each gap between the two finished frames around it, the newer moved back and what it hides taken from the older one, so nothing is made up. It adds one frame of latency (about 17 ms at 60 fps) while it is in use, and goes back to the newest frame after 10 s at the strobe rate (longer each time it is needed again within 30 s). **Only the missing frames** keeps frames as rendered and draws one picture for each missing one (Onimusha: Way of the Sword at 58–60 fps); **Even pacing** draws every strobe cycle at its point in time (Uncharted at 45–58 fps, Oblivion Remastered at about 43 fps); **Automatic** starts with the first and goes to even pacing under about 88% of the strobe rate, back after 10 s at 95%, and stays on even pacing from the third switch (Uncharted switched 56 times in 20 minutes before). Best from about 45–50 fps at a 60 Hz strobe up: 007 First Light at about 35 fps showed an outline well away from its character, and is better with its own frame generation. The on-screen display and the settings window show it while it is in use.
- **[DX] [Vulkan] Remember per game: Automatic's even pacing.** With `LearnPerGame`, a game where Automatic settled on even pacing starts on it the next time (`InterpolationEvenPacing` in `BFIPresenter_learned.ini`); 2 minutes at 95% of the strobe rate or more let it choose again and forget it. **Forget this game** clears it.
- **[DX] [Vulkan] Settings window: frame warp rearranged.** The game's motion first, then **Frame interpolation**, then **Moving the last frame** (Furthest ahead, Only from, Even pacing, Ease off and its strength, Snap, Also with frame generation), greyed out while frame interpolation can run, since it applies only where interpolation can't, and **Both ways** (Keep the HUD still, Find the HUD before ReShade's effects, Edge dilation, Screen edges, Pause in letterboxed cutscenes).
- **[DX] Fixed: a GPU hang after switching a game's frame generation off.** Where a game hands its HUD-less picture to Streamline without a copy, frame warp read it at the Present; 007 First Light stops handing it over and frees it when its frame generation is switched off, and the one kept from before was read at every Present after. It is now read only within 0.25 s of the game handing it over.
- **[DX]** Fill what the last frame uncovers from the background beside it (`FrameWarpFillUncovered`, ini only, off): tested in this release and worse than without (a smear around a character as the camera circles it), so it stays off and out of the settings window.
- **[Docs]** Settings guide: frame interpolation (what it does, its latency, the three choices, what applies with it, where it doesn't help), what Remember per game keeps for it. Example ini: `FrameWarpInterpolate`, `FrameWarpFillUncovered`, `FrameWarpFillUncoveredDebug`.

## [1.0.50] — 2026-11-27

**The CRT hand-off costs less: a moved flash takes its frame's grain, its passes no longer make frames late, and it steps back near the video memory budget; the on-screen display shows video memory.**

- **[DX] CRT hand-off: moved flashes take their frame's grain.** Grain's first pass is the largest part of CRT-Standalone's work after the mask (0.68 of about 1.2 ms at 4K), and every flash moved by frame warp made it again. It is now kept from the CRT picture made with the frame, and a moved flash draws only the mask, scanlines and the passes after grain with it: about 0.7 ms instead of 1.1 ms per moved flash. With grain on, that picture is made with every frame even when most flashes are moved. Onimusha: Way of the Sword (60 fps, a few ms to spare) went into stretches of 30–50 filled flashes a second with flicker; now "ran great": late flashes down from 87–149 a minute to 17–52. The grain looks the same; on a moved flash it is the frame's own rather than a new one.
- **[DX] CRT hand-off: its passes no longer make frames late.** The CRT picture made with the frame is recorded in a list of its own, after the frame counts as arrived; a flash that comes before it is finished draws its CRT picture itself.
- **[DX] CRT hand-off: four passes after grain drawn as one.** Grain's second half, the noise floor, gamut expansion and corner rounding each read only their own pixel: one full-screen pass instead of four (0.27 ms at 4K for all four, or 0.13 ms without grain).
- **[DX] CRT hand-off near the video memory budget.** It keeps about 0.6 GB at 4K (more while ReShade's window is open). Within 1 GB of the game's budget it stops making the CRT picture with each frame and frees most of it (grain's first pass stays, about 0.13 GB), and each refresh draws the rest: Returnal went over its budget with it, and with part of its memory moved to system memory every pass took ten times as long. Not in the first 30 s (loading), back after 60 s with 1.5 GB to spare, and the second time it stays that way for the session (Oblivion Remastered switched every 10 s and stalled each time). With `LearnPerGame`, a game where that happened starts that way the next time (`CrtHandoffMemoryShort` in `BFIPresenter_learned.ini`). 5 s after the hand-off stops being used (turned off, or CRT-Standalone no longer handing off) all of its memory is freed: Returnal kept 291 MB after CRT-Standalone stopped handing off.
- **[DX] CRT hand-off: its shaders kept on disk.** Compiled once (5–7 s) and kept in `BFIPresenter_crt.bin` next to the ini, the last four builds by CRT-Standalone's switches (its sliders don't need a new build): from the second start the mask shows from the first frames (Oblivion Remastered: 5569 ms, then 1 ms).
- **[DX] [Vulkan] On-screen display: video memory.** The game's video memory against what Windows gives it, with BFI Presenter's share and the CRT hand-off's (DX): green, amber within 0.5 GB of the budget, red over it. The over-budget warning in the settings window and the log says how much of it is BFI Presenter's.
- **[DX] [Vulkan] Frame warp: nothing prepared while it waits.** While frame warp waits (a frame rate outside its range, loading), the frame from before ReShade's effects and the game's motion are no longer copied for it (Returnal's loading stalls).
- **[DX] Timing log: each CRT hand-off pass timed.** Every 10 s, the GPU time of the mask and each pass after it at the Present, and how many CRT pictures drawn by the presenter took their frame's grain.
- **[Docs]** Settings guide: the CRT hand-off is only for games where the moiré is visible (it costs GPU time and video memory, so leave it off elsewhere), what it costs pass by pass, its video memory and what it does near the budget, the shader cache, the video memory line in the on-screen display, what Remember per game keeps for it. Example ini: `CrtStandaloneHandoff`.

## [Manager 1.3.22] — 2026-11-27

- **[Manager] Fixed: the settings guide wasn't updated after 1.0.49.** The release was first tagged `v.10.49`, and a guide downloaded then was taken for version 10.49, newer than any release since. That tag is now read as 1.0.49, so the next guide is downloaded.

## [1.0.49] — 2026-11-26

**CRT-Standalone's mask and scanlines can be drawn after frame warp, so they no longer break up on filled flashes; how hard frame warp eases off is adjustable; ReShade's window no longer moves with the scene.**

- **[DX] Apply CRT-Standalone after frame warp.** `CrtStandaloneHandoff`, off by default; DX12, 64-bit; with CRT-Standalone 1.6.1 and `BFI_PRESENTER_HANDOFF=1` in its preprocessor definitions. A CRT shader in ReShade draws its mask and scanlines into the game's frame, so frame warp moved them with the picture, and where parts of it moved by different amounts (a sky in a camera turn) they broke up into moiré on filled flashes (Onimusha: Way of the Sword, Oblivion Remastered). CRT-Standalone now stops before its mask and scanlines, and the presenter draws them after frame warp on the screen's own pixels: mask, scanlines, beam modulation, spot size, beam bloom, brightboost, vignette, corner shadow, halation and glow, then sharpen, scanline soften, grain, noise floor, gamut expansion and corner rounding. Settings stay in CRT-Standalone's window and are read every frame, also in ReShade's performance mode (from the preset). Each frame's CRT picture is drawn with the frame on the game's queue; a moved flash draws its own. ReShade's window and anything drawn after the effects are shown without the pattern, and frame warp's Snap isn't used while it is on. It costs GPU time (Directive 8020, 4K, 3× frame generation: 3–4% lower frame rate, about 7% where every flash is moved): see the settings guide. Not yet with CRT-Standalone's `PIPELINE` 1/2 or `ENABLE_SCANLINE_SS=1`.
- **[DX] [Vulkan] Frame warp: ease off strength.** `FrameWarpGameMotionEaseStrength`, Ease off strength in the settings window, 0–3, default 1 (as before). With the game's motion, a filled flash is moved less as the motion slows; 2–3 cut the move back much more as soon as the camera slows, so a stop overshoots less (Oblivion Remastered in first person, with a CRT shader: "provides a better experience"). With frame generation too.
- **[DX] [Vulkan] Fixed: ReShade's window moved with the scene** with Find the HUD before ReShade's effects on (1.0.48): it is drawn after the effects, so the frame from before them doesn't have it. While ReShade's window is open, the finished frame is checked as well.
- **[DX] Frame warp: no copies of the game's motion when it isn't used.** With frame generation and Also with frame generation off (the default), the game's vectors, depth and HUD-less picture were still copied on every upscaler call.
- **[DX] Timing log: the presenter's GPU time on the game's queue.** Every 10 s while the timing log is on, ReShade's log shows the GPU time per frame of the frame copy, the game's motion, the frame from before the effects and the CRT hand-off.
- **[Docs]** Settings guide: what frame warp costs (no latency, but GPU time: Directive 8020 GPU-bound at 4K, about 5% filling missing frames, about 12% with every flash moved by Even pacing or the game's motion with frame generation), the CRT hand-off and its cost, ease off strength. Example ini: `FrameWarpGameMotionEaseStrength`, `CrtStandaloneHandoff`.

## [1.0.48] — 2026-11-26

**Frame warp finds the HUD in the frame from before ReShade's effects, so a CRT shader no longer makes it break up, and moves the edges of things in front with them; DX11 games no longer sometimes hang at start.**

- **[DX] Fixed: DX11 games sometimes didn't start.** Days Gone, among others: the game froze a second after its first frames, on some starts only. Once a second the presenter asks NVIDIA's driver for the game's Reflex reports and sends it the frame limit, on the game's own device; in DX11 it did so from its own thread, and when that met the game's Present inside NVIDIA's code, each waited for the other. These calls are now made on the game's present thread, between its frames (the second's numbers arrive a second later). DX12 was not affected.
- **[DX] [Vulkan] Frame warp finds the HUD before ReShade's effects.** `FrameWarpStillBeforeEffects`, on by default; Find the HUD before ReShade's effects in the settings window. What stands still on the screen (a HUD, text, a crosshair) is found where the frame is unchanged from the one before. That test ran on the finished frame, ReShade's effects included, and a CRT shader's pre-blur and glow spread the moving scene into the HUD's pixels: the HUD changed a little every frame, was taken for scenery and broke up on filled flashes (Onimusha: Way of the Sword with CRT-Standalone). The game's frame is now copied as ReShade starts its effects and kept with it, and the test reads that copy. Only while an effect is on; one more copy of each frame (about 33 MB of video memory per frame kept at 4K). Where a game hands DLSS a HUD-less picture, it is compared with that copy too. DX12 and DX11 64-bit; in the Vulkan layer (64-bit) it takes effect when the game creates its swap chain. A HUD that is mostly see-through still shows the scene through it and moves with it.
- **[DX] [Vulkan] Frame warp: edge dilation.** `FrameWarpGameDilate`, Edge dilation in the settings window, 0–3, default 1. With the game's motion, each point takes the motion of the nearest thing within this many of the game's depth texels, as DLSS and NVIDIA's Reflex 2 do with their vectors. The game's vectors are at its render resolution, so along the edge of something in front the frame's pixels took the background's vector and the edge stayed behind on filled flashes: doubled outlines around characters. Oblivion Remastered and 007 First Light (with frame generation) in third person: outlines hidden better. A first-person weapon may need 2 or 3.
- **[DX] The HUD mask switches itself off only after 3 checks in a row.** Over 35% of the picture (about 6 s), instead of one: a camera cut or a fade in a cutscene ended it for the session (Directive 8020: 1–13% for 30 s, then one reading of 70%).
- **[Docs]** Settings guide and example ini: edge dilation and finding the HUD before ReShade's effects.

## [1.0.47] — 2026-11-22

**Frame warp keeps flat HUD parts, menus and the on-screen display still while soft clouds move with the sky; the Reflex frame limit hands over to the presenter's cap when a game runs past it.**

- **[DX] [Vulkan] Frame warp: soft clouds move with the sky.** Since 1.0.46 a still pixel needs the scene's motion not to explain it; an even part of a cloud still counted as still in patches, which flashed on filled flashes (Oblivion Remastered; 1.0.45 had it too, more mildly). A pixel is now held still only where it has some contrast around it, or, in a flat area, where all nine pixels around it are exactly the same as in the frame before. Flat HUD fills stay still that way (Oblivion Remastered's stamina bar and compass, ReShade's menu), while a cloud, which always changes a little, moves. Oblivion Remastered: clouds stable, HUD "much more stable".
- **[DX] [Vulkan] Fixed: the BFI on-screen display with frame warp on.** Its background is see-through, so it never counted as standing still: on filled flashes it slid with the scene behind it, and its outlines were left behind. Frame warp now never moves the area the on-screen display is drawn in, so it stays put with frame warp on.
- **[DX] Frame warp's HUD mask, compared by structure.** Where the game's HUD-less picture matches the frame in none of the three ways by value, it is compared by structure before the mask is switched off: over a small window, the frame's brightness against the picture's, so tone mapping, grading and bloom between them don't count, and only structure the picture doesn't have does. In games that hand over no HUD-less picture, DLSS's own output is copied right after its call and compared the same way (`FrameWarpHudFromDlss`, ini only, on by default; `DlssOutputState`, diagnostic). The mask's 35% safety now runs whether or not `FrameWarpGameMotionCheck` is on. Directive 8020 still went over 35%, so the mask switches itself off there.
- **[DX] [Vulkan] The Reflex frame limit hands over when a game runs past it.** With the automatic frame cap at one game frame per strobe cycle, a game that calls its Reflex sleep is paced there, and the presenter takes every frame. Uncharted (Vulkan) ran at 54–74 fps under a 60 fps limit: its sleep didn't pace it. Without frame generation, 4 of 6 seconds more than 8% above the limit now switch it off for the session, and the presenter's own cap holds the game. Not with frame generation, where the presenter's cap doesn't hold the game (a test build turned it off in Townfall and left it uncapped). `ReflexLimitAtSleep=0` gives the presenter's cap from the start.
- **[DX] Fixed: the on-screen display's motion line switched** between the game's motion vectors and the measured motion with frame generation on (Townfall): in seconds with no cycle to fill it showed the game's motion, which isn't used with frame generation unless **Also with frame generation** is on. The settings window was right.
- **[Docs]** Settings guide: what frame warp holds still, the HUD mask's comparison by structure, and the Reflex limit's hand-over. Example ini: `FrameWarpHudFromDlss`.

## [1.0.46] — 2026-11-21

**Frame warp no longer holds a clear sky still in pans, so outlines against it move with the rest of the picture.**

- **[DX] [Vulkan] Frame warp: outlines against a clear sky no longer flicker.** What is the same in this frame and the one before stands still on the screen (a HUD) and isn't moved. An even area counted as still whenever most of the pixels around it were unchanged too, and a clear sky in a pan is unchanged from frame to frame. The sky then stood still, and with it the outlines of trees and branches against it, while the rest of the trees moved: the outlines flickered on moved flashes (The Witcher 3 at 0.6 frames ahead). Now a still pixel also needs the scene's motion not to explain it, everywhere: one motion step back, the frame before shows something else there (a HUD, its text and edges), where a clear sky shows the same sky. The inside of an even HUD panel can now move too, which shows nothing; its edges and text stay. The Witcher 3: "better", with no loss in the HUD.
- **[Docs]** Settings guide: a clear sky moves with the scene under frame warp.

## [Manager 1.3.21] — 2026-11-21

- **[Manager] Fixed: the Tools buttons were drawn over the Vulkan layer's status** when the layer was installed for all users and ReShade's Vulkan layer was in order: the Tools row started on the Vulkan layer's line instead of its own.

## [1.0.45] — 2026-11-20

**Frame warp fades its move toward the screen edges instead of smearing them, eases off as the game's motion slows without frame generation too, and carries frames at most 0.8 game frames ahead by default; the Vulkan layer's automatic frame cap no longer steps down at short dips in games that present each frame twice.**

- **[DX] [Vulkan] Frame warp's screen edges** (`FrameWarpEdge`, in the settings window as **Screen edges**). A moved flash needs picture from beyond the screen's edge on the side new picture comes in from, which the game never drew; until now the edge's last pixels were stretched over that strip, a smear as wide as the move. **Fade the move** (0, the default) eases the move off toward that edge over a band three moves wide, so nothing has to be made up; **Mirror the picture** (1) fills the strip with the picture next to the edge, reflected; **Repeat the edge** (2) is the old behaviour. Both new ones took the smear away at the sides in pans; fade looked best.
- **[DX] [Vulkan] Ease off as the motion slows, without frame generation too** (`FrameWarpGameMotionEaseNoFG`, on by default; **Ease off as the motion slows** next to Even pacing). With the game's own motion, the part of a move past the rendered frame is scaled by how much each point's motion kept up from the frame before, as it already was with frame generation, so a camera coming to a stop isn't carried past it and snapped back. In third-person games the snap was clearly visible above about 0.6 game frames ahead without it, and gone at 1.0 with it.
- **[DX] [Vulkan] Frame warp's Furthest ahead is 0.8 by default** (`FrameWarpMaxAhead`, was 1.0). An ini still at 1.0 is set to 0.8 once (`DefaultsVersion=45`); any other value is kept.
- **[Vulkan] Automatic frame cap: games that present each frame twice step down only after 10 s** below Refresh rate (was 3 s), and so do games that held Refresh rate in an earlier session (`LearnPerGame`). MotorStorm: Pacific Rift in RPCS3 dipped to 36–41 frames a second for 3–4 s at each race start, and the step down halved the race's first 20 s to 30 game frames a second; it now stays at Refresh rate. Such games try Refresh rate again after 10 s when they do step down (was 20).
- **[Vulkan]** Log: two presents per rendered frame are reported as either the game presenting each frame twice or NVIDIA Smooth Motion adding one (with Smooth Motion on in the driver profile, RPCS3 showed the same doubling).
- **[Docs]** Settings guide: **Screen edges**, **Ease off as the motion slows**, and Furthest ahead's new default.

## [1.0.44] — 2026-11-19

**Frame warp moves each part of the picture by the game's own motion where a DX12 or Vulkan game hands DLSS its motion vectors and depth, with even pacing and pauses at camera cuts and cutscenes; the Vulkan layer gets the dark refresh queue and the Reflex frame limit without frame generation; the frame start steps earlier when frames repeat.**

- **[DX] Frame warp with the game's own motion vectors and depth** (`FrameWarpGameMotion`, on by default, DX12 64-bit). Where a game hands DLSS its motion vectors and depth, a filled flash moves each part of the picture by the game's own motion for it, and where things overlap the nearer one stays in front, instead of moving the whole picture by the motion measured from it. Things that move on their own (a character, a car) are moved by their own motion, and columns and window frames no longer bend.
  - **Two routes.** Through Streamline (`sl.interposer.dll` 2.x: the tags and camera constants at `slSetTag`, `slSetConstants` and `slEvaluateFeature`), and from games that call DLSS directly (`NVSDK_NGX_D3D12_CreateFeature` and `_EvaluateFeature` in the driver's `_nvngx.dll` or a `nvngx.dll` in the game's folder, the parameters read from DLSS's parameter object). DLSS super resolution and ray reconstruction; Streamline's own DLSS calls are left to the Streamline hook. Works alongside RenoDX's DLSS add-on.
  - **Tested:** through Streamline in Ratchet & Clank: Rift Apart, Marvel's Spider-Man 2, 007 First Light, Onimusha: Way of the Sword and Pragmata; directly in Townfall, Directive 8020, Until Dawn, Jusant, Oblivion Remastered, South of Midnight, REANIMAL, Riven, Returnal, Control, Dead Space and The Callisto Protocol. On camera turns the game's motion and the measured one pointed within a few degrees of each other, the game's about 1.1–1.4× larger. Townfall: "worked clearly"; 007 First Light with frame generation: cleaner than the measured motion, which still bends a little.
  - The buffers are copied on the game's own command list (copies and barriers only), into a ring of three; each frame gets a motion texture at the vectors' resolution, at most half the frame's size. The hooks' own time in the game's calls: about 1 µs a call.
  - **Known issue:** in early test builds Ratchet & Clank: Rift Apart sometimes dropped to about 15 fps with the Streamline hooks in; not seen since the pointer checks were made cheap, but if a game slows down, `StreamlineHooks=0` (or `DlssHooks=0`) in its ini compares.
  - **With frame generation** the game's motion is off by default (`FrameWarpGameMotionWithFG=0`, **Also with frame generation** in the settings window) and the measured motion is used: the game's vectors are for its rendered frames, so on generated ones the edges of moving things doubled up (outlines around characters in 007 First Light and Directive 8020). Turned on, a generated frame's vectors are read where each point is in the rendered frame they're for, a share of its motion further on (`FrameWarpGameMotionFGLag`, test, ini only), the part of a move past the rendered frame eases off as the game's motion slows, so a camera coming to a stop isn't snapped back (`FrameWarpGameMotionEase`, test, ini only), and each shown frame moves by its share of a rendered frame's motion (the factor settles over 2 s), never further ahead than `FrameWarpGameMotionMaxAheadFG` (0.10 shown frames by default, in the settings window): further out the game's motion overshot and snapped back in 007 First Light, and character outlines were still visible at 0.25 in Directive 8020.
  - **Keep the HUD still** (`FrameWarpGameHud`, on by default): where a game hands DLSS a picture without the HUD, whatever differs from it is never moved. It tries three ways of comparing it with the frame (the same encoding, HDR10 against linear scRGB, sRGB against linear) and switches itself off when the mask covers more than 35% of the picture, which it did in every game tested (007 First Light, Directive 8020, Control).
  - The settings window and the on-screen display say which motion is used and where it comes from (**from DLSS** or **from Streamline**), and the log why the game's isn't. Diagnostic options in the ini only: `StreamlineHooks=0`, `DlssHooks=0`, `DlssInputState`, `FrameWarpGameMotionCheck` (every 2 s the game's motion against the measured one in the log).
- **[DX] Even pacing with the game's own motion** (`FrameWarpEvenPacing`, off by default; **Even pacing** next to the game's motion in the settings window). Where the game's motion is used, every strobe cycle shows the picture where that motion is at that moment, not only the cycles without a new frame, so each step on screen is the same (about 0.95 of a game frame at 57 fps on a 60 Hz strobe instead of 1, 1, 1, then a stall). Frames are then moved a little all the time, so any error of the game's motion shows on every flash, and the further below the strobe rate the game runs, the further frames are moved: best just under it. In a game that holds the strobe rate, the frames that still land on the pick (one repeated, the next skipped: Jusant at 60 of 60, 1–5 a second) step 0.9 and 1.1 instead of 0.5 and 1.5, and frames that arrive in time are shown as rendered. Games without the game's motion fill missing frames as before. (Test builds 1.0.41-t1–t2 had even pacing with the measured motion, which moved frames that were fine too visibly.)
- **[DX] No fill at camera cuts, and a pause in letterboxed cutscenes.** A camera cut the game flags to DLSS (Streamline's reset, or `Reset` in direct DLSS calls) leaves that frame and the next two rendered ones unfilled, with no fallback to the measured motion, which across a cut is between two unrelated pictures. A cutscene letterboxed through DLSS (its output smaller than the screen, e.g. Townfall's 3840×1634) pauses frame warp until it ends (`FrameWarpPauseCutscenes`, on by default; **Pause in letterboxed cutscenes**), once the game has shown full-screen output in the session and for at most 10 minutes in a row, so a game letterboxed by design keeps frame warp. Townfall: every cutscene caught, 1–4 cuts flagged every 10 s. The log counts cuts and unfilled cycles every 10 s.
- **[DX] Fix:** a GPU hang (device removed, `0x887A0006`) when a game's motion-vector size changed twice in quick succession (Townfall going in and out of letterboxed cutscenes): the replaced motion textures were released while the presenter's queue could still read them. They are now kept for 3 s, and the replaced copies of the game's buffers are released after 5 s instead of staying until the game exits (about 100 MB more at each of Townfall's letterbox switches).
- **[DX] Snap frame warp moves to whole pixel steps** (`FrameWarpSnapX`, `FrameWarpSnapY`, off by default; in the settings window). With a CRT shader whose scanlines or mask break up on filled flashes, the scanline width up and down and the mask width across keep its pattern in place.
- **[DX] The frame start steps earlier when frames repeat** (automatic frame cap at the frame start). After the start time search, 3 of the last 5 seconds with 2 or more repeated frames and under 6 ms to spare move the start 2 ms earlier, at most 8 ms past the start time found, only while the game holds the cap; the new start time is remembered per game. The earlier rule (under 1.5 ms, 3 s in a row) never fired. Stray: 1.7 repeats a second at 19.3 ms from release to flash, then 0.5 at 21 ms; Kena: Bridge of Spirits: 1.6 at 19.2 ms, then 0.5 at 21.3 ms.
  - **Games with uneven frame times** (over 2% of frames more than a third of a cycle late during the search) get a start time with 6 ms to spare first, then 3 ms, as with FSR frame generation. South of Midnight: the quickest start (+14.6 ms, 4.6 ms to spare, 19 ms from release to flash) repeated about one cycle in 10.
- **[DX] Frame warp guard** (`FrameWarpGuard`, on by default). A repeated cycle shown as it is reuses the picture already drawn; filled, it is drawn anew, and in South of Midnight that submission waited about 6 ms in the driver behind the game's own late frame: 214 of 296 filled repeats missed their refresh, and the hitch guard switched BFI off for two thirds of the time. When 3 of the last 8 filled repeats were late for their refresh, repeats are shown as they are for 30 s (then 60, up to 300); frames that arrive in time are still filled. The log's frame warp line counts them.
- **[DX] [Vulkan] Frame warp is no longer a test feature**: "(test)" is gone from the settings window, the ini and the guides. It stays off by default (`FrameWarp=0`); with it on, the game's own motion is used by default where the game gives it.
- **[DX]** Settings window: frame warp moved to the end of **Frame pacing and latency**, after frame pacing and frames ahead.
- **[DX] Fix:** a game that upscales a second, smaller view every frame made the copies of its motion vectors change size on almost every call; the replaced copies piled up in video memory and frame warp mixed the two views' motion. Only the largest view is used now (a smaller one only once the main one is gone for 0.5 s), and calls are skipped if replaced copies still pile up.
- **[Vulkan] Frame warp with the game's own motion vectors and depth** (`FrameWarpGameMotion`, on by default, 64-bit), as in DX: from games that call DLSS directly (`NVSDK_NGX_VULKAN_CreateFeature`, `_CreateFeature1` and `_EvaluateFeature` in the driver's `_nvngx.dll`, also where Streamline calls them). The vectors and depth are copied on the game's command buffer at its DLSS call and turned into a motion texture per frame at its present (`vulkan/shaders/gameflow.comp`, on the game's queue); the BFI shader moves each part of the picture by its own motion. With frame generation it is off by default (`FrameWarpGameMotionWithFG`), with the same lag, ease and `FrameWarpGameMotionMaxAheadFG` as DX; Snap moves, camera cuts, **Even pacing** (`FrameWarpEvenPacing`), **Pause in letterboxed cutscenes** (`FrameWarpPauseCutscenes`) and the warp guard (`FrameWarpGuard`) as DX. Not in the Vulkan layer: Keep the HUD still. `DlssInputLayout` (ini only) is the layout DLSS's inputs are assumed to be in (1 = GENERAL).
  - **Tested:** Uncharted (DLSS through RenoDX's add-on, about 58 fps on a 60 Hz strobe): with even pacing "motion looked noticeably better, even the HUD artefacts looked better", no hitch pauses or late refreshes in 6 minutes; Indiana Jones and the Great Circle (DLSS ray reconstruction); PT-PC.
  - Games that upscale more than one view a frame (Indiana Jones: 640×360 next to 1920×1080) use only the largest, as in DX. A HUD that changes every frame (film grain, dithering or an effect drawn over it, ReShade's included) moves with the scene.
  - A Streamline probe (test) logs what a game tags for Streamline in the first minute, among it whether it hands over a picture without the HUD (Indiana Jones does).
- **[Vulkan] Queue the dark refresh with the lit one** (`QueueDarkRefresh`, on by default), as DX 1.0.43, with the same safeguards: a pending flip after the pair skips one vblank, and it turns itself off when the queued present keeps waiting, trying again after 1, 2, 4 and 8 minutes. Indiana Jones without frame generation: from constant flicker to 3 late refreshes in 96 s, and with frame generation one flash fewer.
- **[Vulkan] Reflex frame limit without frame generation** (`ReflexLimitAtSleep`, on by default): once the automatic frame cap steps down to one game frame per strobe cycle, a game that calls its Reflex sleep is paced there instead of in its present. **ReflexAlign** and **LearnReflexStart** as DX (both on by default, under Advanced): the frame start steered toward 2 ms before the lit pick, and its place in the strobe cycle and margin kept per game in `BFIPresenter_learned.ini`. Three hitch-guard pauses within 60 s while the limit is on switch it off for the session (counted across swap chain rebuilds); the alignment's give-up is remembered only from steady sessions. The frame start search steps 2 ms earlier on repeats, as DX. `ReflexOwnLimit` (test, ini only, off by default) applies the game's own Reflex frame limit at its sleep.
- **[Vulkan]** Frame generation switched off is seen while presentation is slowed (4 seconds of presents matching rendered frames).
- **[Vulkan] Automatic recovery** rebuilds the swap chain only when slow image returns come with missed refreshes (PT-PC's images came back 2.0–2.5 ms late all session with none missed, and the two rebuilds this set off were all that went wrong), and stops for the session after 2 rebuilds that didn't help (was 3).
- **[Docs]** Settings guide: a picture of frame warp without it, with the motion from the picture and with the game's motion vectors; **The game's own motion vectors and depth** under Every cap, the frame start's steps under **Hold at the frame start**; the Vulkan layer under the game's motion, the dark refresh queue, ReflexAlign, the Reflex start and automatic recovery.

## [1.0.43] — 2026-11-18

**The dark refresh is queued with the lit one: fewer late refreshes and no bright flashes from them, with no added latency; the Reflex frame limit's start is remembered per game.**

- **[DX] Queue the dark refresh with the lit one** (`QueueDarkRefresh`, on by default; under Presenter in the settings window). The refresh after the lit one shows the same game frame, so it is drawn and presented right after the lit refresh instead of one vblank later. A stall while it is drawn, where most late refreshes fell (Control: 45 of 49; Jusant: 55 of 60), then has two refreshes of room instead of one, and the lit refresh's pick doesn't move: no added latency. Needs 2 or more frames per strobe cycle, 3 presenter buffers and Wait for vblank; not with Queue one refresh ahead or the LCD savers.
  - **Results** (late refreshes outside hitch pauses): Control about 2.6–3.1 a minute against 5.0 without; Onimusha: Way of the Sword 0–0.2 a minute; Alan Wake (DX9), Soul Reaver I-II (OpenGL), DOOM 3 BFG Edition (32-bit OpenGL): none; South of Midnight 1 in 2.7 minutes; Cocoon (DX11) 1 in 1.4 minutes. The refreshes still late fall on the lit refresh, so what is left is mostly a brief dark flicker instead of a bright flash (Townfall, Jusant).
  - **Recovers after a missed refresh.** One flip landing a refresh late used to leave a pending flip in front of every lit refresh, so each queued present waited a whole refresh and frame age stayed a refresh higher, for the rest of the session (Spider-Man 2, Ratchet & Clank: Rift Apart and Returnal turned the dark queue off within minutes). When a queued present waited, the presenter now skips one vblank to empty the queue, at most once in 0.5 s; the dark refresh shows one refresh longer, once. Rift Apart: 6 skips in 3 minutes and no switch-off; Returnal: 20 skips in 8.5 minutes, mostly around its missed refreshes, no switch-off, and 2.8 late lit refreshes a minute against 5.5 with the skip limited to once in 2 s; Spider-Man 2: 21 minutes with the dark queue on. The log says `QueueDarkRefresh: a flip was still pending after the pair -- skipped one vblank to empty the queue`.
  - **Turns itself off** when the queued present keeps waiting for the lit one: games with `ShowOverlays=1`, whose overlays drawn in every present hold it up (Cocoon), or a frame limiter on the presenter's presents (RTSS's frame limit, Max Frame Rate in the NVIDIA control panel, or NVIDIA's own cap under the refresh rate with Low Latency Mode Ultra or Reflex plus G-SYNC and VSync). It is judged from 5 s after it starts, over windows of 120 pairs, and goes off after two windows in a row where most queued presents waited longer than the lit one; a hitch pause starts the count again, so loading doesn't switch it off (Soul Reaver at start-up). It tries again after 1, 2, 4 and 8 minutes, then stays off for the session. The log says why it went off, naming `ShowOverlays` or the frame limiter when one of them is the cause, and the "held to N presents/s" warning now lists NVIDIA's own cap too.
  - **When it isn't in use**, the settings window says why in amber (Queue one refresh ahead on, fewer than 3 presenter buffers, with a **Use 3 presenter buffers** button, Wait for vblank off, an LCD saver on, or off for the session), and the log says it once: `QueueDarkRefresh not used: …`.
  - Timing log: a `paired` column (1 on a queued dark refresh).
- **[DX] The Reflex frame limit starts where it settled last time** (`LearnReflexStart`, on by default, with `LearnPerGame`). Where ReflexAlign or the coarse alignment left the game's frames in the strobe cycle, and the margin, is kept in `BFIPresenter_learned.ini` per game, refresh rate, frames per cycle and frame-generation factor, saved once the limit has been on for 60 s and still for 30 s. The next session starts there 2 s after the limit comes on, by the shorter way round the cycle, and ReflexAlign steers from there as usual. Dead Space: settled 3 s after the limit came on, against 30 s the first time; Jusant with frame generation 2×: 22.1 ms from release to flash on the next launch against 24.2 ms; Control: about 24 ms against 27–28 ms. A game whose frames went round the strobe cycle under ReflexAlign (Returnal) is remembered too, and starts the next session with ReflexAlign off.
- **[DX]** Reflex log (`BFIPresenter_reflex_*.csv`): `sec_block_ms`, `rfx_tick_ms`, `vram_ms` and `stats_max_ms` time the presenter's own once-a-second calls into DXGI, Reflex and the driver. In Control and Jusant they stayed under 1.3 ms and 0.6 ms, so they aren't a cause of late refreshes.
- **[Vulkan]** No changes; version number only. The dark refresh queue is not in the Vulkan layer.
- **[Docs]** Settings guide: **Queue the dark refresh with the lit one**, with a picture of it against one at a time and Queue one refresh ahead; the Reflex start under **Remember per game**, and under **Frame warp** a higher `FrameWarpMinRate` for games whose filled flashes are distracting in slower stretches (Assassin's Creed Unity at 85: 700 of 705 repeats filled at 55–58 fps).

## [1.0.42] — 2026-11-16

**Frame warp comes to the Vulkan layer; the log analyzer shows the repeats left after frame warp, for DX and Vulkan.**

- **[Vulkan] Frame warp (test feature)**, as in the DX add-on since 1.0.41 (`FrameWarp`, off by default, Ctrl+Shift+W; under Every cap in the overlay): a strobe cycle without a new game frame shows the last frame moved half way along the camera's motion instead of lighting it again. The same passes as DX, as compute shaders (`vulkan/shaders/warp.comp`, `vulkan/bfi_warp_vk.h`), on the graphics queue or the realtime compute queue; the BFI shader reads the motion and the frame shown before from a third descriptor set. `FrameWarpMaxAhead`, `FrameWarpMinRate` and the on-screen display line as in DX.
  - The staging ring has seven frames (was six): frame warp keeps the frame shown before the current one.
  - **Timing log:** `BFIPresenterVK_log_*.csv` gets `warp_ahead` (game frames ahead on a filled refresh, 0 otherwise) and the presenter's GPU time from timestamps (`warp_pass_gpu_ms`, `draw_gpu_ms`, `draw_was_warped`; read back a few refreshes later, while the log runs). `BFIPresenterVK.log` says when frame warp is at work or waiting.
  - Tested on synthetic frames (`tools/warp-test/run_vk.sh`: the layer's own warp code and BFI compute shader on Mesa's software Vulkan driver): the same results as the DX add-on. **In games:** Indiana Jones and the Great Circle (DLSS frame generation 2×, about 60 fps): 243 of 243 and 155 of 213 repeats filled, the rest in a few seconds of loading; DriveClub-PC (45–55 fps against a 60 Hz strobe, Reflex + Boost, `FrameWarpMinRate=60`): 2,376 of 2,636 filled (90%), every one above 75% of the strobe rate. **Cost** (4K, RTX 5080): 0.05–0.12 ms per new game frame and 0.07–0.15 ms more per filled flash, under 1% of the GPU; no added latency.
  - A game that often runs at 60–75% of the strobe rate (DriveClub-PC) can lower `FrameWarpMinRate` to 60 in its own `BFIPresenter.ini`; the default stays 75.
- **[DX]** No changes; version number only.
- **[Tools]** (Tools 1.0.42) **Log analyzer:**
  - A **Repeated after warp** column (and in the copied summary): the repeats left on screen after frame warp filled them, and the cadence counted after filling (Townfall: 4.9% off-cadence before, 0.4% after; hover the cadence for the figure before).
  - Seconds while frame warp waited (frame rate outside its range: menus, loading, or a game below `FrameWarpMinRate`) get a row of their own, so their repeats aren't read as frame warp failing in play; the "game ran slower than the cap" note for them is information, not a warning.
  - **Vulkan:** frame warp from the 1.0.42 `BFIPresenterVK_log_*.csv` with `BFIPresenterVK.log` (repeats filled while at work, frames ahead, GPU time, the waiting row). Vulkan games with frame generation and the layer's Reflex frame limit are now counted against that limit (Indiana Jones: 0.3% off-cadence, not 100%).

## [1.0.41] — 2026-11-16

**Frame warp (test feature): strobe cycles without a new game frame are filled, without holding frames back; the automatic frame cap stops retrying in Reflex games; PresenterResize works again.**

- **[DX] Frame warp (test feature)** (`FrameWarp`, off by default, Ctrl+Shift+W; under Every cap in the overlay). A game that runs just under the strobe rate (57 fps against a 60 Hz strobe) leaves strobe cycles without a new frame; the presenter lit the last frame again, so the picture stood still for a flash and then jumped. With frame warp that cycle shows the last frame moved half way along the camera's motion, measured on the GPU between the last two frames (a brightness pyramid of each frame, block matching down to 1/8 size, then averaged over the whole picture so nothing tears). Frames that arrive in time are shown as rendered. It works on the finished picture, so in every game: no motion vectors, depth or Reflex. No frame is held back, so it adds no latency; it is not frame generation.
  - **For** a game at about 75–99% of the strobe rate that misses single frames, in camera motion. **Not for** a game that holds the strobe rate (nothing to fill), one far below it (the Half cap or frame generation do better), or hitches. With frame generation it works, with less to fill (Control with DLSS frame generation 3×: 103 of 105 repeated cycles filled). Things that move on their own keep their stutter. The settings guide explains when to use it and what a filled flash can show.
  - A still HUD, text and a crosshair's one-pixel lines are never moved.
  - **On-screen display:** a line with the strobe cycles filled a second. **Timing log:** the reflex csv has `frame_repeats`, `warp_state`, `warp_filled` and `warp_ahead` per second, to compare on and off, and frame warp's GPU time (`warp_pass_gpu_ms`, `warp_passes`, `draw_gpu_ms`, `draw_warped_gpu_ms`; GPU timestamps on the presenter's queue, only while the log runs).
  - `FrameWarpMaxAhead` (1.0 game frames), `FrameWarpMinRate` (75% of the strobe rate; below it frames repeat as before).
  - Removed after testing (t1–t2): **even pacing** (`FrameWarp=2`, every frame moved a little: too many errors where frames were fine) and motion **per 8×8 or 4×4 block** (`FrameWarpDetail`: tore the picture where things moved differently). `FrameWarp=2` in an old ini now means on.
  - Tested on synthetic frames (`tools/warp-test`): half a frame ahead, 6% of pixels visibly off against 33% for the repeated frame, HUD and crosshair unchanged. In games: it filled nearly every repeat in Onimusha: Way of the Sword, Ratchet & Clank: Rift Apart, Control (DLSS frame generation 3×: 103 of 105) and Townfall (897 of 898 at 57 fps), with no visible errors reported in Onimusha. **Cost:** no added latency; on the GPU (Townfall, 4K, RTX 5080) 0.07 ms per new game frame and 0.14 ms more per filled flash, under 0.5% in all. It stays a test feature until the benefit is clearer.
- **[DX] The staging ring has seven frames** (was six): frame warp keeps the frame shown before the current one. One more frame of video memory (33 MB at 4K, 66 MB for scRGB), with frame warp off too.
- **[DX] The automatic frame cap no longer goes up and down every 2 minutes in Reflex games that can't hold the refresh rate.** With Reflex, the cap goes back up to Refresh rate when the game's reports say its frames fit well within a refresh. Those reports are taken under the cap, and some games need far more without it: Onimusha: Way of the Sword reported 5 ms per frame at 60 fps, then took 15 ms and ran at 65–71 of 120 fps once the cap was off. The cap stepped back down 3 s later, and the same thing happened every 2 minutes (6 times in 10 minutes), each a burst of unevenly dropped frames. A step up that comes back down within 30 s is now remembered for the session: the next one needs frames at least 20% lighter than those it went up on. One that holds 30 s or more clears it. The log says so: "the step up on Reflex's reports (… ms per frame) didn't hold".
- **[DX] Fix: `PresenterResize` started BFI again in games without OptiScaler** (Ratchet & Clank: Rift Apart, Marvel's Spider-Man 2). Since 1.0.38 the hook on swap chain creation is installed only with OptiScaler (the Elden Ring crash, #119), and PresenterResize finds ReShade's swap chain through that hook: without it, nothing was resized and BFI kept waiting ("no hook on the game-facing swap chain"). The hook is now installed when `PresenterResize` is on too; with it off, nothing changes.
- **[Vulkan]** No changes; frame warp comes to the Vulkan layer in 1.0.42.
- **[Tools]** (Tools 1.0.41) **Log analyzer reports frame warp** from the 1.0.41 reflex CSV: the repeated strobe cycles it filled while at work and how far ahead (Townfall: 897 of 898, 0.50 frames ahead), its GPU time per game frame and per filled flash with the share of the GPU (Townfall: 0.068 ms, +0.136 ms, about 0.4%), when it waited or wasn't available, a line in the session header and its log lines among the presenter events. Motion test unchanged; the tools zip no longer carries old Vulkan layer zips (1.0.33–1.0.36) bundled by mistake.
- **[Docs]** Settings guide: **Frame warp**, and its hotkey. README: **Antivirus warnings** (why a few engines flag the files, and how to check them).

## [1.0.40] — 2026-11-14 (Manager 1.3.20)

**Reflex frame limit with frame generation: in step with the strobe in Vulkan, and closer to the flash in both; tested games front and centre.**

- **[Vulkan] Reflex's frame limit for frame generation keeps its place in the strobe cycle** (`SleepLimitGrid`, on by default), as in DX since 1.0.39. The limit held the game on the PC's clock and the display runs on its own, so the frame starts drifted slowly through the strobe cycle and every so often landed on the lit refresh's pick: bursts of repeated and skipped frames. Each frame start is now placed at a fixed point of the presenter's strobe cycle. With frames arriving at the pick (5 or more repeated and skipped in a second) it moves 2 ms earlier; with frames ready under 1 ms before the pick for 3 s while frames go missing, 3 ms earlier. Indiana Jones and the Great Circle with 2× frame generation: the frame start stayed put for minutes, where on the PC's clock it slid about 1.5 ms a minute toward the next collision with the pick.
- **[DX] [Vulkan] With frame generation, frames ready far ahead of the pick are moved closer** (`ReflexAlignCoarse`, on by default; DX already did this without frame generation). The fixed place is wherever the limit started, which can be a long wait from the flash. After 3 s of frames ready more than 8 ms before the pick while the game holds the cap, the frame start moves later, to 5 ms before it (at most every 20 s; the Vulkan layer once each time the limit comes on). In DX it now runs with ReflexAlign on too, which doesn't steer with frame generation; not with XeSS frame generation. Indiana Jones with 2×: 26 ms from release to flash instead of 33, frames shown as before. Control with 3×: unchanged at about 28 ms (its frames were already close). 007 First Light: no move needed (frames ready 1–2 ms before the pick).
- **[DX] No crash at start in games whose import table changes once loaded.** To find the DXGI factory the game itself uses, the add-on reads the game's import table; Resident Evil 4 crashed there on start, inside ReShade's device creation (reported by JOnceTV, discussion #68). Every entry is now checked against the image and the memory it points at, and a table without import names is skipped; the add-on then takes the factory from dxgi.dll, as it already did for games that don't import it.
- **[Manager] Tested column and "Only tested games".** Each game's entry in the tested-games list at a glance: **yes**, **partly** (working with something off, e.g. without frame generation) or **user** (reported working by a user), with the notes on hover. **Only tested games** shows just those.
- **[Manager] Columns can be moved and hidden.** Drag a header to move its column, pick the columns shown under **Columns** (or right-click a header), **Reset columns** for the default layout; remembered between starts. The saved layout starts over once, for the new column.
- **[Manager] Tested entries found for more names.** A store's edition or subtitle no longer hides the game's entry (Control Ultimate Edition, The Witcher 3: Wild Hunt Game of the Year Edition, FlatOut: Ultimate Carnage Collector's Edition, Little Nightmares Enhanced Edition, Jotun: Valhalla Edition, Grip: Combat Racing, Trine 5: A Clockwork Conspiracy, Directive 8020, GOG's Monkey Island 2 Special Edition: LeChuck's Revenge); accented letters match their base letter (ABZÛ); emulators in a folder named after their release are found by their executable (RPCS3, PCSX2, shadPS4). A sequel or remaster no longer takes the original's entry (Little Nightmares III, Alan Wake Remastered).
- **[Manager] RTX Remix games** (Half-Life 2 RTX): the picture is drawn through Vulkan by `NvRemixBridge.exe`, not by the game's Direct3D 9 .exe. The Manager finds it (in `.trex` or `bin\.trex`), uses the Vulkan layer for the game and puts `BFIPresenter.ini` next to it.
- **[Docs] Tested by users.** Games users reported working, with their name and the thread: Call of Duty: Advanced Warfare and Horizon Forbidden West (JOnceTV), Control: Resonant (miguelbogea), Death Stranding (Fischmann3000), DOOM: The Dark Ages (katexpero2-gif), Elden Ring (mondhersmida87), Megabonk (HighPriest); and the open reports (Avatar: Frontiers of Pandora, Watch Dogs). Thanks to everyone who tested! The README now opens with the tested games.
- **[Docs] More tested games:** Myst Online: Uru Live (DX9, 32-bit), Monkey Island 2: Special Edition (DX9, with a hex edit that lifts its frame-rate cap), Neva (DX11), Star Wars: Episode I Racer (GOG, DX11, 32-bit), Half-Life 2 RTX (Vulkan). ABZU is listed as ABZÛ.

## [1.0.39] — 2026-11-13 (Manager 1.3.19)

**Reflex games: the frame limit stays in step with the strobe, and ReflexAlign is on by default.**

- **[DX] Reflex's frame limit at the game's sleep keeps its place in the strobe cycle** (`SleepLimitGrid`, on by default). The limit held the game on the PC's clock, and the display runs on its own, so the moment the game's frames were finished drifted slowly through the strobe cycle and every so often landed on the lit refresh's pick: bursts of repeated and skipped frames. Each frame start is now placed at a fixed point in the presenter's strobe cycle (as the frame limit for frame generation without Reflex already was). Not with XeSS frame generation, which spaces its frames unevenly by itself: there a fixed place made it worse (Silent Hill: Townfall), so it keeps 1.0.38's timing.
- **[DX] The correction for frames arriving at the pick now works with the limit at the game's sleep.** "Moving them earlier" (5 or more frames repeated and skipped in a second) shortened the driver's limit, which the driver doesn't apply when the limit runs at the game's sleep, so nothing moved and the bursts kept coming back. It now moves the frame start 2 ms earlier. With DLSS frame generation, frames ready under 1 ms before the pick for 3 s while frames go missing also move it 3 ms earlier. Control, 3× frame generation: 0.05–0.19 frames missing a second, against 1.7 in 1.0.38, and about 28 ms from release to flash instead of 32.
- **[DX] Line Reflex's frame limit up with the flash (`ReflexAlign`) is on by default** and no longer a test option. With the drift gone it only follows the game's own render times: God of War Ragnarök, Dead Space, Marvel's Spider-Man 2 and The Midnight Walk were as smooth or smoother with it, and 2–5 ms quicker where frames had waited (The Midnight Walk: 25.5 ms from release to flash, 0.05 frames missing a second). Existing `BFIPresenter.ini` files get it once (`DefaultsVersion=39` records that); set `ReflexAlign=0` for a game that repeats frames with it. Needs Lowest latency pacing; not with frame generation.
- **[DX] ReflexAlign switches itself off for the session when the game's frames don't follow it**: if the alignment moves by 1.5 strobe cycles within 90 s in either direction (Returnal: +188 ms or −72 ms in a few minutes, frames always ready 10 ms before the pick; Pragmata: 27 ms in a minute). `ReShade.log` says "alignment went round the strobe cycle"; the limit then simply keeps its place.
- **[Manager] Test builds count as older than their release, and ticked games can be reinstalled together.** An installed test build (e.g. `1.0.39-t9`) now shows as **Update** once the `1.0.39` release is picked, so **Install / update** and the update-all button replace it in every game at once. For games that already have the picked version, the ticked-games pane has **Reinstall (n)**: it lists the games and asks before it overwrites them. Each game's `BFIPresenter.ini` is kept, and the replaced files are backed up, so **Undo last change** puts them back.
- **[Vulkan]** No changes; version number only. The Vulkan layer's own Reflex frame limit for frame generation (since 1.0.25) keeps its timing: the strobe-cycle placement, the move-earlier correction and ReflexAlign above are DX only for now.

## [1.0.38] — 2026-11-13 (Manager 1.3.18)

**On-screen display, PresenterResize=2 for games that recreate their swap chain, and REFramework from the Manager.**

- **[DX] [Vulkan] On-screen display** (`Osd`, off by default, Ctrl+Shift+F). A small panel over the game with its frame rate and frame time, the presenter's lost and repeated frames and missed refreshes per second with their totals since the last reset (Ctrl+Shift+Z, or **Reset totals** in the overlay), a frame-time graph and CPU / GPU load (GPU: NVIDIA, through NVML), so a game's settings can be tuned without RTSS or opening ReShade's menu. Corner, graph, loads and size are settings (`OsdCorner`, `OsdGraph`, `OsdLoads`, `OsdScale`).
- **[DX] [Vulkan] Split comparison: the side without BFI shows every game frame.** It took one game frame per strobe cycle, like the BFI side, so at 120 fps on a 120 Hz display with 2 frames per cycle both sides showed the same 60 frames a second and the side without BFI was frame doubling, not what the game looks like without BFI. It now shows the newest frame at every refresh, as a display without BFI would: all 120 frames, against BFI's 60. At Half refresh nothing changes (both sides show the same 60).
- **[DX] [Vulkan] Display peak and Panel budget go down to 50 nits** (were 100; `DisplayPeakNits`, `AblGuardBudgetNits`), for dim displays or a deliberately dim picture. Below 100 a red warning under the slider says what to expect: with Display peak, the lit refresh can't reach SDR white, so the picture is darker than with BFI off and highlights are flattened; with Panel budget, bright scenes are cut hard and the brightness swings between scenes get larger. Defaults are unchanged (1400 and 250).
- **[DX] Fix: crash on start with other add-ons that hook swap chain creation** (Elden Ring with ERSS-FG, [#119](https://github.com/artzox/BFI-Presenter/issues/119); most likely Avatar: Frontiers of Pandora). Since 1.0.26 the DX add-on hooked the DXGI factory every game uses to create its swap chain, for FSR frame generation through OptiScaler. When another add-on hooked the same function after it and saved BFI Presenter's hook as its original, the two called each other until the stack ran out (3,993 nested calls in the trace). The hook is now installed only when OptiScaler is in the game (`HookOuterSwapChain=1`, the default; `2` installs it in every game as before, `0` turns it off), and where it is installed, DXGI's own function is read from dxgi.dll and called directly when such a loop shows up.
- **[DX] Resize the game's swap chain to start BFI: `PresenterResize=2`** also resizes a swap chain the game recreated, for games that recreate it once after starting and never resize it (Onimusha, which used to need switching to windowed and back). `1` stays as before: the first swap chain only, since the presenter's resize left God of War Ragnarok's recreated swap chain (frame generation on) black. The Manager sets 2 for the games the tested list names with it (Onimusha, Pragmata), and changes a 1 there to 2.
- **[DX] Fix: freeze when switching DLSS frame generation in the game's menu with OptiScaler** (Onimusha). The game creates a new swap chain while the old one is still shown; the presenter's next Present on the old one waited in the driver for DLSS FG's present thread, which waited on the game's call. While such a call runs, the presenter now holds its presents (at most 2 s). With OptiScaler and REFramework the game can still freeze after a few switches, also without BFI Presenter.
- **[DX] Fix: a recreated swap chain could run at the old frame cap until BFI started** (Onimusha: 30 fps, the 2× frame generation limit). The frame limits at the game's Reflex sleep and through the driver are now cleared when the presenter stops.
- **[DX] Watchdog:** when the game's Present stalls, the log also shows the presenter's step and thread, and the GPU fences between the two, so a freeze shows which side waits on which.
- **[Manager] Install REFramework for RE Engine games** (optional). RE Engine games (Onimusha, Resident Evil, Monster Hunter, Devil May Cry, Street Fighter 6, Dragon's Dogma 2, Pragmata) often crash with ReShade unless [REFramework](https://github.com/praydog/REFramework) by praydog is installed, which looks like the presenter failing. The detail pane of these games has a **REFramework** row: **Install the latest nightly** downloads the newest [nightly build](https://github.com/praydog/REFramework-nightly/releases) and puts its `dinput8.dll` next to the game's executable (the VR files are left out); **Update to the latest nightly** replaces an older one. Nothing is installed without the button, so a setup that already works is left alone. It refuses when `dinput8.dll` belongs to another program (OptiScaler can load as `d3d12.dll` or `winmm.dll` instead); the old file is backed up, so **Undo** restores it.

## [1.0.37] — 2026-11-09 (Manager 1.3.17)

**No more black screen while the presenter compiles its shaders at game start.**

- **[DX] Shorter black screen when a game starts.** The presenter compiled its shaders each time it started, at the highest optimisation level, and nothing could be shown meanwhile: about 1 s in 1.0.25, 1.7–2 s by 1.0.35 as the shader grew with each feature. They are now compiled once per session on a thread started as the add-on loads, usually done before the game's first frame, and kept in `BFIPresenter_shaders.bin` next to the ini (tied to the exact shader source), so from the second start of a version there's no compile at all.
- **[Vulkan]** No changes; version number only (its shaders are built into the layer, so it never had this delay).

## [1.0.36] — 2026-11-09 (Manager 1.3.17)

**RenoFX HDR Boost for SDR to HDR, and a warning for games that run on their own clock.**

- **[DX] [Vulkan] SDR to HDR: RenoFX HDR Boost** (`SdrHighlightMethod=2`, a third choice under **Highlights stretched by**). [ShortFuse](https://github.com/clshortfuse)'s inverse tone mapping from [RenoFX](https://github.com/clshortfuse/renofx) (MIT), ported into the presenter's own pass, so it needs no swap chain upgrade add-on: SDR white is raised by SDR highlights ÷ SDR white along RenoFX's C-infinity ramp (`SdrBoostStart`, `SdrBoostRamp`), in its LMS space with hue restore or by brightness (`SdrBoostSpace`), with its colour blend (`SdrBoostColor`) and its APL Limiter, which lowers the boost in bright scenes (`SdrBoostAplLimiter`, on by default; measured on the GPU from the frame being shown, as in RenoFX, so it adds no latency). Its MIT notice comes with both downloads in `THIRD-PARTY-NOTICES.txt`. Suggested by J3b240 ([#112](https://github.com/artzox/BFI-Presenter/issues/112)).
- **[DX] [Vulkan] Game clock warning.** A game that times its frames on a clock of its own a little off the display (e.g. ICO at 59.94 fps on a 120.00 Hz display) drifts against the strobe cycle: every 15–30 s a frame lands on the lit refresh's flip, which shows as stutter and flashes. The presenter now recognises it, from the frame rate and the steady drift of the frames' arrival, and says in the overlay and the log which refresh rate matches the game (e.g. 119.88 Hz). The Vulkan layer no longer rebuilds the swap chain for it, since a rebuild can't help.
- **[DX] [Vulkan] Automatic frame cap:** a game that comes back at exactly the strobe rate from two tries at the refresh rate in a row (a limit of its own, e.g. a game locked to 60 fps) is tried again every 5 minutes instead of every 30 s, so it no longer gets 4 s of frames off the strobe cycle twice a minute. A new session starts at 30 s again.
- **[Docs]** Settings guide: **RenoFX HDR Boost** and its APL limiter, the **Game clock warning**, and the slower tries at the refresh rate for games locked to the strobe rate.

## [1.0.35] — 2026-11-08 (Manager 1.3.17)

**Split comparison: BFI on one side of the screen, off on the other.**

- **[DX] [Vulkan] Split comparison** (`SplitCompare`, off by default, Ctrl+Shift+C, under Strobe in the overlay). One side of the screen without BFI, the other with it, at the same brightness: what BFI does to motion is visible in one picture, for videos, streams and comparisons. The side without BFI shows every refresh at the light the strobe gives over its cycle, after highlight roll-off and the panel ceiling, so the halves differ only in motion clarity and flicker. The side, the seam position and a soft seam can be set. The idea comes from [unrefined803](https://github.com/unrefined803)'s motion-vector BFI demo ([#111](https://github.com/artzox/BFI-Presenter/pull/111)).
- **[Docs]** Settings guide: **Split comparison**, and its hotkey. README: acknowledgement.

## [1.0.34] — 2026-11-08 (Manager 1.3.17)

**Fix: low resolution in some DX11 games with 1.0.33.**

- **[DX] Scale to the window compares the game's frames with the monitor, not the window.** A game can resize its swap chain while its window is still small, and with 1.0.33 the presenter's swap chain then kept that small size when the window grew: the picture was stretched up from a low resolution (Assassin's Creed Unity: 4K frames shown at 1147x645). Frames are now scaled down only when they are larger than the game window's monitor (Journey at 5120x2880 on a 3840x2160 display still is).
- **[Vulkan]** No changes; the version follows the DX add-on.
- **[Docs]** Settings guide: **Scale to the window** goes by the display's size.

## [1.0.33] — 2026-11-07 (Manager 1.3.17)

**No more flicker in DX11, DX9 and OpenGL games running above the display resolution.**

- **[DX] No flicker in games rendering above the display resolution** (`ScaleToWindow`, on by default). In DX11, DX9 and OpenGL games whose resolution is larger than their window (e.g. 5120x2880 on a 3840x2160 display), the presenter now scales each frame down to the window itself, so its swap chain matches the screen. Before, Windows scaled it, and a flash that reached it just after the vblank was shown a refresh late, swapping a lit and a dark refresh (Journey flickered at 5K while the ABL guard was adjusting the brightness). The log says when frames are scaled.
- **[Vulkan]** No changes; the version follows the DX add-on.
- **[Docs]** Settings guide: **Scale to the window**. Tested games: Journey above the display resolution.

## [1.0.32] — 2026-11-07 (Manager 1.3.17)

**SDR to HDR in 10-bit DX12 games, and a safer swap chain resize to start BFI.**

- **[DX] Resize the game's swap chain to start BFI (`PresenterResize`, off by default) acts only on the game's first swap chain.** A swap chain the game recreates waits for the game's own resize, as before: in God of War Ragnarok, turning frame generation on recreates it, and the presenter's resize there left the screen black. The resize is also only done for the swap chain of the game's own window. Turn it on for games that never resize their swap chain (Hades II, Wreckfest 2, Pragmata).
- **[DX] SDR to HDR for 10-bit DX12 games.** Unreal Engine 4.22+ and 5 games on DX12 use 10-bit buffers even in SDR (Jusant); 1.0.31 converted only 8-bit DX12 games. The buffers are already 10-bit, so only their colour space becomes HDR10, and nothing is resized. It follows the colour space the game sets, at once: SDR is converted; when the game turns its own HDR on (HDR10 colour space on the same buffers), it's shown as it is, and turning it off again brings the conversion back. The log now also says when SDR to HDR isn't used in a DX12 game and why.
- **[Manager] Resize the game's swap chain per game.** Games the tested-games list names as needing it (Hades II without RenoDX, Wreckfest 2, Pragmata) get `PresenterResize=1` in their `BFIPresenter.ini` when the DX add-on is installed or updated, so BFI starts by itself there; a value you set yourself is left alone. The detail pane has a **Start BFI: Resize the game's swap chain** checkbox for every DX game, marked where the list recommends it. The tested-games list no longer gives a game the entry of a longer name that starts the same way (Hades got Hades II's).
- **[Docs]** Settings guide: SDR to HDR in 10-bit DX12 games, and **Resize the game's swap chain to start BFI** acting on the first swap chain only.

## [1.0.31] — 2026-11-06 (Manager 1.3.16)

**SDR to HDR in DirectX 12, and BFI in games that never resize their swap chain.**

- **[DX] SDR to HDR for DX12 games** (`SdrToHdr`, on by default). An 8-bit SDR DX12 game on a display with Windows HDR on is presented as HDR10, as DX11, DX9 and OpenGL games have been since 1.0.30. The game, ReShade and its effects keep the game's own format; only the swap chain's real buffers, which only the presenter draws into, become HDR10 (ST.2084). It starts at the game's resize of its swap chain (most games do one at start), and turns off by itself when the game resizes to a 10-bit or float format (its own HDR, RenoDX, the AutoHDR add-on).
- **[DX] `PresenterResize` (off by default):** BFI, and DX12 SDR to HDR, start inside the game's first resize of its swap chain, and a few games never do one on their own (Hades II and Wreckfest 2 without RenoDX, whose swap chain upgrade did it for them). With `PresenterResize=1`, once the game has presented steadily for 3 s (not while it loads), the presenter resizes the game's swap chain itself, to the size and format it already has, at the start of the game's next Present, as RenoDX does; the game keeps rendering into the same stand-in back buffers. In the overlay under **Advanced > Resize the game's swap chain to start BFI**; it can be turned on while the game waits. Tested in Hades II, Wreckfest 2 and Pragmata.
- **[DX] Video memory check reads from the kernel, as the Vulkan layer has since 1.0.29.** The once-a-second check behind the "more video memory than Windows gives it" warning kept a DXGI adapter for the whole session; in the Vulkan layer that crashed RPCS3 once the code behind it was unloaded. Both now share one D3DKMT query (`common/bfi_vram.h`), and DXGI is used only once at start to find the GPU. The warning itself is unchanged.
- **[DX] [Vulkan] Clearer just-in-time release lines.** The log said "game frames take 39.6 ms", which read like the game's render time; it's the time from the presenter releasing a frame to that frame being finished, including frames already queued ahead. The log and the overlay now say so.
- **[Manager] HDR column:** whether each game has its own HDR output, read from PCGamingWiki (the same page lookup as the graphics API, no extra requests): **native**, **no** (SDR only: SDR to HDR helps here), **limited**, **mod** (a mod or fix adds it), or **?**. The detail pane says what it means for the game. Games looked up before are looked up once more on the next scan to fill it in. Column widths and order are reset once.
  - **HDR mods too:** after the PCGamingWiki lookup the Manager reads the [RenoDX mods list](https://github.com/clshortfuse/renodx/wiki/Mods) (including the Unreal Engine Extended, Unity and Source tables and Related Mods) and the [Luma](https://github.com/Filoppi/Luma-Framework) mods list, checked against the downloads of Luma's latest release; planned and deprecated mods are left out. A game either lists shows **mod** (hover for which, and whether it's in progress), and the detail pane names them. Refreshed once a day.
- **[Docs]** Settings guide: SDR to HDR in DX12, and the games that need **Resize the game's swap chain to start BFI** (Hades II, Wreckfest 2, Pragmata).

## [1.0.30] — 2026-11-04 (Manager 1.3.15)

**Warnings for what's outside the game, and SDR to HDR in DirectX.**

- **[DX] [Vulkan] System check.** Every 10 s the presenter checks for things outside the game that make flashes come late, and the overlay's status box and the log say what to change. Nothing is changed for you.
  - Windows' **Power saver** plan or the **Best power efficiency** power mode, **energy saver**, and a laptop **on battery**.
  - **A monitor driven by another graphics card** than the one the game renders on (Optimus laptops, or a monitor plugged into the motherboard): every frame is copied across on a schedule of its own and the strobe's timing wobbles.
  - **More than one active display**, shown while refreshes are being missed: their refresh clocks are never exactly in step, and in borderless or windowed mode Windows composes them all at one rate.
  - The VRR warning (and the Vulkan layer's frame-limiter warning) now also names Windows' **Dynamic refresh rate**.
- **[DX] SDR to HDR for DX11, DX9 and OpenGL games** (`SdrToHdr`, on by default as in Vulkan). An SDR game (8-bit, or 10-bit with the SDR colour space, as many Unreal Engine 4 games: Obduction) on a display with Windows HDR on is presented as HDR10, so the lit refresh has headroom above SDR white and BFI doesn't make the picture dim. The game keeps its own swap chain; the presenter's own one is HDR10. Same settings as the Vulkan layer: SDR white, highlight expansion and its start. Not the same as Windows Auto HDR: the conversion happens before the strobe, so the lit refresh uses the headroom. DX12 games present through their own swap chain and aren't covered yet.
- **[DX] [Vulkan] More SDR to HDR choices** (after [Pumbo](https://github.com/Filoppi)'s [AdvancedAutoHDR](https://github.com/Filoppi/PumboAutoHDR)), all off by default so the picture doesn't change unless you choose:
  - **SDR decoding** (`SdrGamma`): the sRGB curve, as Windows' own SDR-in-HDR and Auto HDR use; **gamma 2.2**, as most SDR monitors and TVs show it, with deeper shadows; or **gamma 2.4** for games graded for a dark room.
  - **Highlights stretched by** (`SdrHighlightMethod`): the brightest channel, as before, or luminance (mostly near-white highlights; saturated colours stay closer to SDR).
  - **Gamut expansion** (`SdrGamutExpansion`, 0–1): bright saturated colours move past SDR's colour range toward the wider colours of HDR games, as AdvancedAutoHDR's "Extra HDR saturation" (itself after Unreal Engine).
- **[DX] [Vulkan] The AutoHDR ReShade add-on:** when it upgrades the game's swap chain to HDR, BFI Presenter's conversion stays off, also when the add-on does it after the presenter has taken over (DX11, DX9, OpenGL: its frames would otherwise have been converted a second time). The overlay notes when the add-on is loaded.
- **[Vulkan] Games that present each frame twice (RPCS3): the automatic cap steps down only well below 60 game fps.** Stepping down halves the game's own frame rate (60 to 30), so it now happens below 85% of the refresh rate (about 51 game fps at 120 Hz) instead of 95%, and a try at Refresh rate that holds 85% stays there. MotorStorm at about 56 game fps (113 of 120 presents) was held at 30 for 20 s at a time.
- **[DX] [Vulkan] Automatic frame cap: no lock at 60 after a slow start.** It no longer steps down in the first 10 s after the presenter starts, while the game is still warming up. When the game holds exactly the strobe rate (e.g. 60 of 120: its own limit in an intro or a menu, not a struggle), tries at Refresh rate come every 30 s instead of growing to 1 and 5 minutes. Castlevania stepped down to 60 three seconds in and stayed there for a minute although it runs at 120.
- **[Docs]** Settings guide: the system check; SDR to HDR in DX, its new choices, how it differs from Windows Auto HDR and from the AutoHDR add-on, and to turn RTX HDR and Auto HDR off where it is on (a starting-point recipe for SDR games with Windows HDR on). README: Pumbo in the acknowledgements.

## [1.0.29] — 2026-11-04 (Manager 1.3.15)

**Realtime GPU priority for the Vulkan layer.** The presenter's strobe can now run ahead of the game's GPU work in Vulkan games too, where the game leaves room for it.

- **[Vulkan] Realtime GPU priority** (`PresenterQueuePriority`, 2 by default as in DX; the overlay's new **Presenter GPU priority** choice under Advanced > Presenter, applies at the next game start). Vulkan sets queue priority for a whole queue family, not for single queues, and raising the graphics family would raise the game's own queues with it. So the presenter gets a queue of its own in the graphics card's compute family and draws the strobe there as a compute shader (the same picture as before, checked in every swap chain format). It works only in games that don't use the compute family themselves. Many games and emulators do, for work alongside their rendering (async compute): RPCS3 does, and id Tech games likely do. There the presenter stays at normal priority, because raising that family would raise the game's compute work too. DXVK games usually leave it free. Realtime needs the right from the Manager's **GPU priority** row, as in DX; otherwise it falls back to high. The log names the reason when the queue isn't raised, and the overlay's **Presenter queue** line shows what the presenter got.
- **[Vulkan] Automatic frame cap in games that present each frame twice (RPCS3).** It stayed at Refresh rate there, so a game at 35–40 fps (70–80 presents) reached the strobe cycles unevenly. It now steps down to one present per strobe cycle (each frame over two cycles) and tries Refresh rate again every 20 s (Killzone 2). In games that move between 30 and 60 (inFamous at 44–60), it then switches back and forth: use the Half refresh cap there. It costs no more latency than the automatic cap at 30.
- **[Vulkan] Fixed an occasional crash in RPCS3.** The once-a-second video memory check kept a DXGI object for the whole session; when the code behind it was unloaded, the next check crashed. It now reads video memory use from Windows directly (D3DKMT).
- **[DX]** No changes; version number only.
- **[Docs]** Settings guide: realtime priority in Vulkan and why it applies only in some games; RPCS3 games that move between 30 and 60 fps (Half refresh). Tested games: RPCS3 (Killzone 2, inFamous); Dead Space (2023) with the Ishimura patch needs Reflex enabled in `IshimuraPatch.ini` for the automatic frame cap to use Reflex's limit.

## [1.0.28] — 2026-11-01 (Manager 1.3.15)

**The strobe comes first.** A late strobe flickers; a late game frame is only a stutter. 1.0.28 gives the presenter priority over the game on the GPU and the CPU, and makes frame generation under Reflex's limit hold steady through hitches and load screens.

- **[DX] Realtime GPU priority without running as administrator.** The presenter's GPU queue can run at "global realtime", ahead of the game's own GPU work, when Windows allows it. The Manager's new **GPU priority** row grants your account the right for it ("Increase scheduling priority", one administrator prompt, applies after you sign out and back in) and can remove it again. Alan Wake 2 with 3x frame generation: missed refreshes outside hitches down by more than half. Costs about 1 fps in GPU-bound games.
- **[DX] [Vulkan] The presenter thread first on the CPU:** registered with Windows' multimedia scheduler (as audio and the desktop compositor are) and out of Windows' power throttling. `PresenterThreadBoost=0`, or the checkbox under Advanced > Presenter, turns the scheduler part off.
- **[Manager] NVIDIA power management:** "Prefer maximum performance" for the game's driver profile, offered at install (on by default) and per game, so the card doesn't clock down between frames.
- **[DX] Frame generation with Reflex's limit holds through hitches and load screens.** A second or a few without the game's Reflex reports no longer reads as "frame generation off" or "no Reflex": the cap stayed at Refresh rate for 4–7 s after hitches (Alan Wake 2), the limit dropped to 1x (Alan Wake 2, 3x), and a load screen was taken for the game collapsing under Reflex's limit, which turned the cap off for the rest of the session (Control).
- **[DX] Fewer tries at Refresh rate with frame generation.** A try is skipped while the game's own frame times show it can't reach the refresh rate, needs 5 s in a row that say it can, and after a failed try (or one that drops back within 30 s) waits until frames are clearly lighter. Alan Wake 2 and Control: a 4-second stutter every 5 minutes before, about one try per session now.
- **[DX] [Vulkan] Overlay: the "below the cap's frame rate" warning uses the cap in effect.** With the automatic frame cap stepped down it compared the game with the refresh rate (e.g. "60 of 120 fps" while the cap was rightly at 60). With frame generation and Lowest latency, uneven frames now point to Smooth pacing: frame generation can hand frames over in bunches, and Lowest latency shows only the newest of each (Pragmata).
- **[Manager] Ticked-games controls wrap** in a narrow right pane instead of running off its edge (Remove, Change version, the NVIDIA settings and Apply were hidden until the pane was widened).
- **[Manager] Power management for ticked games:** the NVIDIA row for several ticked games (G-SYNC, VSync, Apply) has a **Power** choice too: leave, use global, prefer maximum performance or normal.
- **[Manager] Power column:** the game list shows each game's NVIDIA power management mode next to G-SYNC and VSync (green for prefer maximum performance, grey when inherited from the global profile), and sorts by it.
- **[Docs]** Settings guide: realtime GPU priority, monitoring tools that poll the GPU (MSI Afterburner at a 1000 ms polling period caused the remaining periodic misses in Alan Wake 2; 5000 ms: none in 14 minutes), and why Lossless Scaling's frame generation doesn't work with BFI (it captures the strobed picture on its own clock and multiplies lit or black refreshes depending on the phase; earlier docs said it mostly worked).

## [1.0.27] — 2026-10-30 (Manager 1.3.12)

**The biggest latency update so far.** When the automatic frame cap holds a game to one frame per strobe cycle (e.g. 60 fps at 120 Hz with 2 frames per cycle), the game used to finish its frame and then wait for the flash with your input already read. 1.0.27 holds the game *before* it starts the frame instead, and finds by testing the moment to let it go so the frame is finished just before its flash. That moment is then remembered per game.

- **[DX] Games without Reflex, at one frame per strobe cycle:** Shadow of the Tomb Raider 19 ms from frame start to flash against 25 ms, No Rest for the Wicked 19 against 23, Obduction 23 against 25, Resident Evil 4 27 against 30. Where the old cap left a game's finished frames waiting longest, the gap is much larger: God of War Ragnarök took about 65 ms with the old cap, against about 33 ms held at the frame start by Reflex's limit.
- **[Vulkan] About 6 ms quicker:** P.T.-PC 19 ms from release to flash against 25 ms (the lit frame's age 15.5 ms against 22). Games and emulators that time their frames themselves are recognised and left as they are.
- **[DX] Reflex games:** frames ready far ahead of the flash are moved closer (Dead Space: the lit frame's age 23.7 ms against 26.5 ms).
- **[DX] [Vulkan] Learns once, then starts right:** the first session of a game measures the cap and the frame start (about half a minute of searching after the cap steps down). From the next session on it starts from that result, with no warm-up. If you change the game's graphics settings or display mode, press **Forget this game** once so it measures again.
- **[DX] [Vulkan] Emulators:** games at 59.94 fps are recognised as slower than a 60 Hz strobe, and the log suggests 119.88 Hz, at which they line up exactly (PCSX2, ICO-PC). Fractional refresh rates are read exactly now.
- **[DX] Stability:** a crash from the watchdog's stack log (UE4) and a 5-second hang when a DX game closed are fixed.

All of this is on by default.

### Also in this release

- **[DX] [Vulkan] Overlay regrouped:** an **In use** line at the top, then the options grouped by cap (Refresh rate / below the refresh rate / every cap). Options that don't apply to the game or the cap in use are greyed out with the reason, e.g. the presenter's own limiter options while Reflex's frame limit paces the game. Fine-tuning moved to **Advanced**.
- **[DX] [Vulkan] Below-cap warning:** the **In use** line turns amber when the game stays below the cap for 5 s (e.g. 28 fps under a 60 fps cap): something outside the presenter is limiting it.
- **[DX] [Vulkan] Automatic frame cap:** fewer tries at Refresh rate in games that can't hold it; frames ahead no longer switches to 2 because of the cap's own changes or the frame-start search.
- **[DX] [Vulkan] 32-bit games:** timing is now precise (it moved in 64 ms steps on Direct3D 9's game thread; Alan Wake's cap didn't hold).
- **[DX] Obduction-style streaming stalls** no longer restart the frame-start search.
- **[Vulkan] `FrameGenDllCheck=0`** ignores a frame-generation DLL that a game loads but doesn't use (DriveClub-PC, P.T.-PC with RenoDX); the log names the DLL. RPCS3's doubled presents are no longer taken for frame generation.
- **[Manager] Settings guide button:** a new button in the **Tools** row downloads the settings guide PDF from the newest release on first use (and again when a release brings a newer one) and opens it in your PDF viewer. Without a connection it opens the copy already downloaded.
- **[Docs]** Settings guide (online, PDF, Markdown) follows the new layout, with a diagram of the frame-start hold. The log analyzer reports the frame-start result, remembered data and games slower than the strobe, reads the Vulkan logs, and tells the frame-start hold apart from the old cap.

## [1.0.26] — 2026-10-29 (Manager 1.3.11)

- **[DX] FSR frame generation through OptiScaler: the frame limit for frame generation without Reflex works with it too.** FSR presents every frame, the game's and the generated ones, from a thread of its own, so the presenter couldn't tell the game's frames apart and FSR read as no frame generation. The game still presents to FSR's swap chain once per rendered frame: the presenter now finds that swap chain (by hooking the DXGI factory the game itself uses, before the game creates its swap chain), counts the game's presents there and holds the game right after each of them. Only for FSR frame generation's swap chain; XeSS frame generation and everything else keep the hook on the real swap chain and the timings tested with them. FSR follows a moved frame start with a lag, so its start-time search gives each start time 2 s to settle, prefers 8 ms to spare, makes no 2 ms steps while held, and looks again after 5 s of lost frames (at most every 20 s). The Callisto Protocol (FSR frame generation with OptiScaler's Async on and HUD fix off): 60 of 60 flashes, about 28–34 ms from release to flash. Riven: 55 of 60 flashes on average, 59–60 in 45% of seconds, against 46 and 20% with OptiScaler's 60 fps limit (FSR's own timing moves against the flashes there now and then; XeSS frame generation is steadier in Riven). `HookOuterSwapChain=0` in the ini turns the hook off.
- **[Vulkan]** No changes; version number only.
- **[Manager] Motion test and log analyzer buttons.** A **Tools** row downloads the tools on first use (from the newest release with a tools zip, so a release without one is fine) and updates them when a newer one comes out. **Motion test** keeps `BFIMotionTest.exe` in a folder of its own, listed as **BFI Motion Test** in the game list: install ReShade and BFI Presenter there like in a game, and the button starts it from then on (updates replace only the exe). **Log analyzer** opens the analyzer page in your browser. The message shown when the motion test starts goes away when it closes; the log analyzer's after 15 seconds.
- **[Docs]** Settings guide and example ini: FSR frame generation through OptiScaler. Tested games: The Callisto Protocol with FSR frame generation; Riven with FSR frame generation.

## [1.0.25] — 2026-10-28

- **[DX] Frame limit for frame generation without Reflex (`FrameGenLimitWithoutReflex`, on by default).** Frame generation in games without NVIDIA Reflex (e.g. XeSS or FSR frame generation through OptiScaler) had no limit from the presenter: the game rendered as fast as it could, and generated and real frames reached the flashes unevenly. The presenter now tells the game's own frames from frame generation's (frame generation presents its generated frames from a thread of its own), and with the Refresh rate cap holds the game to one rendered frame per strobe cycle × the frame-generation factor: e.g. 30 rendered / 60 presented at 120 Hz with 2 frames and 2×. The game is held right after its own Present, where Reflex would hold it at the start of the next frame, on the refresh grid; a generated frame submitted together with the game's frame is shown at one flash and the game's at the next; and the start time is found by trying it out: for about 25 s after the limit comes on, start times across one strobe cycle are tried 2 ms apart, and the one with every frame reaching a flash, at least 3 ms to spare, and the shortest release to flash is kept (the log lists them all). The start stays on the strobe-cycle grid through hitches, moves 2 ms earlier if frames start repeating at their flash, and is looked for again when frames keep missing their flash or release to flash grows by 6 ms or more (at most once a minute: the game's GPU work can change, Riven with OptiScaler's denoiser 2.6 → 7 ms a frame). Steering by how long frames wait, as `ReflexAlign` does, hunted with frame generation: frames a pair apart wait a refresh more by design, and in one Riven run the frame start moved 3 ms later every second for minutes and motion stuttered. Only while that leaves about 28 rendered fps or more. Riven with DLSS 5 and XeSS frame generation through OptiScaler (its own frame limit off), a 10-minute run: 59–60 of 60 flashes in 78% of seconds, about 37–40 ms from release to flash, against about 43 ms with OptiScaler's 60 fps limit. While it is in use the automatic frame cap stays at Refresh: the presenter's own cap on top held frame generation's presents too, and the game's window stopped responding for seconds now and then (The Callisto Protocol). With OptiScaler's FSR frame generation all presents come from FSR's own thread, so it isn't recognised yet; keep OptiScaler's own limit there.
- **[Vulkan]** No changes; version number only.
- **[Docs]** Tested games: Riven and The Callisto Protocol with XeSS frame generation and the presenter's limit. Settings guide, latency, example ini.

## [1.0.24] — 2026-10-28 (Manager 1.3.9)

- **[DX] [Vulkan] Video memory warning.** When a game uses more video memory than Windows gives it (3 of 5 seconds over the budget), Windows moves part of it to system memory and the GPU stalls now and then: missed refreshes, frame generation dropping its generated frames, BFI pausing. The status box and the log now say so, with the amount and the budget, and suggest lowering the game's texture or memory settings. Indiana Jones and the Great Circle at 4K with 2× frame generation ran 150–250 MB over: every 20–90 s presentation slowed, the Reflex frame limit went off and BFI flickered; with a lower Texture Pool Size it holds. The flash hints no longer suggest 4 presenter buffers while video memory is over or within 256 MB of the budget (each 4K buffer is about 33 MB).
- **[Vulkan] The Reflex frame limit stays on through short slowdowns.** When presentation slows for a few seconds, frame generation drops its generated frames and comes back by itself; those seconds no longer count as frame generation switching off, so the limit doesn't go off and on again (each time about 3 s uncapped).
- **[Vulkan] Automatic recovery waits 5 seconds** of slowed presentation instead of 3. Slowdowns of 2–3 s (a game close to its video memory budget, settings menus) recover by themselves, and a rebuild there only added a hitch. A window over the game or the ReShade menu still triggers it.
- **[DX] [Vulkan] ReLimiter warning.** When ReLimiter (`relimiter.addon64`) is loaded, the status box and the log say that its frame limit stacks with the presenter's cap, that its G-SYNC handling can switch frame generation's mode back and forth (a ~30 fps lock in Control until G-SYNC was off for the game, #26), and that its smoothness reading looks worse than the screen because the presenter holds each frame for its flash (#27). Remove it from the game's folder or turn its limiter off, and use the presenter's frame cap.
- **[DX] [Vulkan] Ctrl+Shift+K: log marker.** Writes a marked line to the log with the last second's state (frame rate, frame generation, the Reflex limit, video memory), to find a moment you noticed in a long session when sending a log.
- **[Manager] What's new before an update.** A game's Update, Update layer, Update outdated and Update Manager first show what changed since the installed version, from the release's changelog: only the entries for that part (DX add-on, Vulkan layer, shader or Manager), across every version in between, one line each with the details a click away; Update or Cancel. **Show this before updating** turns the window off; a **What's new** button next to the message afterwards still shows the changes, and games and the Vulkan layer with an update available have one too. The built-in shader copy is the current one.
- **[Shader]** Its version now reads 1.0.21, the last release that changed it (the ABL guard's window curve in 1.0.20, the Ko-fi link in 1.0.21). It still read 1.0.10, so the Manager didn't offer those changes as an update to games with the shader.
- **[Docs]** Tested games: Indiana Jones and the Great Circle, video memory and Texture Pool Size. Settings guide, READMEs and example ini: automatic recovery after 5 seconds, Ctrl+Shift+K.

## [1.0.23] — 2026-10-27

- **[Vulkan] Automatic frame cap with frame generation in Reflex games.** The layer now passes the game's NVIDIA Reflex calls (`VK_NV_low_latency2`) through itself: frame generation is recognised from the game's Reflex sleep (one call per rendered frame) against its presents, and with the Refresh rate cap and the automatic frame cap it is capped to one presented frame per strobe cycle by a frame limit in the game's Reflex sleep, as in the DirectX add-on. Only while that leaves about 30 rendered fps or more: Indiana Jones and the Great Circle with 2× at 120 Hz holds a steady 30 rendered / 60 presented with a new frame on every flash; 3× (20 rendered) lagged and presented unevenly, so it stays at Refresh. While the limit paces frame generation, the game's presents are not held (frames ahead, the Refresh cap's release): holding them built a backlog (about 120 ms from frame start to the GPU). The game's own Reflex frame limit is taken out of the driver, which would count the presenter's presents; if the game falls far below the limit, it is dropped for the session. A stall or a rebuilt swap chain (its first second has few presents) does not count as frame generation switching off: in testing that switched the limit off after the layer's automatic swap-chain rebuilds.
- **[DX]** No changes; version number only.
- **[Docs]** Settings guide, example ini, Vulkan README; tested games: Indiana Jones and the Great Circle with 2× frame generation.

## [1.0.22] — 2026-10-26

- **[DX] Line Reflex's frame limit up with the flash (`ReflexAlign`, off by default).** Reflex's frame limit starts each game frame on its own clock, so a finished frame waited up to a whole strobe cycle before the lit refresh showed it, by an amount that changed from launch to launch. With this on, the presenter measures that wait (from the frame's copy finishing on the GPU) and moves the start of each frame until frames are ready about 2 ms before their flash, backing off when frames start missing it. God of War Ragnarök: about 31 ms from release to flash every launch, against 31–44 ms. Games with uneven frame times gain little and can repeat a frame now and then (Spider-Man 2: 1.5 ms quicker, more repeats; Dead Space: no change), so it is off by default. Needs Lowest latency pacing; not with frame generation. The reflex timing log has two new columns: how long frames waited before their flash (also with the option off) and how far the frame start has moved.
- **[DX] Fixed: loading stalls read as frame generation.** The Witcher 3 with frame generation off stopped its Reflex reports in loading stalls at 27–29 fps, which counted as frame generation for about 20 s (the cap at Refresh, Reflex's limit off). DLSS-G on the present path now counts only at a frame rate frame generation would give.
- **[Docs]** Tested games: God of War Ragnarök with `ReflexAlign=1`; Dead Space (2023) with Lowest latency pacing.

## [1.0.21] — 2026-10-26

- **[DX] Fixed: God of War Ragnarok lost Reflex's frame limit at launch.** The game has DLSS Frame Generation on its present path with frame generation off. In the first second of Reflex reports, before the rendered-frame counts came in, that was taken as frame generation, the limit doubled, the game fell to 30 fps, and the collapse check switched Reflex's limit off for the session (the automatic frame cap then used the presenter's own cap: about 45–53 ms from frame start to the GPU against about 15 ms with Reflex's limit). DLSS-G on the present path now counts only once the game's Reflex reports have stopped (Returnal with frame generation), and the frame-generation factor steps up only after 3 seconds in a row agree.
- **[DX] Frame generation switching on or off no longer drops Reflex's limit.** Until the switch is confirmed the limit keeps its frame-generation factor, so the game runs at half the cap for a few seconds (Returnal with frame generation turned off); the collapse check now waits for it. The check for frame-generation DLLs on the present path also runs every quarter second instead of every 30th present: at low frame rates it read frame generation on, off, on... every two seconds.
- **[DX] Status box: the frame-generation line starts with its state** (off, active, or active with its factor, e.g. 2x) and lists the loaded components after it. It only listed the components, which some games load with frame generation off.
- **[DX] [Vulkan] [Shader] Support on Ko-fi.** A **Support on Ko-fi** button at the end of the Save preset / Reload ini row opens ko-fi.com/artzox in the browser; the shader shows the link in a Support section at the end of its settings.
- **[Docs]** Tested games: Marvel's Spider-Man 2 with and without frame generation; Returnal: change frame generation only from the main menu or restart the game after changing it (turning it off mid-game slows the game down, also without the presenter); Onimusha: OptiScaler NR keeps frame generation on in menus.

## [1.0.20] — 2026-10-23

- **[Vulkan] Fixed: SDR games shown as HDR10 (`SdrToHdr`) were oversaturated.** Their BT.709 colours went into the HDR10 output unconverted; they now go through the BT.709 → BT.2020 conversion (ITU-R BT.2087) first. Thanks to speedlemur (#70).
- **[DX] [Vulkan] [Shader] The ABL guard follows the panel's window curve.** It only kept the lit refresh's average under `AblGuardBudgetNits`, but an OLED holds less brightness on a large area than on a small one: a 25% area at 800 nits (average 200) went through and the TV's own limiter dimmed it. Each bright area is now held to what the panel sustains at its size, by default from **Peak brightness** (`DisplayPeakNits`) at 10% of the screen down to the budget at 100% (e.g. about 700 nits at 25% and 420 at 50% with 1400 and 250). `AblCurve=10:1400,25:600,50:400,100:250` takes a panel's measured curve (DX and Vulkan). Thanks to speedlemur (#71).
- **[DX] [Vulkan] [Shader] The ABL guard measures HDR10 with BT.2020 luminance weights.** It used BT.709's, which under-counted red by about 19% in HDR10. SDR and scRGB are unchanged. (#70)
- **[Docs]** Tested games: Mirror's Edge Catalyst with Windows Auto HDR: lower Gain or Auto HDR's intensity; the ABL guard can't see Auto HDR's output.

## [1.0.19] — 2026-10-23

- **[DX] [Vulkan] Flash hints.** When refreshes keep being missed (3 of the last 10 seconds, loading screens not counted), the status box suggests the next step, one at a time, instead of the general "Missed refreshes break the strobe" line: start Steam or the game's launcher as administrator when the presenter's GPU queue fell back from realtime (DX); 4 presenter buffers at 2 or 4 frames per cycle (no extra latency); Queue one refresh ahead (+1 refresh of latency); then lighter game settings or the Half refresh cap. The VRR, frame-limiter and VSync warnings still come first. Buttons apply a step and save it to the game's `BFIPresenter.ini`; nothing is switched on without a click. **Hide flash hints** turns them off for the game (`FlashHints=0`; Advanced > Flash hints brings them back). The hint goes away after 30 s without missed refreshes.

- **[DX] Fixed: games collapsing to about 7–8 fps under a Reflex frame limit (The Witcher 3, Returnal, Pragmata).** The driver's frame limit (Reflex's minimum interval, and NVIDIA's Max Frame Rate while Reflex is on) paces the game by the presents it sees on the swap chain. With the presenter those are its own, 120 a second whatever the game does, so the driver kept holding the game longer until it ended at about 7 rendered fps. The presenter now paces the game itself where Reflex would, in the game's own Reflex sleep call at the start of each frame, and gives the driver no limit. With frame generation it paces the rendered frames (e.g. 30 for 60 presented with 2× frame generation). The Witcher 3 with DLSS frame generation now holds 60 of 60 at the Refresh cap with the automatic frame cap, about 30 ms from release to flash, and at Half refresh with **Apply the cap with Reflex's frame limit**. A game's own Reflex limit (Returnal sets 16,666 µs by itself) is applied the same way and taken from the driver. Pragmata with 2× or 3× frame generation now holds Refresh with the automatic frame cap too. Games that call their Reflex sleep more than once per rendered frame (DLSS 5 injectors with frame generation in Onimusha: Way of the Sword call it twice) keep the driver's limit, which held them at an even 60; ReShade.log says so. `ReflexLimitAtSleep=0` goes back to the driver's limit everywhere. The safety net for collapses stays.
- **[DX] Automatic frame cap in Reflex games: Reflex's limit with frame generation, and by default without it too.** With frame generation, Reflex's limit (now at the game's sleep) paces it: Alan Wake 2 with 3× about 42 ms from frame start to GPU against about 140 ms with the presenter's cap. Without frame generation, frame start to flash was about the same or a little quicker with Reflex's limit (Onimusha about 54 ms against 58, God of War Ragnarök 54–64 ms against about 70). **Presenter's own cap without frame generation** (`AutoCapOwnWithoutFg=1`) uses the presenter's cap with just-in-time release while frame generation is off; the cap then follows frame generation being switched on and off.
- **[Docs]** With frame generation in Reflex games the guides now recommend the Refresh rate cap with the automatic frame cap also when frame generation only reaches about 60 fps (Half refresh + Smooth remains the advice without Reflex). Tested games: The Witcher 3 and Pragmata with frame generation at Refresh + the automatic frame cap; Returnal's own Reflex limit; Alan Wake 2 with 3×; Onimusha: Way of the Sword with DLSS 5 (ShortFuse's injector or OptiScaler NR) and 2× frame generation, which turns frame generation off in its menus.

## [1.0.18] — 2026-10-23

- **[DX] [Vulkan] The overlay's controls no longer move when the status changes.** The status line and the warnings at the top sit in a box of fixed height (7 lines; it scrolls if more are showing), so a warning appearing or going no longer pushes every control below it up or down. **BFI enabled** is now right under the version line, above the box.
- **[DX] Fixed: DirectX 11 games that make a second swap chain for their window hung at start.** DARQ (32-bit Unity) makes a new swap chain about a second after starting (4× MSAA, then 2×) while the first still exists; the presenter stayed on the first, and the game presented to the new one under the presenter's window. The presenter now moves to the new swap chain.
- **[Docs]** Tested games: Observer: System Redux holds 120 fps at 4K with the Refresh rate cap + Lowest latency. Need for Speed: Porsche Unleashed now recommended with the NFS5 Enhanced mod (its Direct3D 11 renderer) and `BFIPresenter.addon32`, at Refresh rate + Lowest latency, with the CRT-Standalone shader for the full retro look. Riven (2023) with DLSS 5 at 4K: XeSS frame generation through OptiScaler, limited to 60 (OptiScaler.ini and Engine.ini settings in the notes), at the Refresh rate cap with the automatic frame cap off. DARQ (32-bit, v1.0.18 or newer); ReShade's overlay can misbehave in it on its own (stray mouse movement and keystrokes).

## [Manager 1.3.8] — 2026-10-21

- **[Manager] Fixed: Observer: System Redux (and Observer) were missing from the list.** Executables with "server" in the name are skipped as dedicated servers, and "Observer" contains it; every exe of the game was skipped, and a game without an exe isn't listed. Words like Observer and Crash Bandicoot are now exempt.

## [Manager 1.3.7] — 2026-10-21

- **[Manager] Direct3D 8 games are recognised** (from PCGamingWiki and from a `d3d8.dll` import) and shown as "D3D8" instead of "?". They get the DX add-on route, through Direct3D 9: **Install ReShade** copies ReShade as `d3d9.dll`, and the game's notes say to download the d3d8to9 converter by crosire and put its `d3d8.dll` next to the executable, with a link to [d3d8to9](https://github.com/crosire/d3d8to9) (or to use ReShade's own setup with Direct3D 8 picked, which downloads it). With dgVoodoo installed they stay on its Direct3D 11 route. Executables are read again once for the new check.
- **[Manager]** Links in a game's notes can be clicked and open in the browser. The labels in the details pane are spaced to the longest one, so "NVIDIA profile" no longer runs into the profile name.
- **[Manager]** A PCGamingWiki page that lists only APIs BFI Presenter doesn't support (e.g. Direct3D 7) now says so in the game's notes, instead of "PCGamingWiki's page lists none".

## [Manager 1.3.6] — 2026-10-21

- **[Manager] Fixed: PCGamingWiki lookups stopped working for everyone.** PCGamingWiki no longer answers anonymous Cargo (database) queries ("You don't have permission to run arbitrary Cargo queries"), so every lookup failed, `pcgw_cache3.txt` stayed empty, and games whose executable doesn't show the API (launchers, APIs loaded at run time) kept "?". The Manager now reads the game pages themselves through the standard MediaWiki API, up to 20 pages per request by title with redirects followed, and takes the Direct3D, Vulkan and OpenGL versions from each page's API box. A Steam game must land on a page that lists its app id; if its name doesn't lead there, the wiki's Steam app id redirect finds the page (one request per such game). Results already in the cache are kept. The first scan of a large library takes a few minutes; after that games are looked up again every 30 days (7 when not found).
- **[Manager]** Requests now identify the Manager by name, version and repository, as wikis ask of API clients, and ask PCGamingWiki for JSON instead of GitHub's media type.

## [1.0.17] — 2026-10-21

- **[DX] [Vulkan] New: Gradual mode for the LCD image-retention protection** (`LcdSaverGradual`, Mode: **Immediate** | **Gradual**; Immediate stays the default). Immediate is the existing fade, shift by one refresh, fade back every `LcdPhaseSwapSeconds`. Gradual instead slides the light slowly from one refresh into the next, with the cycle's light kept constant, so there is no fade, no brightness change and no stutter. The design follows the LCD Saver of the [Blur Busters](https://blurbusters.com) CRT beam simulator by Mark Rejhon and Timothy Lottes (MIT), written from scratch for BFI Presenter.
  - **At 2 frames per cycle: hold, drift, hold.** Halfway through a slide the light is split 50/50 over both refreshes, which is the same as no BFI for that moment, so the light stays fully on one refresh for `LcdGradualHoldSeconds` (120), slides to the other over `LcdGradualDriftSeconds` (10) and holds again. Motion is sharp about 92% of the time. Hold 0 = drift continuously.
  - **At 4 frames per cycle and up: continuous drift**, once through the whole cycle every `LcdGradualSeconds` (1000, 20–1200, the Blur Busters default). A 4-frame cycle is still dark half the time mid-slide, so clarity barely changes.
  - Plain strobe only (BFI and Variable MPRT); with Sine BFI, Invert cycle or Rolling scan the Immediate swap is used. With the BFI method the highlights are rolled off once for the whole lit picture and then shared between the refreshes, so the slide doesn't change them.
  - Not tested on a high-refresh LCD yet: reports welcome. If a ghost image appears at 2 frames, lower the hold seconds (one IPS tester still saw one with Immediate swaps every 30 s).
- **[Docs]** Settings guide (and PDF): the LCD section explains both modes, with a new diagram of the hold–drift–hold and the slow drift. DX reference, example ini and README updated.
- **[Tools] New: log analyzer and motion test** (`BFIPresenter-Tools-v1.0.17.zip`). The log analyzer is an offline page: drop in a session's timing logs and `ReShade.log` for per-setting cadence, repeats and skips, latency, and the setting that ran most evenly. The motion test (`BFIMotionTest.exe`) is a Direct3D 12 program with moving test patterns that ReShade and the presenter hook like a game, to compare settings on the same picture on any display. Both are in `tools/`.
- **[Docs]** Tested games: The Elder Scrolls IV: Oblivion Remastered recommended without frame generation (it shows a lot of artifacts in this game), at 2 frames per cycle with Half refresh + Smooth + Apply the cap with Reflex's frame limit, especially with DLSS 5 (just-in-time release is at its limit there: the game's frames take nearly the whole cap interval).

## [Manager 1.3.5] — 2026-10-19 (with the 1.0.16 release)

- **[Manager] Update button.** When the latest GitHub release carries a newer Manager, **Update Manager to …** appears next to **Check GitHub** (checked once after the first scan of each start, also when a folder is picked as the source). It downloads the new exe, swaps it in for the running one and restarts; the game list, settings and backups are kept. Needs the Manager in a folder you can write to.
- **[Manager] Fixed: "?" for many games' APIs after a large scan.** PCGamingWiki was asked about 25 games per query; for games without a Steam app id (looked up by name, with their edition variants) the query URL grew past the Manager's 4,096-character limit, the lookup stopped there, and every game after it fell back to its executable, often "?". Queries are now kept short, a failed one is retried once and then skipped (two in a row stop the lookup), and the cache is saved after each one, so the next scan continues where it stopped instead of asking again for every game. The detail pane says why an API is "?".
- **[Manager] Fixed: the PCGamingWiki tooltip appeared on "Ask about G-SYNC and Vertical Sync when installing"** (under Libraries...). Each option has its own tooltip now.
- **[Docs]** Tested games: Moons of Madness now recommended with the presenter at Half refresh + Lowest latency (the BFI shader still works); Blasphemous at Refresh + Lowest latency (locked at 60 fps), or with the BFI shader at 120 Hz with NVIDIA Smooth Motion.

## [1.0.16] — 2026-10-19

- **[DX] Fixed: a loading screen could switch off the Reflex frame limit for the whole session.** The collapse safety net from 1.0.14 counted a loading stall right after the automatic frame cap stepped down as a collapse (Until Dawn's startup load: 1–12 fps, with the hitch guard paused and the window not responding), so frame generation then ran uncapped at about 65 fps. Seconds below 3 fps or with the hitch guard paused now restart the check instead of counting. Real collapses keep drawing steadily with the hitch guard running and are still caught (Returnal about 7 fps, Pragmata about 8). Until Dawn with frame generation now holds 60 at the Refresh cap.
- **[Docs] Frame generation at Half refresh.** When frame generation's output is only about the strobe rate (e.g. 60 at 120 Hz: 3× at about 20 rendered fps, 2× at about 30), Half refresh + Smooth shows every generated frame and was both smoother and quicker than Reflex's limit at Refresh: Alan Wake 2 with 3×, 60 of 60 flashes at about 99 ms from input to flash against about 7% repeated at about 130 ms. README, settings guide, DX README and tested games.
- **[Docs]** Tested games: Pragmata works with frame generation at Half refresh + Smooth (change the resolution once to start BFI); Until Dawn at Half as an alternative; Kena runs smoothly at Refresh with the automatic frame cap; South of Midnight and Alan Wake 2 recommended settings.
- **[Vulkan]** No changes; version number only.

## [1.0.15] — 2026-10-19

- **[DX] New: Apply the cap with Reflex's frame limit** (`CapWithReflex`, **off by default**; checkbox under Game frame cap). With Half, Quarter or another cap below the refresh rate, in games with NVIDIA Reflex, the cap is applied by Reflex's own frame limit, like a game's own Reflex fps limit, instead of just-in-time release. **Only for games whose frames arrive irregularly at Half or Quarter**, where just-in-time release keeps switching itself off and motion stutters: The Midnight Walk at Half, 1.7% of flashes off-cadence with it against 15.6% without, with no in-game limit needed. **It adds latency compared with just-in-time release**, about 10–20 ms, and is no smoother in games where just-in-time release works: Silent Hill 2 at Half, 2.2% against 1.3% off-cadence and 34 ms against 25 ms release to flash; Alan Wake 2 at Quarter, 56 ms against 35 ms. Games without Reflex keep the presenter's cap; a game that collapses under the limit falls back to it for the session.
- **[DX]** The log no longer says "automatic frame cap: Refresh rate (frame generation active, no Reflex)" when the cap is changed by hand.
- **[Docs]** Settings guide, DX README and example ini: the new option. Tested games: The Midnight Walk recommended at Half with it.
- **[Vulkan]** No changes; version number only.

## [1.0.14] — 2026-10-19

- **[DX] Fixed: games that collapse under a Reflex frame limit.** In Returnal the automatic frame cap's Reflex limit dropped the game from 60 to about 7.5 fps, and so did the game's own 16,666 µs limit, which it switches on and off by itself. The presenter now notices the collapse within 2 seconds and, for the rest of the session (also across swap-chain changes): sets no Reflex limit, takes the game's own limit out of its Reflex calls, and caps with its own cap instead. Returnal now holds a steady 60 fps without frame generation. The log says when this happens.
- **[DX] Frame generation without Reflex reports.** When a game that gave Reflex reports stops giving them while DLSS-G presents, the automatic frame cap counts it as frame generation and stays at Refresh, instead of holding DLSS-G's frames with its own cap.
- **[Docs]** Tested games: Jusant recommended with DLSS frame generation and the automatic frame cap (it removes the engine's judder; with RenoDX, use the UE Extended mod), Returnal notes. Settings guide and DX README: the collapse fallback.
- **[Vulkan]** No changes; version number only.

## [1.0.13] — 2026-10-18

- **[DX] Fixed: with DLSS frame generation the Reflex frame limit switched on and off every second** (1.0.12): the frame-generation check compared one second's presents with the previous second's rendered frames, so the limit undid its own detection, with heavy stutter (God of War Ragnarok). Presents and rendered frames are now compared over the same second, and the state changes only after 3 seconds in a row (on) or 5 (off). The automatic frame cap doesn't step down while that may be changing.
- **[DX] Reflex games: the automatic frame cap steps down with Reflex's frame limit, with or without frame generation.** The presenter's own cap is used only in games without Reflex. When DLSS-G switched itself off near the limit, the presenter's cap had held the game at Present behind DLSS-G's queue (~57 ms from release to flash, God of War Ragnarok); the driver's limit keeps the game paced where it reads input. With frame generation, it tries Refresh only every 5 minutes (each try is 3 s without the limit, which DLSS-G shows as a stutter).
- **[DX] Reflex limit phase.** The limiter paces the game on its own clock, so its frames could settle right at the moment the presenter picks one for the lit refresh, where a little jitter repeats one frame and skips the next again and again (10–18 times a second for a whole run, against none in another). When that happens, the limit is shortened by 0.15 ms for one second to move the frames away; the log says when. Tested in Control, Silent Hill 2, Alan Wake 2 and God of War Ragnarok with frame generation: a new frame on 60 of 60 flashes.
- **[Vulkan]** No changes (the Vulkan layer has no Reflex limit); version number only.

## [1.0.12] — 2026-10-18 (Manager 1.3.4)

- **[DX] [Vulkan] Automatic frame cap** (`AutoFrameCap`, on by default, with the Refresh rate cap). When the game can't hold the refresh rate (3 s below 95% of it, e.g. 90 fps at 120 Hz), frames between the strobe rate and the refresh rate were dropped unevenly, which judders. The cap now steps down to one game frame per strobe cycle (e.g. 60 fps at 120 Hz with 2 frames per cycle), so every flash shows the next frame (Onimusha: a new frame on 60 of 60 flashes, ~25 ms release to flash). Back to Refresh: in DX games with NVIDIA Reflex, when the game's own reports (GPU, simulation and submit time per frame) stay under 85% of a refresh for 10 s; otherwise after a ~3 s try at Refresh that holds 95% of the refresh rate, after 30 s, then 60 s, then every 120 s while it keeps failing. The overlay shows which cap is in use. Old `BFIPresenter.ini` files don't have the key, so they get it on too: untick it in the overlay and save to keep the old behaviour.
- **[DX] Frame generation: Reflex frame limit at one presented frame per strobe cycle.** With the automatic frame cap on and frame generation detected, the cap stays at Refresh and Reflex's own frame limit is set to one presented frame per strobe cycle (e.g. 16.7 ms at 120 Hz with 2 frames): the driver paces DLSS frame generation so every flash gets the next frame (God of War Ragnarok: 60 of 60, ~21.5 ms release to flash, against 57 with frames dropped at ~76 fps). The game's low-latency and Boost choices are kept, the limit is sent again every 2 s (the game or driver reset it), and the game's own setting comes back when frame generation stops. Frame generation is detected from Reflex's rendered frame numbers (presented frames well above rendered ones), or, without Reflex, an FSR or XeSS frame-generation module presenting; DLSS-G's module alone doesn't count, since it sits on the present path with frame generation off too. Needs a game that uses Reflex (every DLSS frame-generation game does). The overlay warns when frame generation runs with a cap below the refresh rate. The Vulkan layer has no Reflex frame limit: with a frame-generation module loaded, its automatic frame cap stays at Refresh (in testing, Vulkan games' Reflex calls didn't show whether frame generation was on, and the limit made presentation less steady).
- **[Vulkan] Presentation recovery backs off when rebuilds don't help.** In a game that keeps the GPU busy, images come back late for that reason, not because of the desktop compositor, and a new swap chain can't fix it: Indiana Jones and the Great Circle with heavy settings rebuilt every 20-30 seconds. When presentation slows again within a minute of a rebuild, the next one waits twice as long (20, 40, 80 s); after 3 such rebuilds in a row, automatic recovery stops for the session and the log says why. Ctrl+Shift+O still rebuilds by hand, and no longer rebuilds twice when the keys are held a moment. Late images during the automatic frame cap's short tries at Refresh don't count either: the game runs uncapped then and fills the GPU (Red Dead Redemption 2: 20-30 a second).
- **[DX] [Vulkan] Lowest latency is the default frame pacing for new ini files.** Smooth adds about a refresh of latency at the Refresh cap, and with frame generation a full cycle (God of War Ragnarok: ~38 ms against ~21.5 ms) with no smoother motion; it only helps at Half or Quarter while just-in-time release keeps hitting its limit. Existing `BFIPresenter.ini` files keep their `FramePacing`: set it to 1 by hand, or pick Lowest latency in the overlay and save.
- **[DX] Reflex timing log:** with the timing log on, `BFIPresenter_reflex_<date>_<time>.csv` has a line a second with the cap in use, the Reflex limit applied, release-to-flash latency and the game's Reflex reports (simulation, GPU and queue times, rendered fps).
- **[Manager] Battle.net games** are found too (Blizzard's and Activision's games, from their uninstall entries), on by default under **Libraries...**.
- **[Manager] VR-only games are left out** (**Leave out VR-only games**, on by default): Steam's own "VR only" flag, elsewhere a title with "VR" as a word. BFI strobes a monitor or TV, so a headset game can't use it; games with an optional VR mode stay in the list. The scan result says how many were left out.
- **[Manager] [Vulkan] Vulkan layer for all users.** Windows' Vulkan loader ignores per-user layers in programs run as administrator, so with User Account Control turned off, or Steam or the game set to run as administrator, the layer never loaded (no `BFIPresenterVK.log`, DOOM: The Dark Ages and DOOM Eternal in a user's report). The Manager's **All users** button registers it machine-wide (with an administrator prompt), and it warns when it sees those settings; run as administrator, it does that by itself. `install_vulkan_layer.bat` run as administrator registers it for all users too, and `uninstall_vulkan_layer.bat` removes both. The Manager also warns, with **Fix order**, when ReShade's Vulkan layer is listed after BFI Presenter's.
- **[Manager] Connecting a drive rescans.** An external disk with a Steam library plugged in while the Manager was open wasn't picked up until **Rescan**; the Manager now rescans a few seconds after a drive is connected.
- **[Manager] Warning for online and anti-cheat games.** Games Steam lists as multiplayer or online (PvP, co-op, MMO) and games with Easy Anti-Cheat, BattlEye or another anti-cheat in their folder get a warning in their details, and installing BFI Presenter or ReShade in them for the first time asks first: ReShade with add-ons can count as cheating, and playing online with it can get an account banned, so installing is at your own discretion. **Leave these out** installs only in the other ticked games.
- **[Manager] Steam libraries on hover.** With more than one Steam library, hovering over "and N more libraries" under **Libraries...** lists their folders.
- **[Manager] Support on Ko-fi** button (top right), for anyone who wants to support BFI Presenter's development.

## [1.0.11] — 2026-10-16

- **[Vulkan] Exclusive fullscreen for the presenter's swap chain** (`VulkanExclusiveFullscreen`, on by default; overlay checkbox with its state). The presenter's own swap chain takes application-controlled exclusive fullscreen (`VK_EXT_full_screen_exclusive`); the game's window mode is unchanged, and a game's own exclusive-fullscreen choice is replaced on that swap chain only (the game never presents to it). Opening the RivaTuner OSD or alt-tabbing could move presentation into the desktop compositor for good: the display then handed the presenter's images back late and out of order, and the strobe flashed until the game restarted. Indiana Jones and the Great Circle now stays steady, also after alt-tab. Applies at the next game start.
- **[Vulkan] Automatic presentation recovery** (`VulkanAutoRecover`, on by default; Ctrl+Shift+O by hand). A window briefly covering the game (a launcher's splash screen) or the ReShade menu can still leave Windows in that slower mode after it's gone. When the display hands frames back late for 3 seconds, the game is asked to rebuild its swap chain, which brings the strobe back in step: a blink in most games, a few seconds in heavy ones, at most every 20 seconds. The log says when, and lists the windows over the game at that moment. Restarting exclusive fullscreen alone didn't help, so it isn't tried.
- **[Docs]** Settings guide and Vulkan README: both keys, Ctrl+Shift+O, and a tip to change settings in `BFIPresenter.ini` rather than the ReShade menu while playing a Vulkan game.

## [1.0.10] — 2026-10-16 (Manager 1.3.3)

- **[DX] [Vulkan] Automatic frames ahead goes back to 2 on scattered hiccups.** It stepped up only after 3 seconds in a row with uneven strobe cycles, so a game that missed a cycle every few seconds stayed at 1 with a repeat-then-skip stutter (e.g. about 16 a minute at 1, none at 2). Now 6 uneven cycles within 30 seconds at 1 frame ahead (not counting loading pauses) also bring it back to 2; needed again within a minute of trying 1, it stays at 2.
- **[DX] [Vulkan] Just-in-time release switches itself off when it doesn't help at its limit.** At the Half / Quarter cap with game frames taking nearly the whole interval, it releases as early as the cap allows (that fixed Obduction). Where frames still miss their lit refresh that way (3 in 20 seconds), it now releases at the refresh as with the option off, until game frames have fitted the interval for 30 seconds, and for the rest of the session once that has happened twice (switching straight back on brought the repeats back within a second). The log says when.
- **[DX] Overlays that hook Present later no longer get into the presenter's presents.** With `ShowOverlays=0` the presenter calls DXGI's Present past any hook found when it starts, but a function that wasn't hooked yet was called as is, so a hook written later still ran: RivaTuner's OSD switches itself on in some games mid-session, drew on the presenter's frames and crashed Alan Wake 2. The presenter now always calls a copy of Present's first instructions, so hooks added later are skipped too.
- **[DX] No false "driver is ignoring VSync" error with frame generation.** It needs 2 seconds in a row now, and presents clearly above the display's refresh rate: DXGI's refresh count can lag for a second, and DLSS-G starting up in Control: Resonant got flagged at 120 presents/s on a 120 Hz display.
- **[DX] [Vulkan] [Shader] Rolling scan defaults: phosphor decay 0.2 (was 0), seam 0 (was 0.08).** Pixels in the seam's blended zone are lit in both bands' refreshes, so the seam blurred visibly in motion; phosphor decay hides the band edge without that. The seam is now a hard edge unless you set it, and only applies with decay 0. Existing `BFIPresenter.ini` files keep their values. The overlay's seam slider has a tooltip saying so.
- **[Tested games]** Replaced.
- **[Docs]** Settings guide: strobe-rate formula for any refresh rate and frame generation; "CRT displays" in the intro; the Gain tip assumes the ABL guard is set up.

## [1.0.9] — 2026-10-15 (Manager 1.3.2)

- **[DX] Show overlays** (`ShowOverlays`, Advanced section, off by default). The presenter's presents go through overlay hooks again, so the RivaTuner OSD and the Steam overlay draw on the strobed frames in 64-bit DirectX 12, 11 and 9 games. Ignored in 32-bit games (they crashed or still showed no overlay in testing) and OpenGL games (no effect). The move onto the presenter queue stays direct. Off by default because Steam's Present hook crashed Pragmata and Resident Evil 4 this way; it applies at the next game start, since overlays set themselves up on the first present they see. Keep RTSS's frame limiter off. Vulkan games already show overlays.
- **[DX] [Vulkan] LCD phase swap: 5 seconds by default** (was 30), counted from the end of each fade, so the strobe runs at full depth for the whole interval. An IPS user still saw image retention at 30 s; at 1 s it was almost gone, but with 0.8 s of fading per swap the strobe was then softened most of the time. Existing `BFIPresenter.ini` files keep their `LcdPhaseSwapSeconds`: set it to 5 by hand.
- **[Shader 1.0.9] LCD: prevent image retention**, the add-on's phase swap for the BFI shader (LCD category, off by default, 5 s).
- **[Shader] Fixed: the hitch guard's refresh drift never added up.** The state copy wrote the first state value into every slot, so the drift was reset each frame and only a single frame more than 0.6 refreshes off counted as a miss. Frame times are now summed as described, so a slow drift (a missed refresh hidden by jitter) pauses BFI too.
- **[DX] [Vulkan] Frame cap list:** Quarter refresh now reads "one game frame per two lit + dark pairs" instead of "30 fps at 120 Hz", which confused people on other refresh rates. The guide says "half / a quarter of the refresh rate".
- **[Docs]** Settings guide: diagrams for frames per cycle, the LCD phase swap, frame pacing and delay, as images in light and dark.
- **[Manager 1.3.2]** Carries the 1.0.9 shader.

## [1.0.8] — 2026-10-15

- **[DX] [Vulkan] LCD: prevent image retention** (`LcdPhaseSwap`, `LcdPhaseSwapSeconds`, off by default). An LCD drives each refresh with the opposite polarity of the one before; with an even number of frames per cycle every lit refresh got the same polarity, a DC bias that can leave temporary image retention on IPS/VA/TN panels after long sessions. On, every N seconds (30 by default, 1–300) the strobe fades over about 0.4 s to the steady average picture the hitch guard shows, repeats one refresh while every refresh looks the same, and fades back: the lit refreshes then sit on the other polarity. The fade keeps every cycle's light the same, so nothing flickers; motion is briefly a little softer. (A second dark refresh, then a single average-brightness refresh, were tried first and both flickered.) Not needed on OLED or with an odd number of frames per cycle.
- **[Docs]** README warning for LCD users; settings guide and DX reference entries.

## [1.0.7] — 2026-10-14 (Manager 1.3.1)

- **[DX] [Vulkan] Two new game frame caps for fast displays.**
  - **One game frame per strobe cycle**: the refresh rate ÷ Frames per cycle, for example 60 fps at 360 Hz with 6 frames, 90 fps at 360 Hz with 4, or 80 fps at 240 Hz with 3. Each game frame gets exactly one lit refresh, as Half refresh does with 2 frames at 120 Hz.
  - **Custom**: a new game frame every `CapDivisor` refreshes (1–8).
  - Both are counted against the presenter's refreshes like the other caps, so they stay in step with the strobe. Just-in-time release works with them whenever the interval is a whole number of strobe cycles.
  - The overlay shows the cap's frame rate, and warns when the interval doesn't fit the cycle (some game frames would start on a dark refresh).
  - Frame-rate limiters that only target an fps value (made for VRR) can't do this: at a rate that isn't the refresh ÷ a whole number, game frames drift across lit and dark refreshes.
- **[Docs]** README: Special K's SDR-to-HDR doesn't work with the presenter.
- **[Manager 1.3.1] Graphics API detection fixes.**
  - **The Witcher 3 (GOG) is no longer shown as OpenGL.** Its executable links `opengl32.dll` and loads Direct3D at run time. When OpenGL is the only API found, the exe is now also checked for the Direct3D 11/12 DLL and entry-point names and for a `dx12` / `dx11` folder (`bin\x64_dx12`).
  - **PCGamingWiki lookups for store titles with an edition name** (GOG's "The Witcher 3: Wild Hunt - Game of the Year Edition") also try the name without it.
  - **When several wiki pages list the same Steam AppID**, the page named like the game is used.
  - **"unknown" or "n/a" in a wiki API field** no longer counts as supported.
  - **An error or rate-limit answer from the wiki** is no longer recorded as "not on the wiki" for a week.

## [1.0.6] — 2026-10-14 (Manager 1.3.0)

- **[DX]** No changes apart from the version number.
- **[Docs]** README: "No warranty — use at your own risk" and a list of everything BFI Presenter and the manager change on a PC.
- **[Tested games]** PT-PC.
- **[Manager] ReShade for Vulkan games:** a **Turn on / Turn off** button in the game's ReShade row switches ReShade's own Vulkan layer on for the game by writing the `ReShade.ini` next to the exe that the layer loads on, so the BFI Presenter (Vulkan) tab is there in the game. It also tries to add the game to ReShade's setup list (`ReShadeApps.ini`), which usually needs administrator rights; without it ReShade still works, only ReShade's setup won't offer Uninstall for the game. The install question offers it for Vulkan games when ReShade's Vulkan layer is installed (skipped for games the tested list runs without ReShade). Before, "Install ReShade" put the DirectX ReShade into Vulkan games.
- **[Vulkan] `BFIPresenter.ini` is reloaded when it changes** while the game runs (checked once a second), so without ReShade a setting can be edited in the ini and seen at once, without Ctrl+Shift+R or a restart.
- **[Manager] Vulkan games that ship SDL are no longer taken for DirectX games** (PT-PC). SDL's DLL names every renderer it could use, so it is now left out of the API scan, and an executable that can only load Vulkan goes to the Vulkan layer even when a wiki lists Direct3D too. Before, such a game got ReShade as `dxgi.dll` and the DX add-on, and crashed.
- **[Manager] Warning for Vulkan games with a DirectX ReShade or the DX add-on in their folder**, with what to remove.

## Manager 1.2.0 — 2026-10-13

- **[Manager] Batch actions no longer freeze the window.** Update outdated, Install / update and Remove for ticked games, and installing ReShade in many games now run a few games per frame with a progress dialog (game n of N, the current game, a Stop button) instead of blocking until the last game is done.
- **[Manager] Readable, adjustable game list.** Columns keep their own width (drag a header border), can be reordered and hidden (right-click a header), and the list scrolls sideways instead of squeezing the headers; widths, order and sort are remembered (`manager_ui.ini`). A splitter between the list and the game details can be dragged to give either side more room, and is remembered too.
- **[Manager] No phantom OpenGL in the API column.** Engines link OpenGL next to Direct3D without shipping it on Windows (Unreal: Jusant, ABZÛ, Ashen, Blair Witch). When the executable also uses Direct3D, OpenGL is no longer listed for it; it still is when it is the only renderer (Doom 3 BFG, Heretic II) or when PCGamingWiki lists it.
- **[Manager] Fewer games with an unknown API.** The renderer is also looked for in DLLs in the usual sub-folders (x86, x64, lib, bin), in HashLink `.hdll` modules (Dead Cells) and, when no DLL imports a graphics API, in their strings (Quake II-style `ref_gl.dll`: Heretic II). FNA games show Direct3D 11 with a note to use `--graphics D3D11`; XNA games show Direct3D 9 with a note that ReShade doesn't load there.
- **[Manager] AnyCPU .NET games run 64-bit:** a PE32 .NET assembly without the 32-bit flags (FNA games) is shown and installed as 64-bit.

## [1.0.5] — 2026-10-13

- **[DX] BFI shader** (`BFIPresenter_Shader.fx`, in the DX zip): the presenter's strobe as a ReShade effect, clocked by the game's own frames (one game frame per sub-frame): BFI with highlight roll-off, Variable MPRT, sine and inverted cycles, rolling scan with phosphor decay and the ABL guard, output format from ReShade. A hitch guard sums each frame's time minus one refresh; a missed refresh, a game faster than the display or an average off the refresh rate shows the strobe's average brightness for 500 ms instead of a flash. Only for games that hold a rock-steady 120 fps and whose engine stutters with the presenter (Moons of Madness); everywhere else the add-on is better.
- **[Manager] 1.1.0: Install as → BFI shader.** Copies the shader into ReShade's shader folder (from `ReShade.ini`), turns it on as the last effect in the active preset and removes the add-on; installing the add-on removes the shader again (both backed up, Undo works). Suggested for games the tested list recommends it for.
- **[Manager] 1.1.0:** the app carries the shader itself, so the shader route also works with releases that don't include it. Older Unity games (engine inside the exe, `<exe>_Data\Managed`) are detected as Direct3D 11, not OpenGL (Ori and the Blind Forest: Definitive Edition).
- **[DX] [Vulkan]** No other changes apart from the version number.

## Manager 1.0.2 — 2026-10-13

- **[Manager] Check GitHub ignored release tags written `v.1.0.4`:** it read them as 0.1.0.4, older than the release already downloaded, and kept using that. Tags with any prefix (`v1.0.4`, `v.1.0.4`) are now read correctly.

## [1.0.4] — 2026-10-13

- **[DX] `BFIPresenter.ini` is read, and on the first start created, as soon as the add-on loads, in every game.** Direct3D 9 and OpenGL games never loaded it before: the file wasn't written until you pressed Save in the overlay, and an existing ini was only read after Reload ini or Ctrl+Shift+R (DOOM 3 BFG).
- **[DX] OpenGL: warning when the presenter's own presents block.** When an OpenGL game's presenter runs well below the refresh rate because its presents block (DOOM 3 BFG ran at about 30 fps, Need for Speed: Porsche Unleashed at 20–46 ms per present), the overlay and the log say to set *Vulkan/OpenGL present method* to *Prefer layered on DXGI swapchain* in the game's NVIDIA profile.
- **[Vulkan] No changes apart from the version number.** The layer runs without ReShade: settings in `BFIPresenter.ini`, Ctrl+Shift+R reloads it, Ctrl+Shift+B / M / S toggle BFI, the method and rolling scan (DOOM Eternal, which doesn't start with ReShade, runs this way).
- **[Manager] 1.0.1:** sets that NVIDIA setting for OpenGL games when installing (a tick in the install question, on by default) and shows it in the game's NVIDIA section (*OpenGL present*). The ini checkbox next to Remove is now labelled "Remove deletes the ini too": it was never an install option.

## [1.0.3] — 2026-10

First public release of this round of changes. (1.0.2 was used only for test builds, so installs from those report 1.0.2 and update tools see 1.0.3 as newer.)

- **[DX] [Vulkan] BFI Presenter Manager** (`BFIPresenterManager.exe`, a separate download): finds games in Steam, Epic, GOG, Xbox and other folders, works out what each needs (32/64-bit add-on or Vulkan layer), installs, updates or removes BFI Presenter with backups and undo, installs or changes ReShade, and sets G-SYNC and Vertical Sync in each game's NVIDIA profile. The PowerShell Find/Update scripts are no longer in the release zips (they stay in the repository).


- **[DX] Direct3D 9 games.** The add-on now manages Direct3D 9 games (32- and 64-bit) through the same presenter as DX11 games. It asks ReShade (6.8 or newer) to create the game's device as Direct3D 9Ex, the only kind that can share its frames. Each finished frame (ReShade's effects applied) is copied into a texture shared with the add-on's own D3D11 device, then into the presenter's staging ring, and shown with the strobe through a window laid over the game's. The game's own Present is skipped. Tested: Alan Wake and Lara Croft and the Guardian of Light (both 32-bit).
  - The game stays windowed (borderless at full size). Direct3D 9Ex can't take an exclusive-fullscreen device the way older games ask for one, and the presenter needs a window anyway.
  - D3DX (`d3dx9_NN.dll`, used by most DX9 games to load textures) refuses managed-pool textures once it sees a 9Ex device. The add-on hides 9Ex from D3DX only; ReShade already handles managed textures on 9Ex.
  - Direct3D 9 has no shared fences, so the game's thread waits on the CPU for each frame's copy (about 0.5–1.5 ms at 4K in Alan Wake).
  - The Direct3D 9 runtime puts its own Present back into the device's vtable after the add-on hooks it; the hook is checked and restored before every Present.
  - `DX9Support=0` leaves DX9 games alone. `DX9Ex=0` keeps a plain Direct3D 9 device (windowed, no BFI), and `DX9Diag=1` logs failing D3D9/D3DX calls for troubleshooting.
- **[DX] OpenGL games (NVIDIA).** At ReShade's present event (after its effects and overlay), each finished OpenGL frame is copied into a Direct3D 11 texture shared through NVIDIA's `WGL_NV_DX_interop2` and shown by the same presenter as DX11 and DX9 games. The game's own SwapBuffers still runs, with its swap interval set to 0 so it doesn't wait for vblank (`OpenGLSwapInterval0=0` keeps the game's interval). `OpenGLSupport=0` leaves OpenGL games alone. Tested: Legacy of Kain: Soul Reaver 1 & 2 Remastered (with DLSS 5), Heretic II and Need for Speed: Porsche Unleashed (both 32-bit). Old exchange-swap OpenGL games (Porsche Unleashed) need the NVIDIA profile setting *Vulkan/OpenGL present method: Prefer layered on DXGI swapchain*, else the presenter's presents block for 20–46 ms.
- **[DX] Borderless fullscreen instead of a window** (`BorderlessFullscreen=1`, the default). Where the add-on holds off exclusive fullscreen (DX11 games asking for it, DX9 games on 9Ex), the game's window is made borderless and sized to its monitor, and put back when the game leaves fullscreen. Clive Barker's Undying (through dgVoodoo) stayed in a small window before.
- **[DX] [Vulkan] Smooth pacing no longer skips a frame to catch up after a hitch** (`SmoothCatchUp=0`, new default). After a late game frame, Smooth used to drop a frame once two finished frames had waited for three cycles, to get back to the lowest latency; in games whose frames finish close to the lit refresh that meant a repeat and then a skip about once a second (Thief, The Midnight Walk). Now it stays one frame behind (about one cycle, \~17 ms at Half refresh, more latency) and shows every frame once, in order: none of those repeats or skips at 60 fps. The overlay checkbox "Smooth: catch up after a hitch" (`SmoothCatchUp=1`) brings the old behaviour back. The game frame cap tooltip now says to use the Refresh cap with frame generation.
- **[DX] `DX11GamePresent=1`: the game's own swap chain presents too** (Wreckfest). Normally the game's DX11 swap chain never presents, because the presenter shows its frames. In Wreckfest that made the game's GPU frames slower and slower (14 ms to over 100 ms within a minute, down to 5 fps, the GPU "busy" at 70 W), most likely because the driver's per-frame bookkeeping waits for the game's Present. With the setting, each game frame is also presented to the game's own window, under the presenter's, with sync interval 0 and straight to DXGI, past the overlay hooks (with Steam's overlay seeing those presents the game crashed). Off by default; turn it on for games that slow down like this.
- **[DX] [Vulkan] `Update-BFIPresenter.ps1` keeps what it replaces and can undo an update.** Each replaced add-on or Vulkan-layer file is kept in `BFIPresenter_backups` next to the script (one copy per build) and logged with its old and new version in `BFIPresenter_update_log.csv`. `-Revert` puts back the files the last update replaced; run it again to step back one more update. Find and Update also handle `BFIPresenter.addon32`.
- **[DX] 32-bit games: `BFIPresenter.addon32`.** A 32-bit build of the DX add-on, for 32-bit Direct3D 11 games with the 32-bit ReShade (tested: Twelve Minutes, BAJA: Edge of Control HD, Burnout Paradise Remastered with the Luma HDR add-on, Dead Cells). The crash logger and watchdog walk 32-bit stacks; calls past other hooks relocate 32-bit code and read 32-bit DLLs' original vtables; per-thread flags use Windows' own TLS. For 32-bit DX11 games this is the route to use: DXVK + the 32-bit Vulkan layer flickered in Twelve Minutes and Alan Wake (known limit, see the Vulkan README).
- **[DX] Vulkan and Direct3D 10 games no longer crash when the add-on is in their folder** (first seen in Heretic II, OpenGL). The probe-swap-chain check (also new in this release) read the game's native swap-chain handle as a DXGI swap chain before checking the API; the add-on now steps aside for anything but Direct3D 12, 11, 9 and OpenGL and says why in the overlay.
- **[DX] `DX11Support=0` works again for the first swap chain.** The setting was checked before the ini was read, so the first DX11 swap chain of a session was always managed.
- **[DX] NVIDIA Smooth Motion: the DX11 path stays off while it is active.** Smooth Motion (driver frame generation) presents through its own swap chain; with the DX11 presenter on top, Blasphemous closed and relaunched itself in a loop ("Another instance is already running"). The overlay and `ReShade.log` say so; turn Smooth Motion off for the game in the NVIDIA app. It adds nothing to 2-frame BFI, which shows 60 images a second at 120 Hz. `AllowSmoothMotion=1` in the ini manages the game anyway.
- **[DX] Tiny probe swap chains are ignored** (Guacamelee 2 with Special K). Overlays and injectors create a throw-away 2×2 swap chain to find DXGI's functions; the add-on took that one, left the game's real swap chain unmanaged, and the game crashed when the probe went away. Swap chains under 64×64 are now skipped; one that is later resized to a real size is taken then.
- **[DX] Epic Online Services overlay is detected.** `EOSOVH-Win64-Shipping.dll`, which games using EOS load from a shared Epic folder (also on Steam, without the Epic launcher), hooks Direct3D 12 and crashed the DX11 presenter in Silt. `ReShade.log` now lists it among the other Present hooks and names its full path. The DX11 path stays off while it is loaded, so the game runs without BFI instead of crashing; rename the file to use BFI (`AllowEosOverlay=1` manages the game anyway).
- **[DX] No more hang or crash when a DX11 game leaves exclusive fullscreen and recreates its swap chain** (The Rogue Prince of Persia). Stopping the presenter waited on the game's window thread while the presenter's Present could need that same thread. It now serves the window's messages while it waits. If the presenter still doesn't stop within 5 s, BFI switches off for the rest of the session and the game continues on its own frames; nothing the stuck presenter uses is freed (freeing it crashed the game). Use borderless fullscreen in this game.
- **[DX] [Vulkan] BFI off (Ctrl+Shift+B or the checkbox) now shows every game frame.** The presenter kept the strobe's cycle with BFI off: at the Refresh cap a 120 fps game had every second frame dropped and each shown twice (60 Hz motion), and a CRT shader's own BFI flickered wildly on top of it (Twelve Minutes).
- **[DX] Watchdog: "the game's window is not responding".** When Windows would call the game hung (no window messages for 5 s), `ReShade.log` gets the call stacks of the game's window thread, the presenter's window thread (DX11) and the game's present thread, to show where it is stuck.
- **[Vulkan] Games run through DXVK no longer freeze or crash when BFI starts** (Twelve Minutes, 32-bit). The presenter waited for vblank through DXGI, and in a DXVK game the process's `dxgi.dll` is DXVK's: its vblank wait is only an estimate, and creating its factory started another Vulkan instance and device from inside the presenter thread. The layer now waits on the kernel's vblank event directly and doesn't use DXGI at all. It also signals the present fences DXVK 3 attaches to each present (swapchain maintenance1); left unsignalled, DXVK waited on them for good and the game froze. And SDR games under DXVK are no longer presented as HDR10 (`SdrToHdr` is skipped there): an HDR10 swap chain makes the NVIDIA driver present through DXGI and D3D11, which in a DXVK game are DXVK's own DLLs, and the presenter's first present never returned. A new swap chain the game creates while the previous one still holds the window (no `oldSwapchain`) now retires that one instead of failing over and over (switching display modes in Twelve Minutes).

## [1.0.1] — 2026-10

- **[DX] Unity (Mono) games no longer hang or quit while loading** (Blasphemous). The crash logger ran before every other exception handler and walked the stack of each first-seen access violation. Mono raises those on purpose, and asking Windows to unwind its JIT-compiled code can deadlock inside Mono. The logger now runs after the game's own handlers (exceptions the game handles never reach it) and stops a stack walk at JIT code. The watchdog's stack dumps stop there too.
- **[DX] `CrashLog=0`** in `BFIPresenter.ini` turns the crash logger off completely.
- **[Vulkan]** No changes.

## [1.0.0] — 2026-10

First public release.

- **[DX] [Vulkan]** One repository and one version number for both parts. Each release ships `BFIPresenter-DX-v<version>.zip` and `BFIPresenter-Vulkan-v<version>.zip`.
- **[DX] [Vulkan]** Functionally the same as DX v0.82 and Vulkan v0.8.2.
- **[DX] [Vulkan]** One shared `BFIPresenter.example.ini` with every key, including the DX-only and Vulkan-only sections.
- **[Vulkan]** The version is stored as `BFI Presenter (Vulkan layer) v<version>` in the DLL, the log and the overlay.
- **[DX] [Vulkan]** `Find-BFIPresenter.ps1` and `Update-BFIPresenter.ps1` read both the old and the new version formats, so 0.x installs are still recognised and compared correctly.

## History before 1.0.0

### DX add-on (v0.2–v0.82)

#### DX v0.82

- **Overlay reorganised into sections.** No settings changed.
    - **Top:** version, status line, BFI on/off. Below them, warnings appear only when something needs attention (VRR, frame limiter, VSync override, missed refreshes, hitch guard, game below the cap, uneven frames).
    - **Strobe:** method, frames per cycle, gain, dark floor, roll-off, sine/invert, rolling scan with phosphor decay / seam.
    - **Brightness and output:** output format, display peak, ABL guard.
    - **Frame pacing and latency:** frame cap, pacing mode, just-in-time release (Half/Quarter), Later release (Refresh), margin and status, frames ahead.
    - **Status:** fps, refreshes, frame age, uneven cycles, late refreshes, presenter and queue priority.
    - **Advanced (collapsed):** Wait for vblank, queue ahead, presenter buffers, own queue, hitch guard, low-level counters.
    - **Bottom:** timing log, Save / Reload.
- The "Queue one refresh ahead" tooltip was attached to the hitch guard slider; fixed. Tooltips for the cap and pacing mode now say which combination suits which game.

#### DX v0.81

- ReShade.log now says why the realtime privilege could not be enabled: whether the game process is elevated, and the Windows error. Steam and other launchers restart the game without administrator rights even when its .exe is run as administrator.

#### DX v0.80

- **Global realtime presenter queue when the game runs as administrator.**
    - A global realtime GPU queue needs Windows' "increase scheduling priority" privilege to be enabled, not just held. An administrator's process holds it disabled, so the queue fell back to "high" even when run as administrator.
    - The add-on now enables it before creating the queue, and logs whether that worked.
    - Realtime priority may let the presenter's small per-refresh draw run sooner when the game keeps the GPU busy for a long stretch. These stretches caused ~30 ms stalls and a held refresh, a flash, in God of War Ragnarök with DLSS 5. It cannot help if the game's GPU work can't be interrupted at all.

#### DX v0.79

- **Smooth no longer costs frame rate at the Refresh cap.** Smooth released the game's frame-latency slots only when the presenter took a frame at a lit refresh (60 times a second). A game that can't hold 120 then waited for slots instead of rendering: God of War Ragnarök fell from ~100 fps in Lowest latency to ~73 fps in Smooth, same scene, same GPU load. With any frame cap on, slots are now released when the frame is handed over (as in Lowest latency), and the cap does the pacing. Smooth still differs in which frame each lit refresh shows. Smooth with the cap off keeps releasing at the pick.

#### DX v0.78

- **"Game frame rate does not match the strobe" warning fixed.**
    - It counted every game frame that wasn't lit as "never shown". At the Refresh cap at 120 fps with 2-frame BFI, every other frame is never lit by design, so the warning was on permanently (Hades 2 at a steady 120).
    - Strobe cycles are now counted as uneven only when their step differs from the expected one: 2 frames at 120 fps / Refresh cap, 1 at Half, and at Quarter only skips (its 0/1 alternation is normal).
    - The warning shows only when that persists (3+ per second). It says either that the game is below the cap's frame rate, or that frames reach the strobe unevenly.
    - The status line now reads "Uneven strobe cycles: N/s (a frame repeated / frames skipped)".
- **Automatic frames ahead uses the same count.** At the Quarter cap the normal every-other-cycle repeat used to push it to 2 frames ahead and keep it there (Obduction).

#### DX v0.77

- **Fixed brief flashes when the driver stalls the game's frame copy.**
    - The game's Present held the staging lock while submitting its frame copy to the GPU.
    - When the driver blocked that submission (Obduction: 48-68 ms, likely streaming), the presenter waited on the lock to pick a frame. It missed 6-8 refreshes, and the panel held the last one: a dark or bright flash.
    - The lock now only covers marking the slot as being rewritten and publishing the finished frame. The presenter keeps strobing through such stalls, so the game hitches but the screen no longer flashes.
- Obduction, Half cap with just-in-time release (v0.76): Smooth had 19 repeats and 19 skips in ~7000 lit refreshes (0.3%, down from 1.5%). Frames were 15 ms old when shown, down from 20 ms.

#### DX v0.76

- **Just-in-time release no longer falls back at Half / Quarter.** When a game's frame time plus margin came within 1 ms of the cap interval (Obduction in heavy scenes), v0.75 paused and went back to releasing one refresh before the lit refresh. That gave frames only ~8 ms and brought the repeat-then-skip judder back. Now every frame still targets a lit refresh and is released as early as the cap allows (1 ms after the previous lit refresh). The overlay shows "at its limit". At the Refresh cap, the limit is still the normal release at the vblank.
- **The margin recovers.** It narrows after 5 clean seconds also while at the limit (before, a margin widened in a heavy scene stayed wide and kept it paused). It is capped at 3 ms over the base.

#### DX v0.75

- **Just-in-time release at the Half and Quarter caps (`CapJustInTime=1`, on by default, both pacing modes).**
    - **The problem (Obduction):** since v0.69 the cap released the game one refresh before the lit refresh. Obduction needs ~4.3 ms CPU plus GPU time, so its frames finished right at the pick. Some made it and most were shown a cycle later. That gave repeat-then-skip pairs at Half (14% of lit refreshes with Lowest latency) and frames held 1 then 3 cycles at Quarter.
    - **The fix:** each frame now targets a lit refresh (Half: every lit, Quarter: every other lit). It is released at that refresh's vblank minus its measured build time (95th percentile) and the margin.
    - This uses the same measurement and adaptive margin as Later release: wider after misses, paused (old behaviour) when build time + margin comes within 1 ms of the cap interval.
    - Frames land on the same lit refresh every time. Light games are released later than before, so their frames are fresher; heavy games earlier, so they stop missing.
- The Later release status and margin are shared and now labelled "Just-in-time release". Refresh-cap Later release still needs its own checkbox (off by default).

#### DX v0.74

- **Rolling scan phosphor decay (`RollingPhosphorDecay`, overlay slider under Rolling scan; 0 = off).**
    - Works like the Blur Busters CRT beam simulator. The simulated beam sweeps the screen once per strobe cycle, and each row lights when the beam passes it, then fades with this time constant (in sub-frames).
    - Each refresh shows the strobe profile smeared by that fade. The band edge moves with the beam and fades out instead of switching, so there is no seam line.
    - Every pixel still gets exactly one cycle's light, so brightness and the ABL guard are unchanged.
    - Longer decay looks smoother with less visible flicker, at the cost of a little motion clarity. With decay above 0 the seam setting is hidden and unused.

#### DX v0.73

- **Later release (`LaterRelease=1` or the overlay checkbox; off by default).** Applies with Lowest latency + Refresh cap and Wait for vblank on.
    - Before, the frame cap released the game at the vblank, a full refresh before the pick that shows its frame. A light game finished its frame ~1 ms later, then waited ~7 ms with it ready. Its input was read 7 ms earlier than needed.
    - The release is now held until *pick vblank − build time − margin*.
    - Build time is measured per frame, from release to the copy finishing on the GPU (95th percentile of the last 128 frames).
    - The margin starts at `LaterReleaseMarginMs` (1.5 ms). It widens by 1 ms in any second where 2+ frames miss their refresh, and narrows by 0.5 ms after 5 clean seconds.
    - When build time + margin comes within 1 ms of a refresh, it pauses (release at the vblank as before). It resumes after 3 seconds with room again.
    - Overlay and log (`lr_state`, `lr_lead_ms`, `lr_est_ms`, `lr_margin_ms`) show the state, build time and margin.
- **Late pick removed.** It gave no measurable gain in a fast non-FG game (release→display 16.7 ms on and off) and slightly more uneven picks. `LatePick` / `LatePickMarginMs` in old ini files are ignored.

#### DX v0.72

- **The add-on shows its version**, at the top of the overlay tab and in ReShade.log ("BFI Presenter: v0.72 loaded from ..."). This makes it easy to confirm which build a game is actually loading.

#### DX v0.71

- **Late pick (experimental, `LatePick=1` or the overlay checkbox).**
  - **What it changes.** Normally the presenter picks a game frame, draws the strobe pass and presents right after a vblank. That refresh is shown at the *next* vblank, so the frame is picked about 8 ms before it appears. With late pick, the presenter sleeps until about 2 ms before the vblank and does all of that then. The refresh still makes the same vblank, and the frame it shows is up to about 6 ms fresher.
  - **Where it helps.** The gain is largest with Lowest latency at 120 fps in games with spare GPU headroom. In games that need the whole refresh to render a frame, it picks the same frame as before (no gain, no loss).
  - **It checks itself.**
    - For the first second it records how many presents are normally still waiting at each vblank. Once active, if that number rises (presents missing the vblank or the compositor's deadline) or refreshes are missed outside hitches, it widens its margin by 1 ms.
    - Beyond 6 ms it switches itself off and picks at the vblank as before.
    - It narrows back towards `LatePickMarginMs` after 5 clean seconds.
    - The overlay shows its state and the margin in use. The timing log has four new columns: `late_state`, `late_sleep_ms`, `late_margin_ms` and `pending_at_vblank`.
  - **Interplay with v0.66.** The short wait for a frame that's about to finish is limited to 1 ms while late pick is active.

#### DX v0.70

- **Smooth pacing no longer sits a cycle behind for good.** When two finished frames kept waiting cycle after cycle, Smooth was meant to catch up by dropping one. Instead it kept picking the older of the two again. With the Half cap that left frames 21 ms old when shown, against 5 ms with Lowest latency (The Midnight Walk, v0.69). After three such cycles it now shows the newer frame.
- v0.69 confirmed: with Half cap + Lowest latency, frames are now 5 ms old when shown (13 ms before), and with the Refresh cap only 2–5% of cycles are uneven.

#### DX v0.69

- **The Half/Quarter cap now releases the game one refresh before the lit refresh.** Before, the release could fall on the vblank of the lit refresh itself. The frame then missed that pick and was shown a whole cycle later: in The Midnight Walk, 13 ms old with Lowest latency and 30 ms with Smooth, which also kept the late frame in reserve. The frame now has a full refresh (8.3 ms) to finish before it is shown, so it should be about 4–6 ms old in both modes.
  - This only applies when the game runs one frame per strobe cycle (Half cap at 2 frames per cycle, Quarter at 4) and arrives on time. A game that's running late is never held back for it.

#### DX v0.68

- **Half cap + Smooth is about one strobe cycle (~15 ms) more responsive.**
  - In games that use a frame-latency waitable, Smooth mode gave the game its next slot when the strobe took a frame. Each new frame therefore started just after a lit refresh, missed it, and waited a whole extra cycle. In The Midnight Walk, frames were 21 ms old when shown with Half + Smooth, against 6 ms with Half + Lowest latency.
  - With a Half or Quarter cap the cap already paces the game, so the slot now comes back as soon as the frame is handed over, as in Lowest latency.
- **Fewer uneven steps in every mode.** v0.66's short wait for a frame that's about to finish now also covers the Half cap, where about 6% of cycles repeated a frame and then skipped one. It also applies in Smooth mode.
- **Correction to v0.67:** the game log's `time_ms` is when the game *calls* Present, so its 15–18 ms spread was the game's own work varying, not uneven releases. The releases were already even to about 0.1 ms. v0.67's change (releasing at the vblank) is still slightly tighter, but it wasn't the cause of the judder.

#### DX v0.67

- **Evenly timed frames with the frame cap.** The cap used to release the game each time the presenter's own Present returned. How long that took varied (picking, recording and submitting a refresh: 0.2–3 ms), so each release moved a little.
  - The game timed its animation to those uneven gaps. In The Midnight Walk's log, frames came 15–18 ms apart at a steady 60 fps, and 6–10 ms apart at 120. Objects then moved in uneven steps, which BFI makes plainly visible as judder in every pacing mode.
  - The game is now released at the vblank itself, so its frames start exactly one or two refreshes apart.

#### DX v0.66

- **Lowest latency pacing judders far less when the game runs faster than the strobe** (for example 120 fps on a 60 Hz strobe).
  - At each lit refresh the presenter takes the newest finished frame, normally two ahead of the last one.
  - When a frame finished a moment after that, it took one ahead and then three, giving uneven 8 and 25 ms steps that judder under BFI. ABZU and The Midnight Walk showed this in up to 40% of cycles.
  - If the expected frame has already been submitted, the presenter now waits up to 3 ms for it. The refresh is still drawn well before its vblank, so no refreshes are missed. The worst case adds 3 ms of latency on the cycles where the game is late.
  - Smooth pacing and the Half cap are unchanged. Half cap + Smooth remains the steadiest choice.

#### DX v0.65

- **Fixed: v0.64 didn't load in Unreal Engine games (Grip).**
  - ReShade unloads and reloads add-ons with every Direct3D device a game creates and destroys, and Unreal makes several short-lived ones at startup.
  - v0.64 unregistered itself on the first unload but, being pinned in memory, never registered again. ReShade then reported "No add-on was registered" and dropped it.
  - The add-on now registers again through ReShade's `AddonInit` call each time it is reloaded.

#### DX v0.64

- **Lowest latency pacing lets the game run above 60 fps again** in games that use a frame-latency waitable (Unity games such as Prince of Persia: The Lost Crown, and many DX11/DX12 games).
  - The game is allowed a fixed number of frames in flight, and each frame's slot used to come back only when the presenter took a new frame, 60 times a second.
  - With a frame still on the GPU at each of those moments, only one slot came back per strobe cycle, so the game was held at 60 fps whatever the setting.
  - In Lowest latency mode the slot now comes back as soon as the frame has been handed over, so the game runs at its own rate, up to the frame cap. Smooth mode still paces the game to the strobe (60 fps at 120 Hz), as intended.
- **No more "Add-on BFI Presenter was not unregistered!" warning** when the game closes. The add-on now unregisters through ReShade's `AddonUninit` call. (This broke loading in Unreal Engine games; fixed in v0.65.)

#### DX v0.63

- **The ABL guard no longer relaxes with rolling scan on.** Tested on the A95L: with rolling scan on and the guard off, the TV's own ABL still dimmed the brightest areas. Its limiter doesn't go by each refresh's average, so lighting only half the screen per refresh doesn't spare it. The guard now measures the same way with rolling scan on or off.
- **Rolling scan is meant for 240 Hz and faster displays.** At 120 Hz it can only alternate two halves with a fixed seam. That reduces flicker in peripheral vision, but the seam band has no BFI. At 240 Hz (Frames 4, Quarter cap) it rolls through four bands; Sine BFI on top gives each band a soft phosphor-like fade. Keep `RollingSeam` small there (0.02–0.04).
- **Missed refreshes are judged at the display's own refresh rate** instead of an assumed 120 Hz, so the hitch guard and the late-refresh count work on 144/240 Hz displays.

#### DX v0.62

- **Rolling scan (`RollingScan=1`, or Ctrl+Shift+S to toggle).** The screen is split into one horizontal band per sub-frame (two at 120 Hz with a 60 fps strobe). The bands are lit in turn from the top down, like a CRT beam.
  - **Less visible flicker.** Every pixel still flashes at 60 Hz, but some part of the screen is always lit, so the whole-screen pulsing that peripheral vision picks up is gone.
  - **Works with both methods.** With Variable MPRT, the brightness budget applies per pixel as before; rolling only changes *when* each band gets its light, not how much.
  - **The seam.** `RollingSeam` (default 0.08 of the screen height) blends the two bands so there's no hard line. Pixels in the seam share their light between both refreshes, so they get less clarity. On a fast horizontal pan, the lower band is shown 8.3 ms after the upper one, which can show as a small step at the seam. A real CRT has the same delay, but spread evenly down the screen.
  - With more frames per cycle (Quarter cap, 4 frames), there are four bands and the scan rolls more smoothly.

#### DX v0.61

- **Fixed a game freeze after a resize in games that use a frame-latency waitable (No Rest for the Wicked).**
  - These games wait for a "go" signal before each frame, and the presenter gives that signal each time it takes a game frame.
  - When the game resized its swap chain, the presenter stopped and the frames it held were dropped, so their signals never came. The game then waited forever, and the presenter only restarts on the game's next frame.
  - Stopping the presenter now hands the game a full set of signals.
- **Two DX11 paths no longer swallow a signal:** a frame whose size doesn't match yet, and frames shown directly while the presenter is unavailable.
- **The watchdog now covers DX11 games.** If the game stays blocked on that signal for 2 seconds, it is released and the log says so, instead of the game freezing silently.

#### DX v0.60

- **GPU-heavy games no longer lose finished frames.** The ring of finished frames waiting for the strobe grew from 4 to 6.
  - In God of War with RenoDX DLSS 5 neural rendering, the GPU ran about three frames behind the game. With one slot on screen and three still being copied, the finished frame waiting for its strobe cycle was overwritten before it was shown.
  - The game rendered 37 fps but only about 11 reached the screen, which looked like a slideshow.
  - Every finished frame is now shown, at the cost of about 66 MB more video memory at 4K.
- **New log warning** when finished frames are replaced before they are shown, so this can be spotted directly.
- **Fixed a false VRR warning from v0.59** ("120.0 Hz instead of 124.3 Hz"). A second that counted a few extra refreshes after a stall became the reference. The display mode's refresh rate is now always the reference.

#### DX v0.59

- **New warning: a frame limiter is holding the presenter back.** If something hooked into the presenter's own swap chain caps it a little below the display's refresh rate, the log and overlay now say so within about 3 seconds. For example, RTSS at 118 fps in God of War with OptiScaler left the display at 120 Hz but let only 118 presents a second through. The strobe then slipped a refresh twice a second, which showed as a steady flicker. Set the RTSS frame limit to 0 for the game.
- **The VRR warning also compares against the display mode's refresh rate (120 Hz),** not only the fastest rate seen so far. G-SYNC holding the display below 120 Hz from the very start is now caught too.
- **No more bogus "presenter stuck for 771150 s" watchdog warning** when the presenter starts.

#### DX v0.58

- **DX11 mode writes the per-frame game log** (`BFIPresenter_game_*.csv`, as in DX12 games) when the timing log is on. It shows where the game's frame time goes: its own work, waiting for the GPU (frames ahead), or the frame cap.

#### DX v0.57

- **DX11 mode: the stack-overflow crash in God of War (2018) is fixed.** The presenter's own swap chain shares DXGI's swap-chain class with the game's, so its calls ran through the add-on's own hooks and then Steam's overlay hooks, which called back in. Setting the colour space recursed until the stack overflowed.
  - Every call the presenter makes on its own swap chain now goes straight to DXGI's code.
  - The DX11-only hooks (fullscreen state, colour space) go straight to DXGI when they are re-entered.
- **The presenter's DXGI and D3D12 entry points come from the system folder.** ReShade is often installed as `dxgi.dll` in the game folder, and v0.56 picked that one up instead of Windows' own.

#### DX v0.56

- **DX11 mode: the presenter's own D3D12 device, factory and swap chain are created past every hook.** In God of War (2018), ReShade, the RenoDX and DLSS add-ons, and NVIDIA's present layer had all latched onto the presenter's DX12 objects:
  - ReShade set up a second effect runtime on the presenter's swap chain.
  - The DX12 half of the add-on started managing that swap chain as if it were a game's.
  - The two halves then released the same swap chain, which crashed the game in NVIDIA's present layer (`NvPresent64.dll`).
- **Clean fallback.** A DX11 setup that fails now removes its hooks again, so the game runs normally.
- **The shared staging textures are created with a render-target flag.** DX11 refused the v0.55 ones. The log now names the step that fails.

#### DX v0.55

- **Direct3D 11 games.** The add-on now manages DX11 games as well, with the same strobe, pacing, guards, logs and settings window as in DX12 games. The game keeps its real DX11 device, so its own DLSS works, and so do the DLSS 5 DX11 bridge, ReShade and the CRT shader.
  - **How:** the game's own swap chain no longer presents. Each finished frame, ReShade's effects included, is copied into the add-on's staging ring, through textures and a fence shared with a D3D12 device the add-on creates.
  - The DX12 presenter shows these frames through its own swap chain, on a small window of its own laid over the game's window. That window passes mouse input through to the game and never takes focus.
- **Use borderless or windowed fullscreen in DX11 games.** If the game asks for exclusive fullscreen, the add-on keeps it windowed (the game is told it got fullscreen) and writes a note to `ReShade.log`.
- **HDR:** the presenter's swap chain follows the colour space the game sets (HDR10 or scRGB).
- **Install ReShade for DirectX 10/11 in DX11 games**, not for Vulkan. Remove DXVK's `d3d11.dll` / `dxgi.dll` from the game folder.
- `DX11Support=0` turns DX11 management off.
- **Not run yet:** this mode has not been tested in a game. God of War (2018) is the first test.

#### DX v0.54

- **Hitch guard no longer causes brightness flashes.** While paused, every refresh is now shown at the strobe's *average* brightness rather than as the full lit image. Pausing and resuming changes motion clarity only, not brightness. In Control (v0.53 log), each pause showed the plain image for at least a second, about 40 % brighter than the strobe at gain 0.70, and that was the flicker; 9 % of the session was spent paused.
- **Ordinary gameplay hitches keep strobing.** Pausing on "no new frame" now needs `HitchGuardLoadingMs` (new key, 1000 ms) instead of `HitchGuardStallMs` (150 ms; no longer read). Control's 190 ms hitches had triggered a pause each time. During a hitch the presenter keeps strobing the frozen frame cleanly, so there's nothing to hide. Missed refreshes (3 within half a second) still pause it, as during Oblivion's loading.

#### DX v0.53

- **Budget default is now 250 nits.** Testing on the A95L: God of War Ragnarök's brightest scene was clean at 300, South of Midnight's sky still flashed at 300 and was clean at 250. Your ini keeps whatever you set.
- **Slower, steadier release.** The ceiling still drops within a frame or two when a bright scene arrives, but now rises again only after the scene has stayed under budget for 1.5 s, and then gradually (about 2.5 s). In v0.52 the ceiling bounced between ~250 and ~1,000 nits several times a second during bright pans, and every bounce could trip the panel's own limiter.
- **The log and window show what the scene asks for.** New last timing-log column `raw_avg_nits`: the lit-refresh average with no ceiling at all. The window shows it next to the average after the ceiling and the ceiling in use.

#### DX v0.52

- **ABL guard measures the panel's workload.** One setting, `AblGuardBudgetNits` (450), replaces trigger level, area and cap: for every new frame the guard finds the highest lit-refresh ceiling at which the lit refresh — every 32×18 cell capped at that ceiling — averages no more than the budget. Area and brightness both count, so one value covers what needed different caps before: a near-white screen (God of War Ragnarök, ~90 % white) gets a ceiling around 500 nits, a sky over a third of the screen around 1,000, and small highlights keep the full 1,400. The window shows the lit-refresh average and the ceiling in use; the timing log's last two columns are `ceiling_nits` and `lit_avg_nits`. The v0.51 keys are no longer used.

#### DX v0.51

- **ABL guard: trigger level and cap are separate.** `AblGuardTriggerNits` (400) decides which parts of the screen count as bright — measured as 32×18 cell averages, so a bright sky's cells sit well below its brightest pixels — and `AblGuardCapNits` (700) is the lit-refresh ceiling while the guard is engaged. In South of Midnight one value had to serve both: at 700 the guard never engaged, at 400 it engaged but also capped at 400. Now it engages as reliably as at 400 and caps at 700.

#### DX v0.50

- **ABL guard reworked: it caps bright areas instead of lowering the overall boost.** The v0.49 log showed the average-brightness version working as designed (lit-refresh average up to ~430 nits, budget lowered to 0.63) yet the sky still darkened — while capping `DisplayPeakNits` at 700 had fixed it. The trigger is a large area of very bright lit refreshes, not the average. The guard now measures how much of the screen (32×18 cells) the lit refresh would push above `AblGuardCapNits` (700); while that exceeds `AblGuardArea` (5 %), the lit-refresh ceiling drops to the cap (energy above it spills into the dark refresh), and the full ceiling returns over about a second when the area passes. Scenes with small highlights keep the full 1400 nits. The window shows the share of the screen above the cap and the ceiling in use; the timing log has `ceiling_nits` and `hot_area_pct`. New ini keys `AblGuardCapNits` and `AblGuardArea` (the old `AblGuardNits` is no longer used).

#### DX v0.49

- ABL guard diagnostics: the timing log gains `gain_in_use` (the brightness budget actually applied) and `lit_apl_nits` (the measured lit-refresh average); `ReShade.log` notes the first measurement, or why the guard is unavailable.

#### DX v0.48

- **ABL guard** (HDR, on by default). OLED panels dim the whole picture when a refresh is too bright overall (automatic brightness limiting). With BFI the lit refresh carries the boost, so a large bright sky could push it over the panel's limit — in South of Midnight a darkening "layer" over the sky, and flicker as it engaged and released, only with a brightness budget above 0.5 (capping `DisplayPeakNits` at 700 avoided it, at the cost of every highlight). The presenter now measures each new frame's lit-refresh average brightness on the GPU (a 32×18 grid, read back without waiting) and, while it would exceed `AblGuardNits` (250), lowers the brightness budget for that scene — down quickly, back up over about a second, never below 0.5. Dark and mixed scenes keep the full boost and full highlights. The window shows the live lit-refresh average and the budget in use, for tuning the limit.

#### DX v0.47

- **Fixed: highlights clipping with RenoDX (and other HDR-upgrade mods) on Output Auto.** A 16-bit float swap chain is now always treated as HDR scRGB. With an SDR game upgraded to HDR by RenoDX, the reported colour space can stay sRGB, Auto took the image for SDR, and the strobe's SDR encode clipped everything above SDR white (South of Midnight: sky highlights clipping whenever the brightness budget was above 0.5). `ReShade.log` now notes the output type in use whenever it changes.

#### DX v0.46

- **Automatic frames ahead no longer switches back and forth.** If, after returning to 1, the game needs 2 again within a minute, it stays at 2 for the rest of the session (until the game resizes or recreates its swap chain). A game near the limit therefore settles after at most one retry instead of juddering every few seconds.

#### DX v0.45

- **Automatic frames ahead** (`AutoFramesAhead=1`, default): Max frames ahead 1 gives the least latency but stops the game's CPU and GPU work from overlapping, which can cost 10–20% frame rate (South of Midnight: 55 fps and 4.8 repeated cycles/s at 1, 59.8 fps and 0.1/s at 2). The presenter now uses 1 normally, switches to 2 when the game misses 2 or more strobe cycles per second for 3 seconds, and returns to 1 once the game waits more than 6 ms per frame in the frame cap for 10 seconds. The window shows the value in use, `ReShade.log` notes each switch, and the timing log's `ahead` column records it. `MaxFramesAhead=0` (no limit) or `AutoFramesAhead=0` turn it off.

#### DX v0.44

- **VRR detection.** The window now shows the display's own refresh rate (from its frame statistics). If it stays below its peak for 3 seconds without missed refreshes, VRR (G-SYNC) is active: the panel then refreshes whenever the presenter's frame arrives, slightly late every time, so the strobe runs slow and uneven (South of Midnight: 110–112 Hz in long stretches, 120 Hz between). A red warning appears and `ReShade.log` notes it once. Fix: G-SYNC off for that game in the NVIDIA profile, or Queue one refresh ahead on (a present is always waiting, so the panel runs at its maximum).

#### DX v0.43

- **Hitch guard** (on by default): during loading the GPU is saturated, the presenter misses refreshes, and every missed refresh holds a lit or dark frame on screen twice as long — a flash (Oblivion Remastered: up to 150 missed refreshes in 5 s while loading). When the presenter misses 3 refreshes within half a second, or the game delivers no new frame for `HitchGuardLoadingMs` (1000 ms since v0.54; 150 ms `HitchGuardStallMs` before), BFI pauses: every refresh is shown at the strobe's average brightness, so a missed refresh only repeats an image (v0.54; earlier versions showed every refresh lit, which changed brightness). BFI resumes after a second with neither. `ReShade.log` notes each pause and resume, the window shows it, and the timing log has a `hitch_paused` column. Off with `HitchGuard=0`.

#### DX v0.42

- **Fixed: The Last of Us Part I crashing on its first frame (device removed, invalid call).** The debug layer showed the cause: the stand-in back buffers are typeless (`R8G8B8A8_TYPELESS`, so both sRGB and UNORM views work, as on real swap-chain buffers), and the game creates its own screen-size render targets from the back buffer's description, with a clear value in that format. A typeless clear value is invalid, every one of those textures failed to create, and clearing one removed the device. The stand-ins now report the swap chain's typed format when asked for their description (`TypedBackBufferDesc=1`, default); their views still behave as before.

#### DX v0.41

- **`Diagnostics=2`: D3D12 debug layer.** For crashes reported as "device removed, reason 0x887A0001" (an invalid D3D12 call, as in The Last of Us Part I on its first frame with BFI): the debug layer is enabled and every D3D12 error or warning is written to `BFIPresenter_debug.txt` (errors also to `ReShade.log`), naming the exact call and resource. Needs the Windows optional feature "Graphics Tools"; slows the game down, so use it only for diagnosis.
- Command lists BFI Presenter records are now checked; a frame copy that fails to record logs both buffers' size, format and flags.

#### DX v0.40

- **Presenter queue priority is configurable** (`PresenterQueuePriority`: 0 normal, 1 high, 2 global realtime when allowed — the default, as before). Resident Evil 4 hung the GPU only with BFI Presenter, stuck at the start of a compute workload; a high-priority queue makes the GPU interrupt the game's work for every refresh, and some workloads may not survive that. Lower priority is a test for that, at the cost of more late refreshes when the GPU is busy. Read at game start; the window shows the priority in use.

#### DX v0.39

- **Fixed: Resident Evil 4 crashing on its first frame (stack overflow inside Steam's Present hook).** Before BFI starts, the game's own frames are passed on to DXGI; that call still went through the overlay hooks, and Steam's Present hook recursed endlessly, as it did on the presenter's own presents in Pragmata. Those frames now use the same direct path to DXGI as the presenter (`BypassOverlayResizeHooks=1`).

#### DX v0.38

- **Fixed: BFI never starting in Resonance (and any game with RTSS or the NVIDIA overlay hooking ResizeBuffers1).** Since v0.34 the move onto the presenter's queue calls DXGI directly, past overlay hooks. Hooks that hold references to the old buffers release them only inside their own ResizeBuffers1 hook, so DXGI refused the direct call (`0x887A0001`), and the game stayed on its own presents. When DXGI refuses the direct call, it is now retried through the hooks.
- If the move fails anyway, it is attempted again at the game's next resize, instead of only once per swap chain — changing resolution now retries it.

#### DX v0.37

- **New Game frame cap: Quarter refresh** (30 fps at 120 Hz) for games that can't hold 60. Every game frame is shown lit exactly twice, evenly, instead of an uneven mix of once and twice (e.g. Alan Wake 2 at about 34 fps).
- **All frame caps are now exact:** the game is released every 1, 2 or 4 of the presenter's refreshes, counted, instead of waiting for one or two refresh signals in a row — which let a game slightly slower than the cap fall to an uneven rate. A game slower than the cap is released as soon as its frame arrives.

#### DX v0.36

- **Your BFIPresenter.ini is kept across updates.** The package no longer contains a `BFIPresenter.ini` — only `BFIPresenter.example.ini`, the commented reference. To update, replace `BFIPresenter.addon64` and leave your ini in place. At game start, settings a new version adds are appended to your ini with their defaults (`ReShade.log` lists which); nothing already in the file is changed. With no ini at all, one is created with every setting at its default.

#### DX v0.35

- **Fixed: frame generation throttled to 15–30 fps (Pragmata: 76 fps without BFI Presenter).** The frame-latency waitable a game waits on was released once per game frame *shown* — at most 60 per second with the strobe, while frame generation presents twice per game frame. The game was held back to a fraction of its rate (frames arriving in pairs every 67 ms). It is now released once for every game frame the presenter is done with, shown or skipped, as DXGI does when presents retire.
- Frame statistics read by the game report the newest frame shown as its present count (earlier ones count as retired), consistent with the waitable.

#### DX v0.34

- **Overlay hooks bypassed for BFI Presenter's own calls.** In Pragmata, v0.33 got past Steam's ResizeBuffers1 hook and BFI started — then Steam's *Present* hook recursed on the presenter's first presents until the stack overflowed. BFI Presenter now builds a small entry point for DXGI's own Present and ResizeBuffers1 that skips any inline hook (the original first instructions, read from `dxgi.dll` on disk, relocated next to the function, then a jump into the rest of it), and uses it for the presenter's presents and its move onto the presenter queue. The hooks themselves are left untouched, so the game's own calls still go through them. `ReShade.log` notes, per function, whether a hook was found and skipped. If the start of a function can't be relocated safely, calls go through the hooks as before. The previous byte-swapping approach (v0.33) is no longer used.
- Overlays (RTSS OSD, Steam) no longer draw on the strobed frames while this is on (`BypassOverlayResizeHooks=1`, default).

#### DX v0.33

- **Pragmata, second attempt:** Steam's overlay hooks DXGI's ResizeBuffers1 with an *inline* hook (a jump written over the function's first bytes), so v0.32's vtable bypass still ended up in Steam's code. For the move onto the presenter's queue, the function's original first bytes (read from `dxgi.dll` on disk) are now put back for the duration of that one call, and the hook is restored byte for byte immediately after. `ReShade.log` notes when this happens and how many bytes were patched. Off with `BypassOverlayResizeHooks=0`.

#### DX v0.32

- **Pragmata grey-screen hang:** moving the swap chain onto the presenter's queue (ResizeBuffers1 with the presenter queue) went through Steam's overlay hook, which never returned. The move now calls DXGI's own ResizeBuffers1 directly — its address is read from `dxgi.dll` on disk, so vtable hooks placed by overlays are bypassed for this one call (`BypassOverlayResizeHooks=1`). If an overlay still holds references to the old buffers and DXGI refuses, the game's own resize runs as before and BFI stays off for that swap chain. `ReShade.log` notes when the bypass is used.

#### DX v0.31

- **Fixed: stack overflow on resize in Pragmata (Steam overlay).** When BFI Presenter moves the swap chain onto its queue (ResizeBuffers1), the call passes through hooks below it; Steam's overlay hook called ResizeBuffers1 again through the swap chain's vtable — back into BFI Presenter's hook, which repeated the move, endlessly. Calls BFI Presenter makes into the swap chain itself (its presents, its resize, the game's resize it forwards) are now marked, and any re-entrant call on the same thread goes straight to the original. Overlays called from inside those also see the real buffers and real values.
- A vtable slot that already holds BFI Presenter's hook is never saved as its own "original" (an overlay unhooking by restoring the pointer it had saved could otherwise cause the same loop).

#### DX v0.30

- **Watchdog shows the stack of the thread that is actually stuck.** A game can resize its swap chain from a different thread than the one that presents (Pragmata: first resize on the present thread, a second one at 4K from another thread, which then hung). The watchdog now logs the call stack of the thread in the stuck step, then the present thread's. Stacks are logged with up to 32 frames instead of being cut short.

#### DX v0.29

- **Crash logger no longer fills up with harmless exceptions.** Mods such as REFramework (which loads as `dinput8.dll`) scan memory and handle their own access violations; in Pragmata a dozen of those at start-up used up the logger's budget before the real crash. Each faulting location is now logged only once, with room for 200 entries, so the crash itself is always recorded.
- The crash record and watchdog now also show which step of the game's swap-chain resize was running (stopping the presenter, releasing buffers, moving to the presenter's queue, the game's own resize, creating the stand-in buffers).

#### DX v0.28

- **Fixed: Pragmata (RE Engine) hanging at start-up.** The presenter started on the game's own queue before the game's first resize; when the game then called ResizeBuffers, BFI Presenter's resize hook waited for the presenter to stop, and the presenter was stuck presenting on the game's queue — a deadlock (the same family as God of War Ragnarok's). Now, for every swap chain, the game presents its own frames until it first resizes the swap chain, and BFI starts inside that resize on the presenter's own queue (`StartBFIAfterGameResize=1`, default). Nearly every game resizes at start-up; if BFI doesn't start, change resolution or display mode once.

#### DX v0.27

- **Fewer flashes when the GPU is busy with the game.** In Returnal the presenter sometimes waited 60–105 ms for the GPU to finish its own previous draw — the GPU was busy with the game's work (hitches, shader compilation) and didn't run the presenter's small draw. Those are exactly the moments the game delivers no new frames, so the presenter was redrawing an image the buffer already held. Now, when a buffer already holds the same game frame drawn with the same settings, it is presented again without drawing (`ReuseDrawnBuffers=1`), which needs no GPU work. This works best when the buffer count is a multiple of the BFI cycle: **PresenterBuffers=4** with Queue ahead (or 2 without). The window shows how many refreshes reused a buffer.
- The presenter no longer holds its frame lock while waiting for the GPU, so a GPU wait can't hold up the game's next frame either.
- In the timing log, `wait_gpu_ms` now also includes picking the frame.

#### DX v0.26

- The timing log records, for every refresh, how long each presenter step took: waiting for vblank, waiting for the GPU to finish with the buffer, picking and submitting the frame, and Present. A late refresh can then be traced to the step that held it up (a GPU still busy with the game's work, CPU scheduling, or Present itself).

#### DX v0.25

- **Frame statistics in terms of the game's own frames** (`GameFrameStatistics=1`, default): `GetFrameStatistics` and `GetLastPresentCount` called by the game now report its own frames — how many it has presented and how many have reached the screen — instead of the presenter's 120 presents per second. Games that pace themselves with these values (menus, frame limiters) could otherwise wait for presents that will never be "theirs". `ReShade.log` notes the first time the game reads them, so it's visible whether a game uses them at all. The presenter itself still reads the real values.

#### DX v0.24

- **Hooks are taken off when the game destroys its swap chain and put back on the next one.** Overlays that hook Present as well (Steam's `gameoverlayrenderer64.dll`, RTSS) clean up and re-hook when the game recreates its swap chain; with BFI Presenter's hook left on top, the Steam hook was left half-reset and called a null pointer on the new swap chain's first frame (God of War Ragnarok, on loading — v0.23's queue change alone did not fix it). A slot is only restored if it still holds BFI Presenter's hook. `ReShade.log` now notes where Present was going when hooking and after unhooking.

#### DX v0.23

- **Fixed: crash on loading in God of War Ragnarok (inside the Steam overlay's Present hook).** Overlay hooks such as Steam's `gameoverlayrenderer64.dll` remember the queue a swap chain presents on. When the game destroyed its swap chain, the presenter released its queue; on the recreated swap chain's first frame the Steam hook called into that freed queue (a call to address 0). The presenter queue is now kept alive for the life of the game and reused by later swap chains on the same device. The Steam DLL is injected even with the overlay and Steam Input disabled.

#### DX v0.22

- Crash logger: when code jumps to a null address, the caller is now recovered from the stack, so the record shows who made the call.
- The path where the game presents its own frames (no BFI yet) now records its steps, so a crash or hang there shows exactly which step it was in.

#### DX v0.21

- **Crash logger:** serious exceptions anywhere in the game process (access violations, illegal instructions, stack overflow, heap corruption) are written to `BFIPresenter_crash.txt` next to the add-on, flushed immediately: the faulting module + offset, the address involved, the call stack, which thread (BFI presenter or not) and what the presenter and the game were doing at that moment. The file is recreated at each game start. The last entry before the game dies is the crash; earlier ones may have been handled by the game.

#### DX v0.20

- **Fixed: God of War Ragnarok hanging on load.** The game destroys its swap chain when loading and creates a new one (4K, 6 buffers). Until a swap chain is resized, the presenter has to present on the game's own queue, and there the presenter's Present blocked for seconds while the game waited for frames — a deadlock. Moving to the presenter's queue from inside Present had hung the same swap chain before. Now, for a recreated swap chain, the game presents its own frames (no BFI) until it resizes the swap chain; the move to the presenter's queue happens inside that resize and BFI starts. If the game doesn't resize on its own, change resolution or display mode once (and back). The window shows a hint while BFI is waiting. `WaitForResizeOnRecreatedSwapChain=0` restores the old behaviour.

#### DX v0.19

- **Queue one refresh ahead** (new, off by default): with Wait for vblank on and 3 presenter buffers, the presenter keeps exactly one extra present queued. An occasional late slot is covered by the frame already waiting, so it doesn't flash, at +1 refresh (8 ms) of latency. Unlike turning Wait for vblank off, the queue never grows — in Resonance, a growing queue under forced VSync made the driver throttle the game to 14–28 fps.
- **VSync override guard:** if the presenter finds itself presenting far faster than the display refreshes (the driver is ignoring its VSync — NVIDIA profile Vertical Sync Force off or Fast Sync), it paces itself to vblank from then on and shows a warning. Set Vertical Sync to Force on (or Use the 3D application setting where that works).
- The window shows how many presents are queued; the timing log adds `queue_ahead` and `queued` columns.

#### DX v0.18

- **Game-side timing log:** while the timing log is on, a second file `BFIPresenter_game_<date>_<time>.csv` records one line per game frame: how long the game spent outside its Present call (its own work and waits), and inside it how long each step took — waiting for other presenting threads, a free staging slot, the presenter's lock, the copy, Max frames ahead, and the frame cap — plus whether no free slot was found. This shows whether a frame-rate drop happens inside BFI Presenter or in the game.

#### DX v0.17

- **Fixed: frame rate collapsing with 3 presenter buffers.** The game copied each frame into its staging slots strictly in turn, and its GPU queue had to wait whenever the presenter had a read of that slot still queued. With presenter buffering (3 buffers, Wait for vblank off) those reads complete a few refreshes late, so the game's GPU kept stalling — in Resonance, from about 50 fps to 15–28 fps. The game now takes the oldest slot the presenter is neither showing nor still reading, and never waits on the presenter in normal operation.
- The window shows game frames that still had to wait for the presenter (should be 0).

#### DX v0.16

- **Fewer occasional flashes:** new **Presenter buffers** (default 3). When presentation moves to the presenter's queue, the real swap chain gets at least this many buffers while the game still sees its own count. With **Wait for vblank** off, the presenter then queues frames ahead, so a slot that runs late (busy GPU, a CPU hiccup, an overlay inside Present) no longer holds a lit or dark frame on screen twice — at the cost of 1–2 refreshes of extra latency. 2 buffers with Wait for vblank on remain the lowest-latency option.
- The presenter queue is created at global realtime priority when Windows allows it (usually only when the game runs as administrator), otherwise high; the window and log show which.

#### DX v0.15

- **Timing log reworked for comparing settings:** it can be switched on and off at any time in the overlay; each time it starts it writes a new `BFIPresenter_log_<date>_<time>.csv`, and every line records the settings in force (BFI on/off, method, frames, gain, floor, roll-off, frame pacing, frame cap, max frames ahead, vblank pacing). Old logs are never overwritten.

#### DX v0.14

- **Less input lag.** New **Max frames ahead** (default 1): the game's Present waits until its frame from that many frames ago has finished on the GPU, so it can't queue several frames ahead of the screen — each queued frame is about 17 ms of lag at 60 fps. Works like a driver low-latency mode, for any game.
- **Smooth pacing catches up:** if a second finished frame keeps waiting for three strobe cycles, it is standing latency rather than jitter, and Smooth skips one frame to remove it.

#### DX v0.13

- **Smoother motion.** A new game frame is taken only at the start of each strobe cycle (the lit refresh), and the rest of the cycle shows the same frame — one image per strobe, like a CRT refresh. New **Frame pacing** setting: **Smooth** (default) shows every finished game frame exactly once, in order, holding at most one in reserve, so GPU timing jitter no longer causes repeat-then-skip stutter; **Lowest latency** shows the newest finished frame (previous behaviour). In simulation at 60 fps with 3–5 ms of GPU jitter, Smooth cut repeated and skipped frames by 4–10×.
- The window shows strobe cycles without a new game frame and game frames never shown, per second, with a hint when the game's frame rate doesn't match the strobe.

#### DX v0.12

- **Fixed: hang on a recreated swap chain** (God of War Ragnarok). The move to the presenter's own queue is now only done inside the game's own ResizeBuffers call, never from inside Present. Until the game resizes, the presenter draws and presents on the game's queue.
- **Watchdog, more detail:** when the game's present thread stalls, the log records its call stack (module + offset, which shows whose code it is waiting in) and whether the game's frame-latency waitable is signalled. When the presenter runs but stops presenting, the log says whether frames are staged and which GPU fence it is waiting for. Requests for the frame-latency waitable are logged.

#### DX v0.11

- **Fixed: games freezing at a fixed refresh (G-SYNC off)** when they pace themselves with the swap chain's frame-latency waitable (Control). DXGI's waitable was being driven by the presenter's own presents, which at a fixed refresh keep the flip queue full, so it almost never let the game through (six frames a minute). The game now gets its own waitable, released each time the presenter takes a new game frame; `SetMaximumFrameLatency` / `GetMaximumFrameLatency` act on it.

#### DX v0.10

- **Hang watchdog:** the presenter and the game-side Present path record which step they are in. If either is stuck for more than a second or two, `ReShade.log` gets a `WATCHDOG` line naming the step (for example "presenter stuck for 3.0 s in: Present (DXGI)" or "game Present thread: 5.0 s since its last step, now outside BFI Presenter"), repeated every 5 s while it lasts.

#### DX v0.9

- **RTSS no longer blocks the add-on by default** (`AllowRTSS=1`): the window shows a red warning instead. Keep RTSS's frame limiter off for the game and don't toggle its OSD while playing. `AllowRTSS=0` restores the refusal. (In v0.4–v0.8 the refusal made the add-on look dead, e.g. in Tomb Raider.)
- "Not managed" reasons are shown in red.
- Game-side presents are serialised, for frame-generation add-ons that present generated frames from their own thread; each new presenting thread is logged.

#### DX v0.8

- Fixed: when the game resizes with BufferCount = 0 ("keep the count"), the move to the presenter's queue now passes the real buffer count, so DXGI cannot ignore the queue list. Each move is logged with its result.

#### DX v0.7

- **Fixed (regression in v0.5/v0.6): no BFI in games that resize their swap chain before the first frame** (Shadow of the Tomb Raider). The resize started the presenter early; the move to the presenter's queue on the first frame then ran while the presenter still held the swap chain's buffers. A pending move now happens inside the resize itself, and the first-frame path stops the presenter before moving.

#### DX v0.6

- Diagnostics for frame generation: the log and the window name the module that implements the swap chain below ReShade (`dxgi.dll` = the real one; anything else is a proxy such as a frame-generation layer) and list frame-generation components found in the game (DLSS-G, Streamline, FSR 3 / FidelityFX, XeSS FG, DLSS-G-to-FSR3 mods).

#### DX v0.5

- **Fixed: hang when a game recreates its swap chain** (Resonance). Presentation is now moved to the presenter's queue on the game's first frame, not during swap chain setup, where ReShade holds a lock that the game's other threads were waiting on.
- **Fixed: device removed with `PresentOnOwnQueue=0`** (Resonance, and most likely the v0.1 Control crash). The presenter now draws on the same queue the swap chain presents on; drawing into the swap chain from another queue gets the device removed.
- The presenter's frame pick and submission are ordered with the game's frame copies, which is required when both share one queue.

#### DX v0.4

- RivaTuner (RTSS) refused by default (changed in v0.9). Its OSD and frame limiter hook Present, so they run inside the presenter — that crashed Control, and the limiter would throttle the strobe itself. Exclude the game in RTSS (Application detection level: None) and use this add-on's Game frame cap instead; `AllowRTSS=1` overrides.
- Other tools that hook Present (Steam, Discord, NVIDIA, Epic overlays, Special K) are listed in the log and the window.
- Fixed: the crash report was written over `BFIPresenter_log.csv` instead of `BFIPresenter_dred.txt`.
- One-time progress lines in `ReShade.log`: "first game frame received", "first frame presented".

#### DX v0.3

- **Game frame cap: Half refresh** — 60 fps at 120 Hz, so every game frame is shown exactly once lit. The smoothest motion with 2-frame BFI; leave frame generation off.
- **Present on own queue** can be switched off (`PresentOnOwnQueue=0`) for games that show a black screen.
- Step-by-step setup logging (`init 1/6` … `init 6/6`) and a presenter heartbeat ("Last present … ms ago", and a log line if presenting stalls), to pinpoint where a game gets stuck.

#### DX v0.2

- Settings window in the ReShade overlay, with live status.
- Presentation now runs on the add-on's own queue, independent of the game's GPU work (v0.1 presented on the game's queue without waiting for its own draw).
- Overlays that hook Present underneath the add-on now see the real back buffers.
- 8-bit back buffers are created typeless, so games that view them as sRGB stay valid.
- DRED crash diagnostics; explicit "not managed" reasons (Direct3D 11 games, for example).

### Vulkan layer (v0.1–v0.8.2)

#### Vulkan v0.8.2

- **Queue one refresh ahead** (`QueueAhead=1`, overlay: Advanced). Off by default.
    - **The problem (Indiana Jones):** with the GPU fully loaded, the presenter's per-refresh draw sometimes finished after its vblank. The next present call then blocked a refresh, and the display held a lit or dark refresh: a flash, 10-20 a minute even at Half.
    - **What it does:** one extra refresh is presented right after a vblank, so the display always has the next refresh queued and a late draw is covered. Costs one refresh (~8 ms) of latency.
    - The 3-image FIFO swap chain caps the depth. If a present still blocks, the queue is deeper than wanted and one vblank is skipped to drain it. After the presenter falls a refresh behind, the extra refresh is queued again.
    - The overlay shows how often each happens. The timing log has a `queue_ahead` column (1 primed, 2 the priming present, 0 not primed, -1 off).

#### Vulkan v0.8.1

- **The overlay no longer says "Waiting for the game's swap chain" while BFI is running.** Games recreate a swap chain by creating the new one first and then destroying the old one. Destroying the old one reset the status. It now resets only when no managed swap chain is left.

#### Vulkan v0.8.0

Brings the layer up to date with the Direct3D add-on (v0.66-v0.82):

- **Just-in-time release at the Half / Quarter cap** (`CapJustInTime=1`, on by default).
    - Each game frame targets a lit refresh and is released at that refresh's vblank minus its measured frame time (release to copy finished on the GPU, 95th percentile) and a margin.
    - Every frame lands on the same lit refresh, so there is no repeat-then-skip at Half and no frames held 1 then 3 cycles at Quarter.
    - At its limit it releases as early as the cap allows, instead of falling back to the old one-refresh-early release.
- **Later release at the Refresh cap** (`LaterRelease=1`, Lowest latency, off by default). Cuphead (DX12 add-on): release to display went from 16.7 to 11.3 ms.
- The two share `LaterReleaseMarginMs` (1.5 ms; widens after misses, narrows after 5 clean seconds, at most 3 ms over the base). The overlay shows the state, frame time and margin. The timing log has `lr_state`, `lr_lead_ms`, `lr_est_ms` and `lr_margin_ms`.
- **Cap alignment.** Without just-in-time release, the Half/Quarter cap releases the game one refresh before the lit refresh, so frames make it.
- **Smooth fixes:**
    - Smooth catches up to the newest frame after two have waited 3 cycles. Before, it stayed a cycle behind.
    - With a frame cap on, present waits complete when the frame is handed over (as in Lowest latency). Smooth no longer lowers the frame rate of games that can't hold the cap.
- **Lowest latency waits up to 3 ms for the expected frame** if it is already submitted, instead of repeating a frame and skipping the next.
- **Rolling scan phosphor decay** (`RollingPhosphorDecay`): rows fade like CRT phosphor, with no seam.
- **Uneven strobe cycles** are now counted against the expected step. A steady 120 fps game no longer shows "does not match the strobe", and the Quarter cap's normal repeats no longer push automatic frames ahead to 2.
- **Overlay reorganised into sections:** Strobe, Brightness and output, Frame pacing and latency, Status, Advanced. Warnings show only when something needs attention.

#### Vulkan v0.7.3

- **Evenly timed frames with the frame cap.** The game is now released at the vblank itself, not after the presenter's own present returns. That present's varying length shifted each release, and the game timed its animation to the uneven gaps, which shows as judder under BFI. This is the same fix as DX12 add-on v0.67.

#### Vulkan v0.7.2

- **Lowest latency pacing no longer holds present-wait games at 60 fps.** This affects DXVK games and anything else that paces itself with `VK_KHR_present_wait`. Their presents used to count as done only when the strobe took a new frame, 60 times a second. In Lowest latency mode they now count as done as soon as the frame is handed over, so the game runs at its own rate up to the frame cap. Smooth mode still paces the game to the strobe. This is the same fix as DX12 add-on v0.64.

#### Vulkan v0.7.1

Same changes as DX12 add-on v0.63:
- **The ABL guard no longer relaxes with rolling scan on.** The A95L's own ABL still dims bright areas with rolling scan on.
- **Rolling scan is documented for 240 Hz and faster displays.** At 240 Hz, use Frames 4, the Quarter cap and Sine BFI.
- **Missed refreshes are judged at the display's own refresh rate.**

#### Vulkan v0.7

- **Rolling scan (`RollingScan=1`, or Ctrl+Shift+S to toggle)**, the same as DX12 add-on v0.62:
  - **How it works.** One horizontal band per sub-frame, lit in turn from the top down like a CRT beam, so the screen as a whole never goes dark.
  - **Flicker.** Less flicker in peripheral vision.
  - **The seam.** `RollingSeam` (0.08 of the screen height) blends the seam between the bands.
  - **Both methods.** It works with BFI and Variable MPRT, and the MPRT brightness budget still applies per pixel.

#### Vulkan v0.6.1

- **Frame-limiter warning.** If something caps the presenter a little below the display's refresh rate, the log and the overlay say so after about 3 seconds. The display stays at 120 Hz, but the presenter only gets, say, 118 presents a second through, so the strobe slips a refresh twice a second and flickers. Usual causes are an RTSS frame limit, including RTSS's global profile, and NVIDIA's "Max Frame Rate" setting, globally or for the exe.
- **The log shows the display's refresh rate** on the `vblank pacing on ...` line.

#### Vulkan v0.6

- **GPU-heavy games no longer lose finished frames.** The ring of finished frames waiting for the strobe grew from 4 to 6. When the GPU ran about three frames behind the game, the frame waiting for its strobe cycle could be overwritten before it was shown, so only every third to fifth frame reached the screen. This may also be behind some of the stutter and flashes in GPU-bound games such as Indiana Jones.

#### Vulkan v0.5

- **32-bit games.** A 32-bit build of the layer, `BFIPresenterVK32.dll`, is now included and registered by `install_vulkan_layer.bat`. Many DirectX 9 games, and the DXVK builds that run them, are 32-bit. Each game loads the matching build automatically.

#### Vulkan v0.4

- **HDR look for SDR games (highlight expansion).** When an SDR game is presented as HDR10, the image is unchanged below `SdrHighlightKnee` (0.65 of the signal). Above it, the brightest parts stretch toward `SdrHighlightNits` (800), keeping their colour, and the curve joins without a visible seam. With SDR white at 240 nits:

  | SDR signal | Shown at |
  |---|---|
  | 50 % | 51 nits (unchanged) |
  | 85 % | 308 nits |
  | 100 % | 800 nits |

  BFI then boosts the result as in HDR games, and the ABL guard limits large bright areas. `SdrHighlightNits=0` turns the expansion off, so `SdrWhiteNits` alone sets the level. All three settings are also in the overlay.

#### Vulkan v0.3

- **SDR games (emulators) are presented as HDR10.** When Windows HDR is on, an SDR game's frames are shown in HDR10, with SDR white at `SdrWhiteNits` (200). The lit refresh can then go above SDR white, as in HDR games.
  - In plain SDR the boost has nowhere to go. With Gain above 0.5, Variable MPRT moves everything brighter than mid-grey into the "dark" refresh, so bright areas barely strobe. That's why PCSX2 and RPCS3 showed little added clarity at Gain 1.0.
  - Set `SdrToHdr=0` to keep plain SDR. In plain SDR, use Gain 0.5.
- **The settings window comes back after an emulator loads a new game.** Emulators destroy and recreate Vulkan for each game, and ReShade is reloaded with it. The layer now takes its window off the old ReShade and adds it to the new one.
- **Layer-order check fixed.** Steam's overlay layer can sit between ReShade and this layer (Indiana Jones). The check now looks for ReShade anywhere above the layer, so it no longer reports a false error.
- **The log lists the GPU's queue families and whether the driver offers queue priority.** This is groundwork for giving the presenter a higher-priority queue in GPU-heavy games.

v0.2: the hitch guard matches DX12 v0.54. While paused it shows every refresh at the strobe's average brightness (no brightness change). It pauses on missed refreshes or on loading (`HitchGuardLoadingMs`, 1000 ms), not on short gameplay hitches.

The same presenter-clocked BFI as the DX12 add-on, for Vulkan games. DirectX 9/10/11 games will follow through DXVK, which turns them into Vulkan games.

#### Vulkan v0.2

- the hitch guard matches DX12 v0.54. While paused it shows every refresh at the strobe's average brightness (no brightness change). It pauses on missed refreshes or on loading (`HitchGuardLoadingMs`, 1000 ms), not on short gameplay hitches.

#### Vulkan v0.1

- First build: the presenter-clocked strobe of the DX12 add-on as a Vulkan layer.
