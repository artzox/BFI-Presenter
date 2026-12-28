// ============================================================================
// BFI Presenter -- frame warp clock (shared by the DX add-on; no graphics API here)
//
// Copyright (C) 2026 artzox -- https://github.com/artzox/BFI-Presenter
// SPDX-License-Identifier: GPL-3.0-or-later
//
// A game that can't hold the strobe rate (54 fps against a 60 Hz strobe) leaves strobe cycles without a new frame:
// the presenter lights the last frame again, and the picture stands still for one flash and then jumps -- stutter.
// Frame warp fills those cycles: the last frame is shown moved ahead along its own motion (measured on the GPU
// between the last two frames), so nothing is held back and no latency is added -- unlike frame generation, which
// waits for the next frame to interpolate.
//
// This clock decides, once per strobe cycle, HOW FAR ahead of the newest frame the picture is shown, in game frames
// ("ahead": 0 = the frame as rendered, 0.5 = half way to where the next frame is expected).
//
// Frames are shown as rendered; only a cycle without a new frame shows the last one moved ahead, half way for a
// single missing frame (steps 1, 1, 0.5, 0.5, 1 ... instead of 1, 1, 0, 1, 1). (Test builds t1-t2 also had an "even
// pacing" mode that moved every frame a little; it moved frames that were fine, so it was dropped.)
// ============================================================================
#pragma once
#include <cmath>
#include <cstdint>

// 1.0.73: how far ahead Even pacing has to go at a steady rate below the strobe's (r game frames per cycle). With r = p/q
// (lowest terms) the cycles between two frames step through q places, the furthest 1 - 1/q ahead: 0.667 at 40 fps on a
// 60 Hz strobe (2/3), 0.75 at 45 (3/4), 0.917 at 35 (7/12); a rate that is no simple fraction comes close to 1. A lower
// Furthest ahead clipped it and the steps on screen went uneven (Vulkan t4-t5, 40 and 35 fps: judder). At the frame
// rate cap the limit is raised to this (at most 1 frame).
static inline double WarpEvenNeed(double r)
{
    // t9 (Vulkan) / t9 (DX): 1 - 1/q holds only when the repeated cycle falls on the frame shown as rendered; it can fall
    // on any of the q places, and then needs up to one frame less a step (Uncharted at 45 fps: a frame shown 0.24 ahead
    // repeated, needing 0.99, clipped at 0.77 -- steps of 0.53 then 0.75). So at the frame rate cap: up to one frame.
    return (r > 0.05 && r < 1.0) ? 1.0 : 0.0;
}

struct WarpClock
{
    // --- state
    static const int kHist = 96;
    uint64_t histId[kHist] = {};
    double   histT[kHist] = {};
    int      histN = 0, histAt = 0;
    uint64_t lastId = 0;
    double   lastNewT = 0.0;
    double   ahead = 0.0;        // position shown, in game frames past the newest frame
    double   rate = 0.0;         // game frames per strobe cycle (0 = not known yet)
    int      repeats = 0;        // cycles in a row without a new frame
    bool     engaged = false;
    double   low = 0.0;          // 1.0.80 t25: how far behind the newest frame it may go (below 0: Halfway, where that can be drawn)
    double   hint = 0.0, hintUntil = 0.0;   // 1.0.74: a rate just set by the automatic frame rate cap, used before it can be measured

    void Reset()
    {
        histN = histAt = 0;
        lastId = 0; lastNewT = 0.0; ahead = 0.0; rate = 0.0; repeats = 0; engaged = false;
    }

    // The game's frames per strobe cycle, from the frames presented in the last second (ids count the frames that
    // were never shown too, so a game faster than the strobe reads above 1).
    void Measure(double now, double cycleSec)
    {
        rate = 0.0;
        if (histN < 8 || cycleSec <= 0.0) return;
        const int newest = (histAt + kHist - 1) % kHist;
        int oldest = newest;
        for (int i = 1; i < histN; i++)
        {
            const int k = (histAt + kHist - 1 - i) % kHist;
            if (histT[newest] - histT[k] > 1.0) break;
            oldest = k;
        }
        const double span = histT[newest] - histT[oldest];
        const double n = (double)(histId[newest] - histId[oldest]);
        if (n < 6.0 || span < 0.2 || now - histT[newest] > 0.5) return;
        rate = cycleSec * n / span;
    }

