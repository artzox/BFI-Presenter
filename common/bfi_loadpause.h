// BFI Presenter -- frame warp waits while a level loads into full video memory (FrameWarpLoadPause, 1.0.80 t13; no graphics API here).
// Frame warp keeps about 750 MB of its own at 4K. A load that fills the video memory then has that much less, Windows moves part of
// the game's to system memory, and the game runs at a third of its rate until it is back: Control Resonant at DLSS Balanced took 10 to
// 80 s to reach 60 fps with frame warp on, about 10 s with it off; switched on once the game was at 60, it stayed there. So frame warp
// lets go of its memory when a load is seen (or the game is slow with the memory full), and comes back once the game holds its rate.
#pragma once
#include <algorithm>
#include <atomic>

namespace lpause
{
enum Event { kNothing, kLoad, kSlow, kBack, kGaveUp };
static std::atomic<bool> hold{false};
static double hist[6] = {}; static int hn = 0;
static int held = 0, good = 0, slow = 0, since = 1 << 20, vain = 0, len = 0;
constexpr int kMin = 4, kGood = 4, kMost = 60, kSlowS = 3, kVain = 2;
static void Stop() { hold = false; hn = held = good = slow = vain = len = 0; since = 1 << 20; }
// Once a second. on: frame warp chosen, and the game's memory known. Values in MB.
static Event Tick(bool on, double use, double budget, double fps, double target, double gpu)
{
    if (!on || budget <= 0.0) { if (hold.load() || hn) Stop(); return kNothing; }
    double low = use;
    for (int i = 0; i < std::min(hn, 6); i++) low = std::min(low, hist[i]);
    hist[hn % 6] = use; hn = hn >= 600 ? 6 + (hn + 1) % 6 : hn + 1;
    if (since < (1 << 20)) since++;
    const bool ok = target > 0.0 && fps >= 0.95 * target;
    if (hold.load())
    {
        held++;
        good = ok ? good + 1 : 0;
        if (held < kMin || (good < kGood && held < kMost)) return kNothing;
        len = held; hold = false; since = 0; slow = 0; hn = 0;
        if (good >= kGood) return kBack;
        vain++;                                              // it didn't get there without frame warp's memory either
        return kGaveUp;
    }
    // (frame warp taking its own memory back is no load)
    const bool load = since > 10 && use - low >= 1200.0 && use >= budget - 2000.0;
    slow = use > budget - 150.0 && target > 0.0 && fps > 1.0 && fps < 0.75 * target && gpu >= 90.0 ? slow + 1 : 0;
    const bool stuck = slow >= kSlowS && vain < kVain;
    if (!load && !stuck) return kNothing;
    if (!load && since < 30) vain++;                         // slow again right after its return: not the load's doing
    hold = true; held = good = slow = 0;
    return load ? kLoad : kSlow;
}
}
