// The lens measured by common/bfi_lens.h, against ones known: a drawn picture bent by a lens, with scanlines, grain and other brightness on it.
//   g++ -O2 -o lens_test tools/lens-test/lens_test.cpp && ./lens_test
#include "../../common/bfi_lens.h"
#include <cstdio>
#include <chrono>
#include <random>
static int bad = 0;
static void Check(bool ok, const char *what) { printf("%s  %s\n", ok ? "ok    " : "FAILED", what); bad += !ok; }
static void Bent(double k, double e, double x, double y, double &dx, double &dy)      // full pixels; x, y -1 .. 1
{
    const double r2 = (x * x * 3.16 + y * y) / 4.16; dx = -1920 * x * (k * r2 + e * std::pow(x * x, 4)); dy = -1080 * y * (k * r2 + e * std::pow(y * y, 4));
}
int main()
{
    const int W = 1920, H = 1080;
    std::mt19937 g(5); std::uniform_real_distribution<float> u(0.0f, 1.0f);
    lens::Plane src; src.w = W; src.h = H; src.v.assign((size_t)W * H, 0.4f);
    for (int n = 0; n < 9000; n++) { const int x = (int)(u(g) * W), y = (int)(u(g) * H), w = 4 + (int)(u(g) * 60), h = 4 + (int)(u(g) * 60); const float v = u(g); for (int j = y; j < std::min(H, y + h); j++) for (int i = x; i < std::min(W, x + w); i++) src.v[(size_t)j * W + i] = v; }
    for (int t = 0; t < 4; t++)
    {
        const double k = t == 1 ? 0.006 : t == 2 ? -0.01 : 0.0, e = t == 1 ? 0.006 : 0.0; lens::Sum s; double took = 0.0;
        for (int f = 0; f < 3; f++)
        {
            lens::Plane a = src, b = src;
            for (int y = 0; y < H; y++) for (int x = 0; x < W; x++)
            {
                double dx, dy; Bent(k, e, (x + 0.5) / W * 2 - 1, (y + 0.5) / H * 2 - 1, dx, dy);
                const double px = std::min(std::max(x + dx / 2, 0.0), W - 1.001), py = std::min(std::max(y + dy / 2, 0.0), H - 1.001); const int ix = (int)px, iy = (int)py; const float fx = (float)(px - ix), fy = (float)(py - iy);
                const float *p = &src.v[(size_t)iy * W + ix]; float v = (p[0] * (1 - fx) + p[1] * fx) * (1 - fy) + (p[W] * (1 - fx) + p[W + 1] * fx) * fy;
                if (t == 3) v = u(g);                                        // nothing alike
                a.v[(size_t)y * W + x] = std::pow(v, 0.8f) * ((y & 1) ? 0.85f : 1.0f) + 0.03f * u(g);
            }
            const auto c = std::chrono::steady_clock::now();
            lens::Prepare(a); lens::Prepare(b); lens::Look(a, b, s);
            took += std::chrono::duration<double>(std::chrono::steady_clock::now() - c).count() / 3;
        }
        lens::Map m; const int r = lens::Make(s, m); double most = 0.0;
        if (r == 2) for (int j = 0; j < lens::NY; j++) for (int i = 0; i < lens::NX; i++) { double dx, dy; Bent(k, e, (i + 0.5) / lens::NX * 2 - 1, (j + 0.5) / lens::NY * 2 - 1, dx, dy); most = std::max(most, std::hypot(dx - m.d[j][i][0], dy - m.d[j][i][1])); }
        printf("%.2f s a frame, answer %d, up to %.1f px, off by %.2f px at most\n", took, r, m.most, most);
        if (t == 0) Check(r == 1, "no lens"); else if (t == 3) Check(r == 0, "nothing alike: no map"); else Check(r == 2 && most < 1.5, t == 1 ? "a lens that bends most at the edges" : "a lens the other way");
    }
    printf("%d failed\n", bad); return bad;
}
