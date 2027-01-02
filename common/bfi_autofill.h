// BFI Presenter -- how flashes without a new frame are filled, chosen while playing (FrameWarpFillAuto, 1.0.80 t54; no graphics API here).
//   0 Repeat      the game has a new frame for every flash: nothing extra runs
//   1 Frame warp  a few are missing: only those are filled, with the last frame moved on; the others stay as rendered, no delay
//   2 Halfway     many are missing: filling only the gaps then mixes moved and rendered frames every few flashes, which judders
// Replayed on 270 minutes of recorded play: 6 short seconds of the last 10 start it, 20 at the full rate end it (t55; a whole minute in t54:
// as many switches, and any few short seconds kept it going) -- 93 % of the short seconds filled. Seconds with a hitch or a load aren't judged.
// Drawing costs the graphics card something: a game that would just hold the full rate alone can be kept below it by the filling. Where the
// card is full and the rate not far off, the last frame is repeated for a few seconds to see -- after 40 seconds, then less and less often --
// and only a game that then does hold the full rate stays there. (t54-t57 gave the filling up for good where the game merely was faster
// without it: Hellraiser, 52 fps against 47, and no fill any more when it fell further.)
// 1.1.0 t74: only with the game's own motion vectors. Halfway can't be drawn without them, and frame warp from the motion measured from the
// picture bends what moves by itself: nobody should get that without choosing it. Where a game gives none (or frame generation runs and its
// vectors aren't used with it) the last frame is repeated, and the filling comes back as it was when they do -- a menu, a load.
#pragma once
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>

