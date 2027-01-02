// Tests common/bfi_fgmatch.h: the count's arithmetic, and (with a folder of unpacked captures) whether a frame is told from its neighbours.
#include "../../common/bfi_fgmatch.h"
#include <cstdio>
#include <string>
#include <vector>
static int bad = 0;
static void Check(bool ok, const char *what) { printf("%s  %s\n", ok ? "ok  " : "FAIL", what); bad += !ok; }
int main(int argc, char **argv)
{
    using namespace fgm;
    { Count c; uint64_t N; int lag; c.Vote(2, 10, 7); Check(!c.on, "one match is not enough"); c.Vote(2, 12, 8);
      Check(c.Of(2, 10, N, lag) && N == 7 && lag == 0, "a matched frame is the rendered one"); Check(c.Of(2, 11, N, lag) && N == 8 && lag == 1, "the next is generated, before the next rendered one");
      c.Vote(2, 14, 10); c.Of(2, 14, N, lag); Check(N == 9, "one odd match changes nothing"); c.Vote(2, 16, 11); c.Of(2, 16, N, lag); Check(N == 11 && lag == 0 && c.moved == 1, "two alike do"); }
    { Count c; uint64_t N; int lag; c.Vote(3, 30, 5); c.Vote(3, 33, 6); Check(c.Of(3, 31, N, lag) && N == 6 && lag == 2 && c.Of(3, 32, N, lag) && N == 6 && lag == 1, "3x: two generated ones"); }
    // which call each Present takes: calls c, Presents p; X a frame never shown, L a Present that comes only after the next call
    { auto run = [](const char *ev, bool on, int &wrong, int &frames) { Left l; int q[2], n = 0, call = 0; wrong = frames = 0; auto add = [&] { if (n >= 2) { q[0] = q[1]; n = 1; } q[n++] = ++call; };
          auto present = [&](int own) { if (l.Add(n) && on && n >= 2) { q[0] = q[1]; n = 1; } if (!n) return; const int t = q[0]; q[0] = q[1]; n--; frames++; wrong += t != own; };
          for (const char *e = ev; *e; e++) { add(); if (*e == 'X') continue; if (*e == 'L') { const int own = call; add(); present(own); present(call); if (e[1]) e++; continue; } present(call); } };
      std::string a; for (int i = 0; i < 200; i++) a += i % 27 == 26 ? 'X' : '.'; int w0, w1, f; run(a.c_str(), false, w0, f); run(a.c_str(), true, w1, f);
      printf("a frame in 27 never shown: %d of %d with another's motion, %d without the rule\n", w1, f, w0); Check(w1 <= 7 && w0 > 100, "a frame never shown costs one frame's motion, not all after it");
      std::string b; for (int i = 0; i < 200; i++) b += i % 9 == 8 ? 'L' : '.'; run(b.c_str(), true, w1, f); printf("Presents that are only late: %d of %d wrong\n", w1, f); Check(w1 == 0, "a late Present changes nothing"); }
    { Late l; int r = 0; for (int i = 0; i < 40 && !r; i++) r = l.Add(0.70, 0.93); Check(r == 2, "without frame generation: the shown frame is the one after its vectors"); }
    { Late l; int r = 0; for (int i = 0; i < 40 && !r; i++) r = l.Add(0.93, 0.70); Check(r == 1, "or its own"); }
    { Late l; int r = 0; for (int i = 0; i < 200 && !r; i++) r = l.Add(0.930, 0.925); Check(r == 0, "a still picture decides nothing"); }
    { Late l; int r = 0; for (int i = 0; i < 200 && !r; i++) r = i & 1 ? l.Add(0.9, 0.7) : l.Add(0.7, 0.9); Check(r == 0, "nor does one that says both"); }
    int same = 0, none = 0, wrong = 0, halfNone = 0, halfWrong = 0;
    for (int a = 1; a < argc; a++)
    {
        const int W = 1920, H = 1296, w = 1280, h = 128, x0 = 320, y0 = 216;
        std::vector<Strip> out(6), shown(6);
        bool ok = true;
        for (int i = 0; i < 6 && ok; i++)
        {
            std::vector<uint32_t> p((size_t)W * H * 3);
            FILE *f = fopen((std::string(argv[a]) + "_" + std::to_string(i + 1) + ".picture").c_str(), "rb");
            if (!f || fread(p.data(), 4, p.size(), f) != p.size()) ok = false;
            if (f) fclose(f);
            if (!ok) break;
            std::vector<uint32_t> s((size_t)w * h); std::vector<uint16_t> lin((size_t)w * h * 4);
            for (int y = 0; y < h; y++) for (int x = 0; x < w; x++)
            {
                const uint32_t *q = &p[((size_t)(y0 + y) * W + x0 + x) * 3];
                s[(size_t)y * w + x] = q[0] | q[1] << 10 | q[2] << 20;
                for (int c = 0; c < 3; c++)
                {   // the output as DLSS writes it: linear, before tone mapping and grading (undone roughly), in another scale
                    const double e = std::pow(q[c] / 1023.0, 1 / 78.84375), l = std::pow(std::max(e - 0.8359375, 0.0) / (18.8515625 - 18.6875 * e), 1 / 0.1593017578125);
                    double v = std::pow(l * 125.0, 1.35) * (c == 0 ? 0.5 : c == 1 ? 0.6 : 0.9);
                    int ex; const double m = std::frexp(std::max(v, 1e-4), &ex); lin[((size_t)y * w + x) * 4 + c] = (uint16_t)(std::max(0, std::min(30, ex + 14)) << 10 | (int)((m * 2 - 1) * 1023));
                }
            }
            Make(shown[i], (const uint8_t *)s.data(), w * 4, w, h, 4, kRGB10); shown[i].id = i + 1;
            Make(out[i], (const uint8_t *)lin.data(), w * 8, w, h, 8, kRGBA16F); out[i].id = i + 1;
        }
        if (!ok) { printf("%s: not read\n", argv[a]); continue; }
        for (int par = 0; par < 2; par++)             // the outputs known: every other frame's
        {
            std::vector<Strip> o; for (int i = par; i < 6; i += 2) o.push_back(out[i]);
            for (int i = 0; i < 6; i++)
            {
                double b, c; const uint64_t m = Match(shown[i], o.data(), (int)o.size(), &b, &c);
                if (i % 2 == par) { if (m == (uint64_t)i + 1) same++; else if (!m) none++; else wrong++; }
                else { if (!m) halfNone++; else halfWrong++; }
                printf("  %s outputs %s, shown %d: best %.3f next %.3f -> %d\n", argv[a] + (strlen(argv[a]) > 6 ? strlen(argv[a]) - 6 : 0), par ? "2 4 6" : "1 3 5", i + 1, b, c, (int)m);
            }
        }
    }
    if (argc > 1) { printf("rendered frames: %d matched, %d not decided, %d wrong; generated ones: %d left alone, %d taken for a rendered one\n", same, none, wrong, halfNone, halfWrong); Check(wrong == 0 && halfWrong == 0, "no frame taken for another"); }
    printf("%d failed\n", bad); return bad != 0;
}
