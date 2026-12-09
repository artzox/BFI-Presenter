// ============================================================================
// BFI Presenter -- ABL guard: the panel's window curve checked by eye (1.0.62; DX add-on and Vulkan layer)
//
// Copyright (C) 2026 artzox -- https://github.com/artzox/BFI-Presenter
// SPDX-License-Identifier: GPL-3.0-or-later
//
// t7: a comparison, not a single picture. A white window on black switches every 2 s between a small patch (10% of
// the screen) and the size being checked (25, 50, then 100%), both at the same level. The centre is lit both times:
// if the panel's own limiter cuts in at the larger size, the whole screen dims -- the centre visibly darkens each
// time the window grows. If it stays steady, the panel holds that level at that size. (t5/t6 asked whether one
// picture "got darker after it appeared": a panel that limits a full field from its first frame shows no change,
// and a full field at the budget simply looks grey next to a small bright window -- not answerable by eye.)
//
// Each size starts at the level the current curve allows for it (rounded down; never above the size before). An
// answer halves the range between the highest level seen steady and the lowest seen darkening, until they are
// within 8% (at most ~4 answers a size); the steady one is kept. So the curve only ever goes down. The 10% point is
// the reference and keeps its level. Between levels the screen is black for 2 s so the panel's limiter recovers;
// a level left unanswered for 30 s ends the check with the curve unchanged. Shown only while ReShade's window is
// closed: Enter = steady, Backspace = the centre darkened, Esc = stop.
// ============================================================================
#pragma once
#include <atomic>
#include <cmath>
#include <cstdio>
#ifdef _WIN32
#include <windows.h>
#endif

