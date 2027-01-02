// BFI Presenter -- Even pacing paused while the graphics card is full (FrameWarpEvenPause, 1.0.80 t11; no graphics API here).
// Even pacing moves nearly every flash, and each moved flash is drawn anew: about 2 ms of GPU time against 0.3 for one shown as
// rendered (Control Resonant, 4K, RTX 5080). With room on the card that costs nothing. With the card full it comes off the game:
// 55 fps of 60 and 110-130 ms from input to GPU with it, 60 fps and 40 ms with only the missing flashes filled. So: when the game is
// short of its rate with the card full, only the missing flashes are filled, and that is kept only if the frame rate rises -- a game
// far too heavy for the card gains nothing by it and is smoother with Even pacing. The real remedy is lower settings: the window and
// the on-screen display say so. Not with the frame rate cap: there Even pacing is what makes the lower rate look even.
#pragma once
#include <algorithm>
#include <atomic>

namespace evp
{
enum Event { kNothing, kTry, kKept, kNoGain, kBack };
static std::atomic<bool> paused{false};                  // fill only the missing flashes for now
static std::atomic<int> state{0};                        // for the window: 0 not needed, 1 trying, 2 paused (it helped), 3 made no difference
static int full = 0, secs = 0, room = 0, wait = 0, hold = 0, tries = 0, backs = 0, since = 1 << 20;
static double sum = 0.0, before = 0.0, after = 0.0;
constexpr int kFull = 5, kSettle = 4, kJudge = 10, kRoom = 10;

static void Stop() { paused = false; state = 0; full = secs = room = wait = hold = tries = backs = 0; since = 1 << 20; sum = 0.0; }
// Once a second. usable: Even pacing chosen and in use (or paused by this), no hitch. target: the frame rate the game could be shown at.
static Event Tick(bool on, bool usable, double fps, double target, double gpu)
{
    if (!on) { if (state.load() || paused.load() || tries || backs) Stop(); return kNothing; }
    if (wait > 0 && --wait == 0 && state == 3) state = 0;
    if (hold > 0) hold--;
    if (since < (1 << 20)) since++;
    if (!usable || fps < 15.0 || target <= 0.0 || gpu < 0.0)     // a load, a menu: nothing to judge by
    {
        full = room = 0; sum = 0.0;
        if (state == 1) { paused = false; state = 0; }
        return kNothing;
    }
    if (state == 1)
    {
        if (++secs > kSettle) sum += fps;
        if (secs < kJudge) return kNothing;
        after = sum / (kJudge - kSettle); sum = 0.0; full = 0;
        if (after >= 1.04 * before || (after >= 0.98 * target && after >= 1.02 * before))
        {
            // back to a full card soon after the last return: Even pacing itself fills it here, so the next return waits longer
            if (since < 60) backs++; else backs = 0;
            state = 2; room = 0; hold = std::min(900, 30 << std::min(5, backs));
            return kKept;
        }
        paused = false; state = 3; wait = std::min(1200, 120 << std::min(4, tries++));
        return kNoGain;
    }
    if (state == 2)                                              // back when there is room for the flashes it moves
    {
        room = gpu < 85.0 && fps >= 0.97 * target ? room + 1 : 0;
        if (hold > 0 || room < kRoom) return kNothing;
        paused = false; state = 0; full = 0; sum = 0.0; since = 0;
        return kBack;
    }
    if (wait > 0 || !(gpu >= 96.0 && fps < 0.97 * target)) { full = 0; sum = 0.0; return kNothing; }
    sum += fps;
    if (++full < kFull) return kNothing;
    before = sum / full; sum = 0.0; secs = 0;
    paused = true; state = 1;
    return kTry;
}
}
