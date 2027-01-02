// common/bfi_lens.h -- where a pixel of the finished frame comes from in the frame the game drew (1.0.80 t46).
//
// A lens or a curved screen in ReShade's effects (or in the game's last pass) bends the picture. The HUD layer's mask is made from the
// game's own frames, from before that: in God of War 2018 with a lens effect it lay up to 18 pixels beside the HUD that is shown, near
// the edges, so part of the HUD moved with the scene. Measured here from one frame before and after: blocks of the finished picture are
// looked for in the earlier one, on a thread of its own, at half size. No Windows in this file: the test runs it anywhere.
#pragma once
#include <cmath>
#include <vector>
#include <algorithm>
#include <cstring>

namespace lens
{
constexpr int NX = 33, NY = 19;
struct Map { float d[NY][NX][2] = {}; float most = 0.0f; };     // pixels of the full frame: finished pixel p comes from p + d

struct Plane { int w = 0, h = 0; std::vector<float> v; };
inline void Box(Plane &p, int r)                                 // box blur, both ways, edges held
{
    std::vector<float> t(p.v.size()); const float k = 1.0f / (2 * r + 1);
    for (int y = 0; y < p.h; y++)
    {
        const float *s = &p.v[(size_t)y * p.w]; float *o = &t[(size_t)y * p.w]; float a = 0.0f;
        for (int x = -r; x <= r; x++) a += s[std::min(std::max(x, 0), p.w - 1)];
        for (int x = 0; x < p.w; x++) { o[x] = a * k; a += s[std::min(x + r + 1, p.w - 1)] - s[std::max(x - r, 0)]; }
    }
    std::vector<float> a((size_t)p.w, 0.0f);
    for (int y = -r; y <= r; y++) { const float *s = &t[(size_t)std::min(std::max(y, 0), p.h - 1) * p.w]; for (int x = 0; x < p.w; x++) a[x] += s[x]; }
    for (int y = 0; y < p.h; y++)
    {
        float *o = &p.v[(size_t)y * p.w];
        const float *n = &t[(size_t)std::min(y + r + 1, p.h - 1) * p.w], *l = &t[(size_t)std::max(y - r, 0) * p.w];
        for (int x = 0; x < p.w; x++) { o[x] = a[x] * k; a[x] += n[x] - l[x]; }
    }
}
inline void Prepare(Plane &p)                                    // shapes only: scanlines, grain and brightness taken out
{
    Box(p, 1); Box(p, 1); Box(p, 1);
    Plane q = p; Box(q, 10); Box(q, 10);
    for (size_t i = 0; i < p.v.size(); i++) p.v[i] -= q.v[i];
}
// how alike the block of a around (cx, cy) and the one of b at +(dx, dy) are, -1 .. 1
inline float Alike(const Plane &a, const Plane &b, int cx, int cy, int dx, int dy, int R)
{
    const int x0 = std::max(std::max(cx - R, 0), -dx), x1 = std::min(std::min(cx + R, a.w), b.w - dx);
    const int y0 = std::max(std::max(cy - R, 0), -dy), y1 = std::min(std::min(cy + R, a.h), b.h - dy);
    if ((x1 - x0) * 2 < R * 2 - 40 || (y1 - y0) * 2 < R * 2 - 40) return -1.0f;
    float ab = 0.0f, aa = 0.0f, bb = 0.0f;
    for (int y = y0; y < y1; y += 2)
    {
        const float *p = &a.v[(size_t)y * a.w], *q = &b.v[(size_t)(y + dy) * b.w + dx];
        float s = 0.0f, t = 0.0f, u = 0.0f;
        for (int x = x0; x < x1; x += 2) { s += p[x] * q[x]; t += p[x] * p[x]; u += q[x] * q[x]; }
        ab += s; aa += t; bb += u;
    }
    const float n = (float)((x1 - x0) * (y1 - y0)) * 0.25f;
    if (aa < n * 1e-6f || bb < n * 1e-6f) return -1.0f;           // nothing to see there
    return ab / std::sqrt(aa * bb);
}
struct Sum { float d[NY][NX][2] = {}; float n[NY][NX] = {}; int frames = 0, gone = 0; };

// One frame: a the finished picture, b the earlier one (prepared), half the frame's size. The blocks found, added to s.
// x0, y0, W, H: where the planes lie in the whole frame at half size (the test's captures are a part of it)
inline int Look(const Plane &a, const Plane &b, Sum &s, const volatile bool *stop = nullptr, int x0 = 0, int y0 = 0, int W = 0, int H = 0)
{
    if (!W) { W = a.w; H = a.h; }
    const int R = std::max(20, H / 30), S = std::max(8, H / 54);   // block and search: 36 and 20 of 1080 lines
    int found = 0, moved = 0;
    for (int j = 0; j < NY; j++)
        for (int i = 0; i < NX; i++)
        {
            const int cx = (int)((i + 0.5f) * W / NX) - x0, cy = (int)((j + 0.5f) * H / NY) - y0;
            if (stop && *stop) return -1;
            if (cx < 0 || cy < 0 || cx >= a.w || cy >= a.h) continue;
            float best = -1.0f; int bx = 0, by = 0;
            for (int dy = -S; dy <= S; dy += 2)
                for (int dx = -S; dx <= S; dx += 2) { const float v = Alike(a, b, cx, cy, dx, dy, R); if (v > best) { best = v; bx = dx; by = dy; } }
            if (best < 0.6f) continue;
            for (int k = 0; k < 2; k++)
            {
                const int ox = bx, oy = by;
                for (int dy = -1; dy <= 1; dy++) for (int dx = -1; dx <= 1; dx++) { const float v = Alike(a, b, cx, cy, ox + dx, oy + dy, R); if (v > best) { best = v; bx = ox + dx; by = oy + dy; } }
            }
            if (best < 0.8f || std::abs(bx) >= S || std::abs(by) >= S) continue;
            const float l = Alike(a, b, cx, cy, bx - 1, by, R), r = Alike(a, b, cx, cy, bx + 1, by, R), u = Alike(a, b, cx, cy, bx, by - 1, R), d = Alike(a, b, cx, cy, bx, by + 1, R);
            const float qx = 2.0f * best - l - r, qy = 2.0f * best - u - d;
            if (qx < 0.01f || qy < 0.01f) continue;              // along an edge the place is not known
            const float vx = 2.0f * (bx + 0.5f * (r - l) / qx), vy = 2.0f * (by + 0.5f * (d - u) / qy);
            float *o = s.d[j][i], &n = s.n[j][i];
            if (n >= 2.0f && std::fabs(vx - o[0]) + std::fabs(vy - o[1]) > 3.0f) { moved++; continue; }
            const float k = 1.0f / (std::min(n, 15.0f) + 1.0f);
            o[0] += (vx - o[0]) * k; o[1] += (vy - o[1]) * k; n += 1.0f; found++;
        }
    s.frames++;
    s.gone = moved > found ? s.gone + 1 : 0;                       // the picture is bent another way now (an effect changed)
    return found;
}
inline bool Solve(double *A, double *b, int n)                   // A x = b, x in b
{
    for (int c = 0; c < n; c++)
    {
        int p = c; for (int r = c + 1; r < n; r++) if (std::fabs(A[r * n + c]) > std::fabs(A[p * n + c])) p = r;
        if (std::fabs(A[p * n + c]) < 1e-12) return false;
        if (p != c) { for (int k = 0; k < n; k++) std::swap(A[p * n + k], A[c * n + k]); std::swap(b[p], b[c]); }
        for (int r = 0; r < n; r++) if (r != c) { const double f = A[r * n + c] / A[c * n + c]; for (int k = c; k < n; k++) A[r * n + k] -= f * A[c * n + k]; b[r] -= f * b[c]; }
    }
    for (int c = 0; c < n; c++) b[c] /= A[c * n + c];
    return true;
}
// The whole map from the blocks found: a smooth lens fitted to them, and what it leaves spread around them.
// 0 too little to go by, 1 not bent, 2 bent
inline int Make(const Sum &s, Map &m, int least = NX * NY / 2)
{
    constexpr int K = 9;
    auto basis = [](int i, int j, int c, double *f)
    {
        const double x = (i + 0.5) / NX * 2 - 1, y = (j + 0.5) / NY * 2 - 1, x2 = x * x, y2 = y * y, a = c ? y : x;
        f[0] = a; f[1] = a * x2; f[2] = a * y2; f[3] = a * x2 * x2; f[4] = a * x2 * y2; f[5] = a * y2 * y2; f[6] = a * x2 * x2 * x2; f[7] = a * y2 * y2 * y2; f[8] = 1.0;
    };
    int have = 0, bent = 0;
    for (int j = 0; j < NY; j++) for (int i = 0; i < NX; i++) if (s.n[j][i] > 0) { have++; if (std::fabs(s.d[j][i][0]) + std::fabs(s.d[j][i][1]) > 1.5f) bent++; }
    if (have < least) return 0;
    if (bent * 20 < have) return 1;
    // the edges, where a lens bends the most, must have been seen
    int e[4] = {}; float reach[2] = {};
    for (int j = 0; j < NY; j++) for (int i = 0; i < NX; i++) if (s.n[j][i] > 0)
    { e[0] += i < 3; e[1] += i >= NX - 3; e[2] += j < 2; e[3] += j >= NY - 2; for (int c = 0; c < 2; c++) reach[c] = std::max(reach[c], std::fabs(s.d[j][i][c])); }
    if (least >= NX * NY / 2 && (e[0] < 9 || e[1] < 9 || e[2] < 8 || e[3] < 8)) return 0;
    float left[NY][NX][2] = {};
    std::vector<float> miss;
    for (int c = 0; c < 2; c++)
    {
        double A[K * K] = {}, b[K] = {}, f[K];
        for (int j = 0; j < NY; j++) for (int i = 0; i < NX; i++) if (s.n[j][i] > 0)
        {
            basis(i, j, c, f);
            for (int p = 0; p < K; p++) { for (int q = 0; q < K; q++) A[p * K + q] += f[p] * f[q]; b[p] += f[p] * s.d[j][i][c]; }
        }
        for (int p = 0; p < K; p++) A[p * K + p] += 1e-3;
        if (!Solve(A, b, K)) return 0;
        for (int j = 0; j < NY; j++) for (int i = 0; i < NX; i++)
        {
            basis(i, j, c, f); double v = 0.0; for (int p = 0; p < K; p++) v += f[p] * b[p];
            m.d[j][i][c] = (float)v;
            if (s.n[j][i] > 0) { left[j][i][c] = s.d[j][i][c] - (float)v; miss.push_back(std::fabs(left[j][i][c])); }
        }
    }
    std::nth_element(miss.begin(), miss.begin() + miss.size() * 3 / 4, miss.end());
    if (miss[miss.size() * 3 / 4] > 1.5f) return 0;              // no lens: something else
    m.most = 0.0f;
    for (int j = 0; j < NY; j++) for (int i = 0; i < NX; i++)
    {
        float w = 0.0f, e[2] = {};
        for (int q = std::max(0, j - 2); q <= std::min(NY - 1, j + 2); q++) for (int p = std::max(0, i - 2); p <= std::min(NX - 1, i + 2); p++)
            if (s.n[q][p] > 0 && std::fabs(left[q][p][0]) + std::fabs(left[q][p][1]) < 3.0f)
            { const float k = std::exp(-1.0f * ((p - i) * (p - i) + (q - j) * (q - j))); w += k; e[0] += k * left[q][p][0]; e[1] += k * left[q][p][1]; }
        for (int c = 0; c < 2; c++) { if (w > 0.0f) m.d[j][i][c] += e[c] / (w + 0.05f); m.d[j][i][c] = std::max(-1.7f * reach[c], std::min(1.7f * reach[c], m.d[j][i][c])); }
        m.most = std::max(m.most, std::sqrt(m.d[j][i][0] * m.d[j][i][0] + m.d[j][i][1] * m.d[j][i][1]));
    }
    return 2;
}
}
