#include "../../common/bfi_warpclock.h"
#include <algorithm>
#include <cstdio>
#include <random>
#include <vector>
// Simulate a game at `fps` against a strobe of 60 cycles/s, lowest-latency pick (newest finished frame).
static void Run(bool mode, double fps, double jitterMs, double maxAhead, double minRate, bool hitch = false)
{
    std::mt19937 rng(7);
    std::normal_distribution<double> nd(0.0, jitterMs / 1000.0);
    const double cyc = 1.0 / 60.0;
    std::vector<double> ft; double t = 0.0;
    for (int i = 0; i < 2000; i++) { double d = 1.0 / fps + nd(rng); if (hitch && i == 400) d += 0.12; t += d; ft.push_back(t); }
    WarpClock c;
    size_t k = 0; double prevD = 0, s1 = 0, s2 = 0, worst = 0, sumA = 0; int n = 0, back = 0, rep = 0; uint64_t lastId = 0;
    for (int j = 60; j < 1500; j++)
    {
        const double now = j * cyc;
        while (k + 1 < ft.size() && ft[k + 1] <= now) k++;
        const uint64_t id = k + 1;
        const double a = c.Cycle(mode, id, ft[k], now, cyc, maxAhead, minRate);
        // content position in seconds of game time: the frame's time plus the part moved ahead (in frame times)
        const double D = ft[k] + a / fps;
        if (j > 200 && !(hitch && j > 395 * 60 / fps && j < 395 * 60 / fps + 40))
        {
            const double st = (D - prevD) / cyc;          // 1.0 = perfectly even
            s1 += st; s2 += st * st; n++;
            if (std::fabs(st - 1.0) > worst) worst = std::fabs(st - 1.0);
            if (st < -1e-9) back++;
            if (id == lastId) rep++;
            sumA += a;
        }
        prevD = D; lastId = id;
    }
    const double m = s1 / n, sd = std::sqrt(s2 / n - m * m);
    printf("mode %d  %5.1f fps jitter %.1f ms%s: step mean %.3f sd %.3f worst dev %.2f  backward %d  repeats/s %.1f  avg ahead %.2f  rate %.3f\n",
           (int)mode, fps, jitterMs, hitch ? " +hitch" : "", m, sd, worst, back, rep * 60.0 / n, sumA / n, c.rate);
}
static double Halfway(HalfLater &h, WarpClock &c, double id, double t, double now, double cyc)
{ const double a = c.Cycle(2, (uint64_t)id, t, now, cyc, 1.0, WarpAutoFloor(true)); return h.At(true, c.engaged, c.rate, a); }
int main()
{
    for (double fps : { 54.0, 57.0, 48.0, 59.5, 60.0, 40.0, 30.0, 70.0 })
        for (int mode = 0; mode <= 1; mode++) Run(mode != 0, fps, 0.8, 1.0, 0.45);
    Run(true, 54, 0.8, 1.0, 0.75, true);
    // 1.0.80 t25, Halfway: even steps, never more than half a frame past the newest, before it otherwise; frames as rendered at the strobe rate
    int bad = 0;
    for (double fps : { 20.0, 24.0, 30.0, 36.0, 40.0, 45.0, 48.0, 52.0, 60.0 }) for (double jit : { 0.3, 2.0 })
    {
        std::mt19937 rng(7); std::normal_distribution<double> nd(0.0, jit / 1000.0); const double cyc = 1.0 / 60.0; WarpClock c; HalfLater h; double t = 0, id = 0, next = 1.0 / fps, prev = 0, s1 = 0, s2 = 0, hi = -9, lo = 9, sum = 0; int n = 0, past = 0;
        for (int j = 1; j < 3000; j++)
        {
            const double now = j * cyc; while (next + nd(rng) <= now) { t = next; next += 1.0 / fps; id++; } if (id < 1) continue;
            c.low = h.back > 0.45 ? -0.1 : 0.0; const double a = Halfway(h, c, id, t, now, cyc), D = id + a;
            if (j > 400) { const double st = (D - prev) / (fps * cyc); s1 += st; s2 += st * st; n++; hi = std::max(hi, a); lo = std::min(lo, a); sum += a; past += a > 0; } prev = D;
        }
        const double m = s1 / n, sd = std::sqrt(std::max(0.0, s2 / n - m * m)); const bool ok = fps > 59 ? h.back == 0.0 : hi <= 0.5001 && sd < (jit > 1 ? 0.12 : fps < 29 ? 0.05 : 0.03); bad += !ok;
        printf("%s halfway %4.0f fps jitter %.1f ms: step sd %.3f, %.2f to %.2f of a frame from the newest, %.2f on average, %.0f%% past it\n", ok ? "ok  " : "FAIL", fps, jit, sd, lo, hi, sum / n, 100.0 * past / n);
    }
    // t29: a 60 Hz strobe, 30 fps with dips to 21 and one stop of 0.4 s, as Oblivion: it goes on, and no flash jumps back
    {
        const double cyc = 1.0 / 60.0; WarpClock c; HalfLater h; double t = 0, id = 0, next = 0.03, prev = 0; int off = 0, backN = 0, n = 0, clean = 0;
        for (int j = 1; j < 3000; j++)
        {
            const double now = j * cyc, fps = now > 15 && now < 25 ? 21.0 : 30.0;
            while (next <= now) { t = next; next += next > 35 && next < 35.04 ? 0.4 : 1.0 / fps; id++; } if (id < 1) continue;
            c.low = h.back > 0.45 ? -0.1 : 0.0; const double a = Halfway(h, c, id, t, now, cyc), D = id + a;
            if (j > 200) { n++; off += !c.engaged; backN += D < prev - 0.02; clean += now > 5 && now < 14 && std::fabs(a) < 0.1; } prev = D;
        }
        const bool ok = off < 40 && backN == 0 && clean == 0; bad += !ok;
        printf("%s halfway, 30 fps with dips: stopped in %d of %d flashes, %d steps back, %d flashes on a rendered frame while steady at 30\n", ok ? "ok  " : "FAIL", off, n, backN, clean);
    }
    return bad;
}
