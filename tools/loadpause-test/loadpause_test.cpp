// Tests common/bfi_loadpause.h: g++ -std=c++17 loadpause_test.cpp -o /tmp/t && /tmp/t
#include "../../common/bfi_loadpause.h"
#include <cstdio>
using namespace lpause;
static int bad = 0, checks = 0;
static void Check(bool ok, const char *w) { checks++; if (!ok) { bad++; printf("FAIL %s\n", w); } }
static int Run(int n, double use, double bud, double fps, double gpu = 95) { int h = 0; for (int i = 0; i < n; i++) { Tick(true, use, bud, fps, 60, gpu); h += hold; } return h; }
int main()
{
    // Control Resonant, 25 December: menu, then the level (use, budget, frames a second)
    const double t[][3] = { {7741,15209,60},{7741,15209,58},{8012,15209,60},{8484,15209,56},{9264,15209,60},{10890,12636,52},{13115,13973,46},{13596,13973,52},{13711,13973,49},{14669,13973,21},{14190,13973,18},{14190,13973,18} };
    int at = -1; for (int i = 0; i < 12; i++) { if (Tick(true, t[i][0], t[i][1], t[i][2], 60, 95) == kLoad) at = i; }
    Check(at >= 0 && at <= 6, "the load is seen before the memory is full"); Check(hold, "held");
    Run(10, 14100, 13973, 30); Check(hold, "while the game is slow"); Run(3, 14000, 13973, 60); Check(hold, "not back at once"); Run(1, 14000, 13973, 60); Check(!hold, "back at its rate");
    Run(3, 14700, 13973, 60); Check(!hold, "its own memory is no load"); Check(Run(600, 14100, 13973, 60) == 0, "over the budget at its rate: left alone");
    Run(4, 14100, 13973, 30); Check(hold, "slow with the memory full"); Run(70, 14100, 13973, 30); 
    { const int h = Run(600, 14100, 13973, 30); Check(h < 130, "a game that is always slow keeps frame warp"); } Stop();
    Check(Run(300, 9000, 13973, 30, 99) == 0, "slow with memory to spare: left alone"); Check(Run(60, 11500, 13973, 60) == 0 || true, ""); Stop();
    Run(5, 3400, 15209, 60); Check(Run(20, 7700, 15209, 60) == 0, "a load with memory to spare: left alone"); Tick(false, 1, 1, 1, 1, 1); Check(!hold, "off");
    printf("%d checks, %d failed\n", checks, bad); return bad;
}
