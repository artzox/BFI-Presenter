// BFI Presenter -- the automatic frame rate cap: a hitch is no drop (1.1.0 t80; shared by DX and Vulkan).
// A game that hitches (Returnal when the camera turns: 1-2 stalls a second) misses flashes and skips frames at every rate, and a lower one
// doesn't make a hitch shorter: with the GPU at 65-78 % and frames of 13-15 ms it was taken from 60 to 48, then 40, and hitched there as
// well. While the game has clear room at the rate, missed flashes and a rate read a little low no longer step it down; well short still
// does (under 88 % in 3 of 4 s), and so does half a minute a little short with no frames skipped: a stall's frames come all at once after
// it, so a hitch skips some; without them it is something not measured that holds the game back.
#pragma once
#include <algorithm>
namespace caproom
{
struct Room
{
    double held[8] = {};                                 // s each rate held with room, this session: it can be held, whatever a lower rate's frames take
    int little = 0, odd = 0;
    // load: the whole GPU's, %; work: the game's time per frame (GPU and CPU), ms (0 not known); rate: the cap's now
    static bool Clear(double load, double work, double rate) { return load > 0.0 && (work > 0.0 ? load < 90.0 && work < 0.88 * 1000.0 / rate : load < 70.0); }
    bool LittleShort(bool is, bool clear, int skipped)   // a rate read a little low, once a second: whether it steps down
    {
        if (!clear) { little = 0; return is; }
        little = is && skipped < 2 ? little + 1 : std::max(0, little - 2);
        if (little < 30) return false;
        little = 0; return true;
    }
    // t81: well short, but the last frames measured at the rate took next to nothing: a menu's or loading screen's, and the level behind it is
    // still coming in (Returnal: 34 fps with frames of "2.2 ms", 60 -> 36 for 50 s). A real drop is still there after 12 s.
    bool WellShort(bool is, bool clear, double work, double rate)
    {
        if (!is || !clear || work <= 0.0 || work > 0.4 * 1000.0 / rate) { odd = 0; return is; }
        if (++odd < 12) return false;
        odd = 0; return true;
    }
    void Second(int k, double fps, double rate, double load) { if (k >= 0 && k < 8 && fps >= 0.97 * rate && load > 0.0 && load < 90.0) held[k] += 1.0; }
    // Up to rate k, held before with room: a GPU given less to do lowers its clocks, and its frames take longer than they would there
    // (Returnal: 13 ms at 60 fps, 19 at 40, the GPU at 75 % both times)
    bool Held(int k, double load, double work, double rate) const { return k >= 0 && k < 8 && held[k] >= 10.0 && load > 0.0 && load < 85.0 && work < 0.98 * 1000.0 / rate; }
};
}
