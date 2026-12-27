// BFI Presenter -- which rendered frame a frame shown with frame generation belongs to (1.0.80 t8; no graphics API here).
// Frame generation shows K frames per rendered one: the generated ones between N - 1 and N, then N itself. Frame warp needs to know
// which is which: the game's vectors are for N, and a frame half a step off cuts the picture at the wrong edges. Going by time (the
// newest frame the GPU has finished) is right or wrong by a few milliseconds: Control Resonant looked clean in one run, and tore
// buildings apart in the next. So the pictures decide: N as shown is the upscaler's output for N; a generated one is no output's.
// A strip of each is read back, and a shown frame that clearly matches one output fixes the count for all that follow, as the
// order never changes: shown frame k is q = k + c, of rendered frame N = ceil(q / K), K x N - q shown frames short of it.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace fgm
{
static const int kGW = 160, kGH = 16;                    // the strip, in blocks
struct Strip { uint64_t id = 0; bool ok = false; float v[kGW * kGH]; };

static inline float Half(uint32_t h)                     // 16-bit float, no sign needed here
{
    const uint32_t e = (h >> 10) & 31u, m = h & 1023u;
    if (h & 0x8000u) return 0.0f;
    if (e == 0) return (float)m * 5.9604645e-8f;
    if (e == 31) return 65504.0f;
    const uint32_t u = (e + 112u) << 23 | m << 13; float f; memcpy(&f, &u, 4); return f;
}
static inline float Small(uint32_t v, int mant)          // the 11- and 10-bit floats
{
    const uint32_t e = v >> mant, m = v & ((1u << mant) - 1u);
    if (e == 0) return (float)m / (float)(1 << mant) * 6.1035156e-5f;
    if (e == 31) return 65024.0f;
    const uint32_t u = (e + 112u) << 23 | m << (23 - mant); float f; memcpy(&f, &u, 4); return f;
}
enum Kind { kNone, kR11G11B10F, kRGBA16F, kRGB10, kRGBA8 };
static inline float Level(const uint8_t *p, Kind k)      // brightness, roughly as seen (a logarithm for linear pictures)
{
    uint32_t t;
    switch (k)
    {
    case kR11G11B10F: memcpy(&t, p, 4); return std::log2(0.01f + 0.25f * Small(t & 2047u, 6) + 0.65f * Small((t >> 11) & 2047u, 6) + 0.1f * Small(t >> 22, 5));
    case kRGBA16F: { uint16_t h[3]; memcpy(h, p, 6); return std::log2(0.01f + 0.25f * Half(h[0]) + 0.65f * Half(h[1]) + 0.1f * Half(h[2])); }
    case kRGB10: memcpy(&t, p, 4); return (0.25f * (float)(t & 1023u) + 0.65f * (float)((t >> 10) & 1023u) + 0.1f * (float)((t >> 20) & 1023u)) / 1023.0f;
    case kRGBA8: return (0.25f * p[0] + 0.65f * p[1] + 0.1f * p[2]) / 255.0f;
    default: return 0.0f;
    }
}
// From w x h texels to blocks, then only what differs from its surroundings, scaled to unit length.
static inline void Make(Strip &s, const uint8_t *data, size_t pitch, int w, int h, int bpp, Kind k)
{
    static thread_local float g[kGW * kGH], a[kGW * kGH];
    const int bw = w / kGW, bh = h / kGH;
    s.ok = false;
    if (bw < 1 || bh < 1) return;
    const int sx = std::max(1, bw / 2), sy = std::max(1, bh / 2);
    for (int y = 0; y < kGH; y++)
        for (int x = 0; x < kGW; x++)
        {
            float t = 0.0f; int n = 0;
            for (int j = 0; j < bh; j += sy)
                for (int i = 0; i < bw; i += sx) { t += Level(data + (size_t)(y * bh + j) * pitch + (size_t)(x * bw + i) * bpp, k); n++; }
            g[y * kGW + x] = t / (float)n;
        }
    for (int y = 0; y < kGH; y++)
        for (int x = 0; x < kGW; x++)
        {
            float t = 0.0f; int n = 0;
            for (int j = std::max(0, y - 1); j <= std::min(kGH - 1, y + 1); j++)
                for (int i = std::max(0, x - 4); i <= std::min(kGW - 1, x + 4); i++) { t += g[j * kGW + i]; n++; }
            a[y * kGW + x] = g[y * kGW + x] - t / (float)n;
        }
    // single strong edges (a lamp, HUD text) don't decide alone
    double q = 0.0;
    for (float v : a) q += (double)v * v;
    const float lim = 3.0f * (float)std::sqrt(q / (kGW * kGH));
    if (!(lim > 1e-5f)) return;
    q = 0.0;
    for (int i = 0; i < kGW * kGH; i++) { s.v[i] = std::max(-lim, std::min(lim, a[i])); q += (double)s.v[i] * s.v[i]; }
    const float u = (float)(1.0 / std::sqrt(q));
    for (float &v : s.v) v *= u;
    s.ok = true;
}
static inline double Alike(const Strip &a, const Strip &b)
{
    double t = 0.0;
    for (int i = 0; i < kGW * kGH; i++) t += (double)a.v[i] * b.v[i];
    return t;
}
// Which of the outputs this shown frame is, 0 = none clearly (a generated one, a still picture, nothing to go by).
static inline uint64_t Match(const Strip &f, const Strip *out, int n, double *best = nullptr, double *second = nullptr)
{
    double b = -1.0, c = -1.0; uint64_t id = 0; int cnt = 0;
    for (int i = 0; i < n; i++)
    {
        if (!out[i].ok) continue;
        cnt++;
        const double a = Alike(f, out[i]);
        if (a > b) { c = b; b = a; id = out[i].id; } else if (a > c) c = a;
    }
    if (best) *best = b;
    if (second) *second = c;
    return cnt >= 2 && b >= 0.75 && c < 0.8 && 1.0 - b < 0.25 * (1.0 - c) ? id : 0;
}
// 1.0.80 t20: without frame generation: is the shown frame the rendered one it was taken for, or the one after it? Decided over a second or
// two of movement: how alike it is to the upscaler's outputs for both. 0 not known yet, 1 the one it was taken for, 2 the one after.
struct Late
{
    double a = 0.0, b = 0.0; int n = 0, need = 12;      // (fewer once it has been one left over before)
    void Reset() { a = b = 0.0; n = 0; }
    int Add(double own, double next)
    {
        if (std::fabs(own - next) < 0.05) return 0;      // hardly any movement between them
        a = a * 0.95 + own; b = b * 0.95 + next;
        if (++n < need) return 0;
        const double m = 0.05 * std::min(n, 20);
        return b > a + m ? 2 : a > b + m ? 1 : 0;
    }
};
// 1.0.80 t23: a rendered frame the game never shows (one every second or so in Hellraiser with a full graphics card) leaves its upscaler call in
// the queue at once: one call waiting at every Present until then, two from there on. The pictures (Late) took a second or more to see it. So:
// two in a row with two waiting, after at least four with one -- the older one is dropped, and the pictures check it (against the call dropped).
// A Present that is only late is followed by one with a single call waiting again.
struct Left
{
    int ones = 0, twos = 0;
    void Reset() { ones = twos = 0; }
    bool Add(int waiting)                                // at each Present, before it takes its call: true = drop the older one
    {
        if (waiting <= 0) { Reset(); return false; }
        if (waiting == 1) { ones = std::min(ones + 1, 1000); twos = 0; return false; }
        if (++twos < 2) return false;
        const bool drop = twos == 2 && ones >= 4;
        ones = 0;
        return drop;
    }
};
// The count: shown frame k + c counts K to each rendered frame.
struct Count
{
    bool on = false; int64_t c = 0;
    int64_t cand = 0; int votes = 0;
    int moved = 0;                                       // how often a fixed count had to change
    void Reset() { on = false; votes = 0; }
    void Vote(int K, uint64_t k, uint64_t N)
    {
        const int64_t v = (int64_t)K * (int64_t)N - (int64_t)k;
        if (on && v == c) { votes = 0; return; }
        if (votes > 0 && v == cand) votes++; else { cand = v; votes = 1; }
        if (votes >= 2) { if (on) moved++; on = true; c = v; votes = 0; }
    }
    // rendered frame and how many shown frames short of it
    bool Of(int K, uint64_t k, uint64_t &N, int &lag) const
    {
        const int64_t q = (int64_t)k + c;
        if (!on || K < 2 || q < 1) return false;
        N = (uint64_t)((q + K - 1) / K); lag = (int)((int64_t)K * (int64_t)N - q);
        return true;
    }
};
}