namespace ablchk
{
static const int    kSteps = 4;
static const double kArea[kSteps] = { 0.10, 0.25, 0.50, 1.00 };   // [0]: the reference patch, not checked
static const double kRest = 2.0;          // s of black before each level
static const double kSwap = 2.0;          // s each of the patch and the checked size
static const double kIdle = 30.0;         // s without an answer: the check ends, nothing changed
static const double kClose = 0.08;        // done when the darkening level is within this of the steady one
static const double kFloor = 100.0;       // nits: never below

// Read by the presenter's thread each refresh.
static std::atomic<bool>  on{false};
static std::atomic<float> areaNow{0.0f};  // share of the screen
static std::atomic<float> nitsNow{0.0f};  // the lit refresh's level (0 = black, the rest between levels)

// The check's state (the presenter's thread; the settings window reads it to show the step).
static int    step = 1;                   // the size being checked (1..3)
static double L[kSteps] = {};             // the curve's levels; the result
static double lvl = 0.0;                  // the level shown now
static double okL = 0.0, badL = 0.0;      // highest level seen steady (0 = none yet), lowest seen darkening (0 = none)
static double stepT = 0.0;                // when the current level (its rest) began
static int    answers = 0;                // for this size

// The level a curve allows for a white window of `area` (share of the screen): log-log between its points.
template <class Curve> static double LevelAt(const Curve &c, double area)
{
    if (c.n <= 0) return 0.0;
    if (area <= c.a[0]) return c.L[0];
    for (int i = 0; i + 1 < c.n; i++)
        if (area <= c.a[i + 1])
        {
            const double t = (std::log(area) - std::log(c.a[i])) / (std::log(c.a[i + 1]) - std::log(c.a[i]));
            return std::exp(std::log(c.L[i]) + t * (std::log(c.L[i + 1]) - std::log(c.L[i])));
        }
    return c.L[c.n - 1];
}

static bool Resting(double now) { return now - stepT < kRest; }
static bool ShowingBig(double now) { return !Resting(now) && std::fmod(now - stepT - kRest, 2.0 * kSwap) >= kSwap; }
static void Publish(double now)
{
    areaNow = (float)(ShowingBig(now) ? kArea[step] : kArea[0]);
    nitsNow = Resting(now) ? 0.0f : (float)lvl;
}

// The settings window's buttons arrive as commands; the check runs on the presenter's thread (Poll).
static std::atomic<int>  cmd{0};          // 1 the centre darkened, 2 steady, 3 stop
static std::atomic<int>  ended{0};        // set when the check ends: 1 done (result), 2 stopped, 3 no answer -- cleared by the settings window
static char result[128] = "";             // written before ended = 1

static void BeginSize(double now)
{
    // never above the size before (a larger window never holds more), never above the curve
    L[step] = std::fmin(L[step], L[step - 1]);
    lvl = L[step]; okL = 0.0; badL = 0.0; answers = 0;
    stepT = now;
}

template <class Curve> static void Start(const Curve &c, double now)
{
    for (int i = 0; i < kSteps; i++) L[i] = std::fmax(kFloor, std::floor(LevelAt(c, kArea[i]) / 10.0) * 10.0);   // rounded down
    step = 1;
    cmd = 0; ended = 0;
    BeginSize(now);
    Publish(now);
    on = true;
}
static void Stop(int why) { on = false; nitsNow = 0.0f; ended = why; }

// "10:L,25:L,50:L,100:L", each point at most the one before.
static void Result(char *out, size_t n)
{
    double prev = 1e9;
    out[0] = '\0';
    size_t used = 0;
    for (int i = 0; i < kSteps; i++)
    {
        const double v = std::fmin(L[i], prev);
        prev = v;
        const int w = snprintf(out + used, n - used, "%s%d:%d", i ? "," : "", (int)(kArea[i] * 100.0 + 0.5), (int)(v + 0.5));
        if (w < 0 || (size_t)w >= n - used) break;
        used += (size_t)w;
    }
}

// The answer for the level shown.
static void Answer(bool darkened, double now)
{
    answers++;
    if (darkened) badL = lvl; else okL = lvl;
    bool sizeDone = false;
    if (!darkened && badL == 0.0) sizeDone = true;                                   // steady at the curve's own level
    else if (darkened && lvl <= kFloor + 0.5) { okL = kFloor; sizeDone = true; }     // darkens even at the floor
    else if (okL > 0.0 && badL > 0.0 && badL - okL <= kClose * okL) sizeDone = true;
    if (sizeDone)
    {
        L[step] = okL > 0.0 ? okL : kFloor;
        if (++step >= kSteps) { step = kSteps - 1; Result(result, sizeof(result)); Stop(1); return; }
        BeginSize(now);
        return;
    }
    // halve the range: between the steady level (or the floor) and the darkening one
    const double lo = okL > 0.0 ? okL : kFloor;
    lvl = std::fmax(kFloor, std::floor(0.5 * (lo + badL) / 5.0) * 5.0);
    if (lvl >= badL) lvl = lo;                                                       // (rounding) settle on the steady side
    stepT = now;
}

// Each refresh, on the presenter's thread. overlay: ReShade's window is open (nothing is shown then, and the level
// waits). Keys while the check runs: Enter steady, Backspace darkened, Esc stop. true: show the window.
static bool Poll(double now, bool overlay)
{
    static bool prevEnter = false, prevBack = false, prevEsc = false;
#ifdef _WIN32
    const bool kEnter = (GetAsyncKeyState(VK_RETURN) & 0x8000) != 0;
    const bool kBack  = (GetAsyncKeyState(VK_BACK) & 0x8000) != 0;
    const bool kEsc   = (GetAsyncKeyState(VK_ESCAPE) & 0x8000) != 0;
#else
    const bool kEnter = false, kBack = false, kEsc = false;
#endif
    const bool pEnter = kEnter && !prevEnter, pBack = kBack && !prevBack, pEsc = kEsc && !prevEsc;
    prevEnter = kEnter; prevBack = kBack; prevEsc = kEsc;
    if (!on.load()) { cmd = 0; return false; }
    int c = cmd.exchange(0);                                     // the settings window's buttons
    if (!overlay)
    {
        // keys only once the window has grown to the checked size at least once
        const bool seen = now - stepT >= kRest + 2.0 * kSwap;
        if (pEsc) c = 3;
        else if (pBack && seen) c = 1;
        else if (pEnter && seen) c = 2;
    }
    if (c == 3) { Stop(2); return false; }
    if (c == 1 || c == 2) { Answer(c == 1, now); if (!on.load()) return false; }
    // ReShade's window open: the level waits, and starts again with its black rest once the window closes
    if (overlay) { stepT = now; nitsNow = 0.0f; return false; }
    if (now - stepT > kRest + kIdle) { Stop(3); return false; }
    Publish(now);
    return true;
}
} // namespace ablchk