namespace afill
{
enum Event { kNothing, kUp, kDown, kFull, kTry, kKept, kNoGain, kStart, kFgOn, kFgOff, kNoVec, kVec };
enum Vec { kNone = 0, kOk = 1, kUnusable = -1 };          // the game's motion vectors: none seen, there, seen but not usable
static std::atomic<int> state{0};                        // 0 repeat, 1 frame warp (only the missing), 2 Halfway
constexpr int kWin = 10, kShort = 6, kStay = 20, kLight = 8;
constexpr int kTryAfter = 40, kTryMost = 960, kTrySettle = 3, kTrySecs = 9;    // a try without the filling: when, at most every, its first seconds left out, its length
constexpr int kHeldFor[3] = { 0, 15, 20 };               // so many of the last seconds at the full rate, one in fifteen may be short
constexpr double kHoldRate = 0.95, kHalfBelow = 0.83, kWarpAbove = 0.88, kTryAbove = 0.75;
static double hist[kWin] = {};
static uint64_t good = 0;                                // the last 64 judged seconds, 1: at the full rate
static int hn = 0, held = 0, high = 0, since = 0;
static int back = -1, secs = 0, bad = 0, busy = 0, wait = kTryAfter;   // back: the way of filling to return to while the try lasts (-1: none)
static bool on = false, fgWas = false;
constexpr int kVecGone = 5, kVecWait = 60;                // so many seconds without them end the filling; one with unusable ones is tried again after
static int gone = 0, again = 0, wait2 = 0, nextWait = kVecWait;   // seconds without; how it was filled then; seconds to the next try, and the wait after that
static std::atomic<bool> none{false};                   // nothing is filled for want of them (the settings window)

static void Go(int to) { state = to; since = hn = held = high = busy = 0; good = 0; back = -1; }
static void Stop() { Go(0); wait = kTryAfter; on = false; gone = again = wait2 = 0; nextWait = kVecWait; none = false; }
static double Mean() { const int n = std::min(hn, kWin); double a = 0.0; for (int i = 0; i < n; i++) a += hist[i]; return n ? a / n : 0.0; }
static int Shorts(double full) { int k = 0; for (int i = 0; i < std::min(hn, kWin); i++) k += hist[i] < kHoldRate * full; return k; }
// Once a second. chosen: Automatic chosen and BFI on. ok: a second to judge by. shown: flashes with a new frame; full: flashes a second.
// fg: frame generation runs: it makes the frames itself, Halfway stays out of it. fps: the game's rate; gpu: the card's load, below 0 not
// known; cap: the rate the game is held to. start: how this game's last session ended.
static Event Tick(bool chosen, bool ok, double shown, double full, double fps, double gpu, double cap, int start, bool fg = false, int vec = kOk)
{
    if (!chosen) { if (on) Stop(); return kNothing; }
    if (!on)
    {
        Stop(); on = true; fgWas = fg;
        if (start > 0 && !fg && vec != kOk) again = std::min(2, start);
        else if (start > 0 && !fg) { state = std::min(2, start); return kStart; }
    }
    // (whether they can be used shows only while something is filled: seen is enough to begin)
    if (wait2 > 0) wait2--;
    const bool have = vec == kOk || (vec == kUnusable && state.load() == 0 && back < 0 && wait2 == 0);
    if (!have)
    {
        gone++; hn = busy = 0;
        if (state.load() > 0 || back > 0)
        {
            if (gone < kVecGone) return kNothing;
            again = back > 0 ? back : state.load();
            if (vec == kUnusable) { wait2 = nextWait; nextWait = std::min(960, 2 * nextWait); }
            Go(0); none = true;
            return kNoVec;
        }
        if (gone >= 3) none = true;
        return kNothing;
    }
    gone = 0; none = false;
    if (again > 0)
    {
        const int a = again; again = 0;
        if (!fg && fg == fgWas) { Go(a); return kVec; }
    }
    if (fg != fgWas)
    {
        // t55: frame generation switched on or off changes everything the choice rests on: judged anew, from the last frame again
        fgWas = fg; wait = kTryAfter;
        const bool was0 = state.load() == 0 && back < 0;
        Go(0);
        return was0 ? kNothing : fg ? kFgOn : kFgOff;
    }
    if (!ok || full <= 0.0 || shown < 0.33 * full)
    {
        if (back > 0) { Go(back); return kNoGain; }      // a load or a hitch in the middle of a try
        hn = busy = 0;
        return kNothing;
    }
    if (back > 0)
    {
        // the try: over at once when the game is clearly short without the filling too
        secs++;
        if (secs > kTrySettle && shown < kHoldRate * full) bad++;
        if (bad >= 2) { wait = std::min(kTryMost, 2 * wait); Go(back); return kNoGain; }
        if (secs < kTrySecs) return kNothing;
        Go(0); wait = std::min(kTryMost, 2 * wait);
        return kKept;
    }
    hist[hn % kWin] = shown; hn = hn >= 1000 * kWin ? kWin : hn + 1;
    since++;
    const int st = state.load();
    const double mean = Mean();
    if (st == 0)
    {
        if (hn < kShort || Shorts(full) < kShort) return kNothing;
        Go(!fg && mean < kHalfBelow * full ? 2 : 1);
        return kUp;
    }
    // the full rate held for a while: from Halfway by way of frame warp, which takes the half frame back slowly
    good = good << 1 | (shown >= 0.975 * full ? 1u : 0u); held++;
    const int n = kHeldFor[st];
    int k = 0; for (int i = 0; i < n; i++) k += (int)(good >> i & 1);
    if (held >= n && n - k <= n / 15)
    {
        wait = kTryAfter; Go(st - 1);
        if (st == 2) { good = ~0ull; held = kHeldFor[1] - 3; }
        return kFull;
    }
    // is it the filling that keeps the game from the full rate? Only where the card is full and no cap holds the game
    const bool full_ = gpu >= 93.0 && !(cap > 0.0 && cap < 0.99 * full) && mean >= kTryAbove * full && mean < kHoldRate * full;
    busy = full_ ? busy + 1 : std::max(0, busy - 3);
    if (busy >= wait) { const int b = st; Go(0); back = b; secs = bad = 0; return kTry; }
    if (hn < kWin) return kNothing;
    if (st == 1 && since >= (mean < 0.78 * full ? kWin : kStay) && !fg && mean < kHalfBelow * full) { const int b = busy; Go(2); busy = b; return kUp; }
    // (t59: above it at all, and a short second takes two off instead of all: a game at 55 stayed at Halfway for minutes)
    high = st == 2 && shown > kWarpAbove * full ? high + 1 : std::max(0, high - 2);
    if (high >= kLight && mean > kWarpAbove * full) { const int b = busy; Go(1); busy = b; return kDown; }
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
