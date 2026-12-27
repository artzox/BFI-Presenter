// BFI Presenter -- frame warp waits while a level loads into full video memory (FrameWarpLoadPause, 1.0.80 t13; no graphics API here).
// Frame warp keeps about 750 MB of its own at 4K. A load that fills the video memory then has that much less, Windows moves part of
// the game's to system memory, and the game runs at a third of its rate until it is back: Control Resonant at DLSS Balanced took 10 to
// 80 s to reach 60 fps with frame warp on, about 10 s with it off; switched on once the game was at 60, it stayed there. So frame warp
// lets go of its memory when a load is seen (or the game is slow with the memory full), and comes back once the game holds its rate.
#pragma once
#include <algorithm>
#include <atomic>
#include <cmath>

namespace lpause
{
// t14: and only when there is room for all it needs: come back into 300 MB of room with 600 MB of textures, it sent the game from 61
// to 9 fps, which then stayed at 30 for minutes with frame warp off again (Control Resonant). "Use it anyway" in the window: force.
enum Event { kNothing, kLoad, kSlow, kBack, kGaveUp, kNoRoom };
static std::atomic<bool> hold{false}, noRoom{false}, force{false};
static std::atomic<double> missing{0.0}, full{0.0}, spare{0.0};   // MB: what its textures need beyond what it has now, in all; free
static double hist[6] = {}; static int hn = 0;
static int held = 0, good = 0, slow = 0, since = 1 << 20, vain = 0, len = 0, roomy = 0, ample = 0, even = 0;
static double evenFps = 0.0;
static bool was = false;
constexpr int kMin = 4, kGood = 4, kMost = 60, kSlowS = 3, kVain = 2, kFreed = 9, kRoomS = 3;
static void Stop() { hold = noRoom = was = false; hn = held = good = slow = vain = len = roomy = ample = even = 0; since = 1 << 20; }
// Once a second. on: frame warp chosen, and the game's memory known. Values in MB.
static Event Tick(bool on, double use, double budget, double fps, double target, double gpu, double need = 0.0)
{
    if (!on || budget <= 0.0) { if (hold.load() || was) Stop(); return kNothing; }
    spare = std::max(0.0, budget - use);
    const bool room = force.load() || need <= 0.0 || use + need <= budget;
    if (!was)                                                // switched on (again): not into full memory either
    {
        was = true;
        if (!room) { hold = noRoom = true; held = kFreed; return kNoRoom; }
    }
    double low = use;
    for (int i = 0; i < std::min(hn, 6); i++) low = std::min(low, hist[i]);
    hist[hn % 6] = use; hn = hn >= 600 ? 6 + (hn + 1) % 6 : hn + 1;
    if (since < (1 << 20)) since++;
    const bool ok = target > 0.0 && fps >= 0.95 * target;
    if (hold.load())
    {
        held++;
        good = ok ? good + 1 : 0;
        // 1.0.80 t24: back as soon as the game has held its rate for 4 s and there is clearly room (300 MB beyond what it needs): it waited 11 s after
        // every load, though more than 1 GB was free all along (Oblivion). What it let go of may still count as used: on the safe side.
        ample = force.load() || need <= 0.0 || use + need + 300.0 <= budget ? ample + 1 : 0;
        // t30: with that much room, a steady rate is enough, also below the target: right after a load the automatic cap still asks for the highest rate
        // (Oblivion: 45-57 fps of 60, 1.6 GB free -- frame warp waited 27 s, until the cap had come down to 48)
        even = fps >= 0.6 * target && target > 0.0 && std::fabs(fps - evenFps) <= 0.1 * evenFps ? even + 1 : 0;
        evenFps = even > 0 ? 0.5 * (evenFps + fps) : fps;
        if (even >= kGood) good = std::max(good, (int)kGood);
        if (need > 0.0 && good >= kGood && ample >= kRoomS && !noRoom.load()) { len = held; hold = false; since = 0; slow = 0; hn = 0; roomy = ample = 0; return kBack; }
        if (held < kMin || (good < kGood && held < kMost && !force.load())) return kNothing;
        roomy = room && (held >= kFreed || need <= 0.0 || force.load()) ? roomy + 1 : 0;   // (what it let go of is free after 5 s or so)
        if (roomy < (need > 0.0 && !force.load() ? kRoomS : 1))
        {
            if (held < kFreed || room || noRoom.load()) return kNothing;
            noRoom = true;
            return kNoRoom;
        }
        len = held; hold = noRoom = false; since = 0; slow = 0; hn = 0; roomy = 0;
        if (good >= kGood) return kBack;
        vain++;                                              // it didn't get there without frame warp's memory either
        return kGaveUp;
    }
    // (frame warp taking its own memory back is no load)
    const bool load = since > 10 && use - low >= 1200.0 && use >= budget - 2000.0;
    slow = use > budget - 150.0 && target > 0.0 && fps > 1.0 && fps < 0.75 * target && gpu >= 90.0 ? slow + 1 : 0;
    const bool stuck = slow >= kSlowS && vain < kVain && !force.load();
    if (!load && !stuck) return kNothing;
    if (!load && since < 30) vain++;                         // slow again right after its return: not the load's doing
    hold = true; held = good = slow = roomy = ample = even = 0; evenFps = 0.0;
    return load ? kLoad : kSlow;
}
}
