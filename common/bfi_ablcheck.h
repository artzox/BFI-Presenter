// ============================================================================
// BFI Presenter -- ABL guard: the panel's window curve checked by eye (1.0.62; DX add-on and Vulkan layer)
//
// Copyright (C) 2026 artzox -- https://github.com/artzox/BFI-Presenter
// SPDX-License-Identifier: GPL-3.0-or-later
//
// A white window on black at 10, 25, 50 and 100% of the screen, its lit refresh at the level the guard's window
// curve allows for that size. The user watches each for a few seconds and answers: it dimmed (the panel's own
// limiter cut in -- that point is lowered by 15% and shown again) or it held (the next size). The result only ever
// lowers the curve: each point starts at the current curve's level and can only go down. Nothing outside the
// presenter is used. Between steps the screen is black for 2 s so the panel's limiter recovers; a step left
// unanswered for 30 s ends the check with the curve unchanged.
// ============================================================================
#pragma once
#include <atomic>
#include <cmath>
#include <cstdio>

namespace ablchk
{
static const int    kSteps = 4;
static const double kArea[kSteps] = { 0.10, 0.25, 0.50, 1.00 };
static const double kRest = 2.0;          // s of black before each window
static const double kIdle = 30.0;         // s without an answer: the check ends, nothing changed
static const double kStepDown = 0.85;     // "it dimmed": the level times this
static const double kFloor = 100.0;       // nits: never below

// Read by the presenter's thread each refresh.
static std::atomic<bool>  on{false};
static std::atomic<float> areaNow{0.0f};  // share of the screen
static std::atomic<float> nitsNow{0.0f};  // the lit refresh's level (0 = black, between steps)

// The settings window's state (its thread only).
static int    step = 0;
static double L[kSteps] = {};
static double stepT = 0.0;                // when the current step (its rest) began
static int    lowered[kSteps] = {};       // how many times each point was lowered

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

static void Publish(double now)
{
    const bool rest = now - stepT < kRest;
    areaNow = (float)kArea[step];
    nitsNow = rest ? 0.0f : (float)L[step];
}

template <class Curve> static void Start(const Curve &c, double now)
{
    for (int i = 0; i < kSteps; i++) { L[i] = std::floor(LevelAt(c, kArea[i]) / 10.0) * 10.0; lowered[i] = 0; }   // rounded down
    step = 0; stepT = now;
    Publish(now);
    on = true;
}
static void Stop() { on = false; nitsNow = 0.0f; }

// Each frame of the settings window: the rest ends, an unanswered step ends the check. false: it ended unanswered.
static bool Tick(double now)
{
    if (!on.load()) return true;
    if (now - stepT > kRest + kIdle) { Stop(); return false; }
    Publish(now);
    return true;
}
static bool Resting(double now) { return now - stepT < kRest; }

// The answer for the window shown. true: the check is done (Result gives the curve).
static bool Answer(bool dimmed, double now)
{
    if (dimmed)
    {
        L[step] = std::fmax(kFloor, std::floor(L[step] * kStepDown / 10.0 + 0.5) * 10.0);
        lowered[step]++;
    }
    else step++;
    stepT = now;
    if (step >= kSteps) { Stop(); return true; }
    // a larger window never holds more than a smaller one did
    if (!dimmed && step > 0) L[step] = std::fmin(L[step], L[step - 1]);
    Publish(now);
    return false;
}

// The checked curve, "10:L,25:L,50:L,100:L", each point at most the one before.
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
} // namespace ablchk