    // Once per strobe cycle, at its start. id: the frame the cycle shows; frameT: when the game presented it;
    // now: the pick; cycleSec: one strobe cycle. Returns how far ahead of that frame to show it (game frames).
    // mode: 0 off, 1 fill missing frames, 2 even pacing (1.0.44: only where the game's own motion is used --
    // every cycle shows the picture where the game's motion is at that moment).
    double Cycle(int mode, uint64_t id, double frameT, double now, double cycleSec, double maxAhead, double minRate)
    {
        const bool on = mode != 0;
        const bool isNew = id != lastId;
        double step = 0.0;
        if (isNew)
        {
            const bool jump = lastId == 0 || id < lastId || id - lastId > 16 || frameT - lastNewT > 0.5;
            step = jump ? 1.0e9 : (double)(id - lastId);
            if (jump) { histN = histAt = 0; }
            histId[histAt] = id; histT[histAt] = frameT;
            histAt = (histAt + 1) % kHist;
            if (histN < kHist) histN++;
            lastId = id; lastNewT = frameT;
            repeats = 0;
            Measure(now, cycleSec);
        }
        else repeats++;

        // 1.0.71: a margin below the limit before it stops. Riven at 24-25 fps of 60 strobe cycles read 39-41% against a
        // limit of 40% and frame warp went on and off every few seconds: once on, it stays on down to 5 points under it.
        const double floorRate = engaged ? minRate - 0.05 : minRate;
        engaged = on && rate >= floorRate && rate > 0.0 && rate <= 2.5 && maxAhead > 0.0;
        if (!engaged)
        {
            if (isNew) ahead = 0.0;                        // never backward: the offset goes as the next frame arrives
            return ahead;
        }
        // Even pacing (as test builds t1-t2, with the game's motion now): the position on screen moves on by the game's
        // frames per cycle each cycle (0.95 at 57 fps), a new frame taking its own step off, so every step on screen is
        // the same. While frames have stopped coming (a hitch, loading) the picture waits at the limit.
        // A game that holds the strobe rate (or a whole multiple of it) still has frames that land on the pick: one
        // repeated, the next skipped (Jusant at 60 of 60, 1-5 a second). Filling only the repeat gave steps of 1, 0.5,
        // 1.5, 1; here the rate is taken as exactly that multiple, so the repeat moves on a whole frame and the skip takes
        // it back (1, 0.9, 1.1, 1), and the offset settles quickly (no measuring error to carry): frames that arrive in
        // time stay as rendered.
        const bool locked = rate > 0.9 && std::fabs(rate - std::floor(rate + 0.5)) < 0.012;
        if (mode == 2)
        {
            // 1.0.74: right after the automatic frame rate cap changes its rate the last second's measure is the old one -- the
            // new rate is used until it has been measured
            const double r = (now < hintUntil && hint > 0.0) ? hint : locked ? std::floor(rate + 0.5) : rate;
            double a = ahead + r - step;
            a *= locked || a < 0.0 ? 0.9 : 0.99;           // settles back toward the frames as rendered (measuring errors)
            if (a < low) a = low;
            if (a > maxAhead) a = maxAhead;
            if (!isNew && a < ahead) a = ahead;            // no step backward on a cycle without a new frame
            ahead = a;
            return ahead;
        }
        if (isNew) return ahead = 0.0;                     // frames are shown as rendered
        // n-th cycle in a row without a frame, of the N the frame rate predicts: n / (N + 1) of the way.
        int N = (int)std::floor(1.0 / rate + 0.5) - 1;
        if (N < 1) N = 1;
        const int n = repeats < N ? repeats : N;           // a stall: stay where the last expected fill was
        double a = (double)n / (double)(N + 1);
        if (a > maxAhead) a = maxAhead;
        if (a > ahead) ahead = a;
        return ahead;
    }
};

