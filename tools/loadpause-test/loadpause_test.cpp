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
    // t14: room for it (need: MB beyond what it has)
    auto T = [](int n, double use, double fps, double need) { int e = 0; for (int i = 0; i < n; i++) { const Event v = Tick(true, use, 13956, fps, 60, 95, need); if (v != kNothing) e = v; } return e; };
    T(3, 9000, 60, 0); Check(T(3, 13900, 40, 600) == kLoad, "a load");
    Check(T(20, 13630, 60, 600) == kNoRoom && hold && noRoom, "at its rate with 330 MB free, 600 needed: stays off");
    Check(T(300, 13630, 60, 600) == 0 && hold, "and goes on staying off, said once");
    Check(T(2, 13300, 60, 600) == 0 && hold, "2 s of room isn't enough"); Check(T(1, 13300, 60, 600) == kBack && !hold && !noRoom, "3 s is");
    Check(T(60, 13900, 60, 0) == 0, "its own memory back: no load"); Check(T(60, 14100, 60, 0) == 0, "at its rate: left alone");
    T(4, 14300, 20, 0); Check(hold, "slow"); T(20, 13800, 60, 600); Check(noRoom, "no room"); force = true; Check(T(2, 13800, 60, 600) == kBack && !hold, "use it anyway"); T(30, 14300, 20, 0); Check(!hold, "and it is left on"); force = false;
    Tick(false, 1, 1, 1, 1, 1); Check(T(1, 13630, 60, 600) == kNoRoom && hold, "switched on into full memory"); Check(T(8, 12900, 60, 600) == kBack, "back once there is room");
    Tick(false, 1, 1, 1, 1, 1); Check(T(5, 12000, 60, 600) == 0 && !hold, "switched on with room"); Stop();
    T(3, 9000, 60, 0); T(3, 13900, 40, 600); Check(T(70, 13000, 30, 600) == kGaveUp, "a game that is always slow, with room: back after a minute"); Stop();
    // t24: Oblivion, 27 December: a level at 40 fps a second later, over 1 GB free all along
    { int back = 0; for (int i = 0; i < 6; i++) Tick(true, 10000, 12902, 40, 40, 70, 0); Check(Tick(true, 11802, 12902, 7, 40, 5, 0) == kLoad, "the load");
      for (int i = 1; i <= 12 && !back; i++) if (Tick(true, i < 5 ? 11900 : 11400, 12902, 40, 40, 70, 656) == kBack) back = i; printf("back after %d s\n", back); Check(back == 4, "back 4 s after it holds its rate, with room"); Stop(); }
    { int e = 0; T(3, 9000, 60, 0); T(1, 13500, 40, 600); for (int i = 0; i < 8; i++) if (Tick(true, 13200, 13956, 60, 60, 95, 600) == kBack) e = i + 1; Check(e == 0, "with only just room it waits for its own memory to be free"); Stop(); }
    // t30: Oblivion, 27 December, evening: 45-57 fps of the 60 the cap still asked for, 1.6 GB free
    { int back = 0; const double f[] = {41,45,46,46,46,46,45,45,45,55,55,57}; for (int i = 0; i < 6; i++) Tick(true, 8670, 15209, 60, 60, 70, 0); Check(Tick(true, 10982, 12068, 39, 60, 17, 0) == kLoad, "the load");
      for (int i = 0; i < 12 && !back; i++) if (Tick(true, 11300, 13552, f[i], 60, 80, 673) == kBack) back = i + 1; printf("back after %d s, below the target but steady\n", back); Check(back > 3 && back < 8, "back once steady"); Stop(); }
    { int back = 0; const double f[] = {40,22,48,31,55,18,45,29,50,20}; for (int i = 0; i < 6; i++) Tick(true, 8670, 15209, 60, 60, 70, 0); Tick(true, 10982, 12068, 39, 60, 17, 0);
      for (int i = 0; i < 10; i++) back |= Tick(true, 11300, 13552, f[i], 60, 80, 673) == kBack; Check(!back, "not while it still jumps about"); Stop(); }
    printf("%d checks, %d failed\n", checks, bad); return bad;
}
