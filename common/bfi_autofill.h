// BFI Presenter -- how flashes without a new frame are filled, chosen while playing (FrameWarpFillAuto, 1.0.80 t54; no graphics API here).
//   0 Repeat      the game has a new frame for every flash: nothing extra runs
//   1 Frame warp  a few are missing: only those are filled, with the last frame moved on; the others stay as rendered, no delay
//   2 Halfway     many are missing: filling only the gaps then mixes moved and rendered frames every few flashes, which judders
// Replayed on 270 minutes of recorded play: 6 short seconds of the last 10 start it, 20 at the full rate end it (t55; a whole minute in t54:
// as many switches, and any few short seconds kept it going) -- 93 % of the short seconds filled. Seconds with a hitch or a load aren't judged.
// Drawing costs the graphics card something. Where it is full and the game gets clearly slower after a step up, one step down is
// tried, and kept if the game gets its frames back -- for this session, or until the game holds the full rate for a while.
#pragma once
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>

namespace afill
{
enum Event { kNothing, kUp, kDown, kFull, kTry, kKept, kNoGain, kStart, kFgOn, kFgOff };
static std::atomic<int> state{0};                        // 0 repeat, 1 frame warp (only the missing), 2 Halfway
static std::atomic<int> dear{3};                         // from this step on it costs the game more than it is worth
constexpr int kWin = 10, kShort = 6, kSettle = 4, kJudge = 10, kStay = 20;
constexpr int kHeldFor[3] = { 0, 15, 20 };          // so many of the last seconds at the full rate, one in fifteen may be short
constexpr double kHoldRate = 0.95, kHalfBelow = 0.85, kWarpAbove = 0.90, kDear = 0.88;
static double hist[kWin] = {}, before = 0.0, after = 0.0, was = 0.0, sum = 0.0, capWas = 0.0;
static uint64_t good = 0;                                // the last 64 judged seconds, 1: at the full rate
static int hn = 0, held = 0, watch = 0, secs = 0, high = 0, from = 0, since = 0;   // watch: 1 after a step up, 2 after the try a step down
static bool on = false, fgWas = false;

static void Stop() { state = 0; dear = 3; hn = held = watch = secs = high = from = since = 0; sum = 0.0; good = 0; on = false; }
static double Mean() { const int n = std::min(hn, kWin); double a = 0.0; for (int i = 0; i < n; i++) a += hist[i]; return n ? a / n : 0.0; }
static int Shorts(double full) { int k = 0; for (int i = 0; i < std::min(hn, kWin); i++) k += hist[i] < kHoldRate * full; return k; }
static Event Go(int to, double fps, double cap, Event e)
{
    from = state.load(); state = to; since = 0; held = high = 0; good = 0; sum = 0.0; secs = 0; capWas = cap; hn = 0;
    watch = to > from ? 1 : 0; before = fps;
    return e;
}
// Once a second. chosen: Automatic chosen and BFI on. ok: a second to judge by. shown: flashes with a new frame; full: flashes a second.
// fg: frame generation runs: it makes the frames itself, Halfway stays out of it. fps: the game's rate; gpu: the card's load, below 0 not known; cap: the rate the game is held to. start: how this game's last session ended.
static Event Tick(bool chosen, bool ok, double shown, double full, double fps, double gpu, double cap, int start, bool fg = false)
{
    if (!chosen) { if (on) Stop(); return kNothing; }
    if (!on)
    {
        Stop(); on = true; fgWas = fg;
        if (start > 0 && !fg) { state = std::min(2, start); return kStart; }
    }
    if (fg != fgWas)
    {
        // t55: frame generation switched on or off changes everything the choice rests on: judged anew, from the last frame again
        fgWas = fg; dear = 3; watch = 0;
        const bool was0 = state.load() == 0;
        Go(0, fps, cap, kNothing);
        return was0 ? kNothing : fg ? kFgOn : kFgOff;
    }
    if (!ok || full <= 0.0 || shown < 0.33 * full) { hn = 0; if (watch) { watch = 0; if (from > state.load()) state = from; } return kNothing; }
    hist[hn % kWin] = shown; hn = hn >= 1000 * kWin ? kWin : hn + 1;
    since++;
    const int st = state.load();
    if (watch)
    {
        // what a step up costs: only where the card is full, and the cap neither moved nor holds the game
        if (std::abs(cap - capWas) > 0.5 || (cap > 0.0 && fps >= 0.97 * cap) || (gpu >= 0.0 && gpu < 96.0) || gpu < 0.0)
        {
            if (watch == 2) { state = from; dear = 3; }
            watch = 0;
        }
        else
        {
            if (++secs > kSettle) sum += fps;
            if (secs < kJudge) return kNothing;
            after = sum / (kJudge - kSettle);
            if (watch == 1)
            {
                watch = 0;
                if (after < kDear * before)
                {
                    was = before; from = st; before = after; secs = 0; sum = 0.0; hn = 0; since = 0; watch = 2;
                    state = st - 1;
                    return kTry;
                }
            }
            else
            {
                watch = 0; hn = 0; since = 0;
                if (after >= before + 0.5 * (was - before)) { dear = from; return kKept; }     // half of what was lost is back
                state = from;                                                                    // the scene got heavier, not the filling
                return kNoGain;
            }
        }
    }
    const double mean = Mean();
    if (st > 0)
    {
        // the full rate held for a while: from Halfway by way of frame warp, which takes the half frame back slowly
        good = good << 1 | (shown >= 0.975 * full ? 1u : 0u); held++;
        const int n = kHeldFor[st];
        int k = 0; for (int i = 0; i < n; i++) k += (int)(good >> i & 1);
        if (held >= n && n - k <= n / 15) { dear = 3; Go(st - 1, fps, cap, kFull); if (st == 2) { good = ~0ull; held = kHeldFor[1] - 3; } return kFull; }
    }
    if (hn < kShort) return kNothing;
    if (st == 0)
    {
        if (Shorts(full) < kShort || dear.load() <= 1) return kNothing;
        return Go(!fg && mean < kHalfBelow * full && dear.load() > 2 ? 2 : 1, mean * fps / std::max(1.0, shown), cap, kUp);
    }
    if (since < kStay || hn < kWin) return kNothing;
    if (st == 1 && !fg && mean < kHalfBelow * full && dear.load() > 2) return Go(2, fps, cap, kUp);
    high = st == 2 && mean > kWarpAbove * full && mean < kHoldRate * full ? high + 1 : 0;
    if (high >= kStay) return Go(1, fps, cap, kDown);
    return kNothing;
}
// The settings as they are in use now, on the presenter's own copy of them (as the load pause does)
template <class S> static void Apply(S &s)
{
    if (!s.fillAuto || !s.frameWarp) return;
    s.warpInterp = 0; s.warpEven = 0; s.warpHalf = state.load() == 2;
    if (state.load() == 0) s.frameWarp = 0;
}
// and for code that reads the shared ones
template <class S> static bool Fills(const S &s) { return s.frameWarp && (!s.fillAuto || state.load() > 0); }
template <class S> static bool Half(const S &s) { return s.fillAuto ? state.load() == 2 : s.warpHalf != 0; }
template <class S> static bool Interp(const S &s) { return !s.fillAuto && s.warpInterp != 0; }
static const char *Name(int k) { return k == 2 ? "Halfway" : k == 1 ? "Frame warp, only the missing flashes" : "the last frame again"; }
}