// 1.0.80 t25, Halfway (FrameWarpHalfway): every flash shown half a game frame later than Even pacing would. The part of the time between two
// frames that comes out before the newest one is then drawn between the two (nothing guessed), and past it the newest is moved half a frame
// at most instead of a whole one. On recorded camera movement (Hellraiser, Oblivion, 36-48 fps) that left a quarter of frame warp's misses
// for 11-14 ms. Near the strobe rate there is nothing to gain, so it goes back to the frames as rendered, slowly, without a jump.
// t29: at half the strobe rate (30 fps at a 60 Hz strobe) every other flash fell on the frame as rendered and the ones between half way to
// it: whatever wasn't perfect half way came and went 30 times a second (Oblivion: flicker at 30, none at 36). There it is 3/4 of a frame
// later: both flashes are drawn between two frames, at 1/4 and 3/4, equally far from a rendered one. And when the clock stops for a moment
// (a hitch, the rate too low) the place is kept for 3 s: sliding out and in again was a jolt of its own.
// t34: past the newest frame the move goes on at the speed of the last one, and nothing in it tells of a stop: a camera that stops from one
// frame to the next was shown up to half a step too far and came back (Exodus at 40 fps: 195 pixels; 12 times a minute). The faster it
// turns, the further. So while it turns fast every flash is up to 0.4 of a frame later still, nearly all of them between two frames, and it goes back
// slowly afterwards. On six recorded sessions: 4-13 such steps back a minute became 0-2, for 4 ms more on average (up to 10 in a turn).
static inline double HalfTurn(double px)                     // px: the camera's step per game frame, in pixels of a 4K picture
{ return px <= 20.0 ? 0.0 : px >= 50.0 ? 1.0 : (px - 20.0) / 30.0; }
struct HalfLater
{
    double back = 0.0;                                       // how much later, in game frames
    double to = 0.0;
    double turn = 0.0;                                       // of it, for a fast camera (t34)
    int    atHalf = 0, off = 0;                              // cycles in a row at half the strobe rate; with the clock stopped
    double At(bool on, bool engaged, double rate, double ahead, double fast = 0.0)   // once per strobe cycle: the place shown, from the newest frame (below 0: before it)
    {
        const bool q = to > 0.6;
        if (!on) { to = 0.0; atHalf = off = 0; }
        else if (engaged)
        {
            off = 0;
            atHalf = std::fabs(rate - 0.5) < (q ? 0.03 : 0.015) ? (atHalf < 60 ? atHalf + 1 : 60) : atHalf > 0 ? atHalf - (q ? 1 : 2) : 0;
            const bool half = q ? atHalf > 0 : atHalf >= 60;
            to = rate > 0.0 && rate < (back > 0.25 ? 0.985 : 0.95) ? (half ? 0.75 : 0.5) : 0.0;
        }
        else if (++off > 180) { to = 0.0; atHalf = 0; }
        back = back < to ? std::fmin(to, back + 0.01) : std::fmax(to, back - 0.01);
        const double tt = to > 0.4 && to < 0.6 && engaged ? 0.4 * fast : 0.0;   // (at half the strobe rate every flash is between two frames already)
        turn = turn < tt ? std::fmin(tt, turn + 0.1) : std::fmax(tt, turn - 0.01);
        const double a = std::fmax(ahead - back - turn, -1.0 + 1.0 / 64.0);
        return std::fabs(a) < 1.0 / 64.0 ? 0.0 : a;
    }
};

// t29: how low the game may go at the automatic cap (game frames per strobe cycle; the clock stops 0.05 below). It was 0.45 with the lowest
// step at 0.5: Oblivion at 19-26 fps went in and out of frame warp for 30 s. Halfway moves nothing further than half a frame, so it goes on
// down to 15 fps of 60; frame warp alone to 20.
static inline double WarpAutoFloor(bool halfway) { return halfway ? 0.30 : 0.38; }
