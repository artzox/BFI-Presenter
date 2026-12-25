// Tests common/bfi_evenpause.h: g++ -std=c++17 evenpause_test.cpp -o /tmp/t && /tmp/t
#include "../../common/bfi_evenpause.h"
#include <cstdio>
static int bad = 0, checks = 0;
static void Check(bool ok, const char *w) { checks++; if (!ok) { bad++; printf("FAIL %s\n", w); } }
// A card that makes `can` fps without Even pacing and `with` with it, up to 60; returns the seconds spent paused.
static int Run(int n, double can, double with, bool usable = true)
{
    int p = 0;
    for (int i = 0; i < n; i++)
    {
        const double c = evp::paused ? can : with, f = c > 60 ? 60 : c;
        evp::Tick(true, usable, f, 60.0, c > 60 ? 100.0 * 60 / c : 99.0);
        p += evp::paused;
    }
    return p;
}
int main()
{
    Run(4, 64, 55); Check(!evp::paused, "not on a short dip"); Run(2, 64, 55); Check(evp::paused && evp::state == 1, "paused after 5 s");
    Run(12, 64, 55); Check(evp::paused && evp::state == 2, "stays paused: 55 -> 60"); Run(300, 64, 55); Check(evp::paused, "no return at 94%");
    Run(60, 90, 80); Check(!evp::paused && evp::state == 0, "back when there is room"); evp::Stop();
    Run(20, 41, 40.5); Check(!evp::paused && evp::state == 3, "far too heavy: Even pacing stays"); { const int p = Run(600, 41, 40.5); Check(p < 40, "and it is seldom tried again"); } evp::Stop();
    Run(600, 90, 80); Check(!evp::paused && evp::state == 0, "never with room"); Run(7, 64, 55); Run(3, 64, 55, false); Check(!evp::paused && evp::state == 0, "a load ends the try"); evp::Stop();
    { int flips = 0; bool was = false; for (int i = 0; i < 1800; i++) { Run(1, 75, 57); if (evp::paused != was) { flips++; was = evp::paused; } } Check(flips < 24, "no going back and forth"); printf("30 min at the edge: %d changes\n", flips); }
    evp::Tick(false, true, 55, 60, 99); Check(!evp::paused && evp::state == 0, "off: not paused");
    printf("%d checks, %d failed\n", checks, bad); return bad;
}
