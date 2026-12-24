// BFI Presenter -- the cost test's sounds, on a thread of their own: one tone at the start, three rising ones at the end, a low one
// when it is stopped early. (Windows' message sounds are the same or silent in many sound schemes.)
#pragma once
#include <thread>
namespace tones
{
enum Kind { Start, Done, Stopped };
static void Play(Kind k)
{
#ifdef _WIN32
    std::thread([k] {
        if (k == Start) ::Beep(880, 200);
        else if (k == Stopped) ::Beep(330, 400);
        else { ::Beep(660, 180); ::Beep(880, 180); ::Beep(1320, 450); }
    }).detach();
#else
    (void)k;
#endif
}
}
