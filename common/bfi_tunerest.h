// BFI Presenter -- when the self-tune of Edge dilation has nothing to learn (1.0.80 t61; both presenters). It only learns from windows with
// real motion, and settled (and so rested) only after enough of them: standing still, or in a game whose moving edges score worse moved than
// not (Hellraiser), it measured without end -- 1.1 to 1.9 ms of the graphics card's time per game frame for the whole session.
#pragma once
#include <algorithm>
namespace tunerest
{
static int idle = 0; static double len = 0.0;
// After each 3 s window: how long to rest now (0 = go on). Three without real motion in a row, then a look every 15, 30 and 60 s.
static double Window(bool moving)
{
    if (moving) { idle = 0; len = 0.0; return 0.0; }
    if (++idle < (len > 0.0 ? 1 : 3)) return 0.0;
    idle = 0;
    return len = len > 0.0 ? std::min(60.0, len * 2.0) : 15.0;
}
}
