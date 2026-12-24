// BFI Presenter -- ReflexOwnPacing=2 (automatic, 1.0.79 t31; part of bfi_presenter.cpp): the presenter's pacing of the frame start
// (bfi_simpace.h) only where the driver's Reflex holds the game back. In the cost tests that was told by the GPU: 72-86% busy with the
// game short of its rate in Oblivion Remastered and Hellraiser: Revival (pacing: 34 -> 49, 43 -> 52 fps), 100% in God of War Ragnarok
// (nothing to gain, and it ran worse). So: tried when the game is short with the GPU not busy, kept only if the frame rate rises,
// and given up when the GPU runs dry with it.
namespace autop
{
static std::atomic<bool> on{false};
static std::atomic<int> state{0};                        // for the window: 0 not needed, 1 trying, 2 in use, 3 didn't help
static std::atomic<int> slow{0};
static int secs = 0, wait = 0, fails = 0, dry = 0, idle = 0;
static double before = 0.0, sum = 0.0;
constexpr int kHeld = 5, kTry = 11, kSettle = 6, kMaxFails = 3;
static bool Busy() { return state.load() == 1 || slow.load() > 0; }      // the automatic caps don't step down meanwhile
static void Stop() { on = false; state = 0; slow = 0; secs = dry = idle = 0; sum = 0.0; }
static void Fail(const char *why, double fps)
{
    fails++;
    wait = std::min(1200, 60 << std::min(4, fails));
    LOGI("BFI Presenter: frame start paced by the presenter (automatic): %s (%.0f frames a second, %.0f before) -- the driver's Reflex again, %s", why, fps, before,
         fails >= kMaxFails ? "not tried again this session" : "tried again later");
    Stop(); state = 3;
}
// Once a second, presenter thread. usable: Reflex on in the game, its reports there, no frame generation, no hitch. target: the frame
// rate the game could be shown at (its cap, or the strobe rate).
static void Tick(int mode, bool usable, double fps, double target, double gpuLoad)
{
    if (wait > 0) wait--;
    if (mode != 2) { if (on || state) Stop(); fails = 0; wait = 0; return; }
    if (!usable)                                         // a load, a menu without Reflex, frame generation
    {
        slow = 0; sum = 0.0;
        if (on && ++idle >= 5) Stop();
        return;
    }
    idle = 0;
    const bool shortOf = fps > 15.0 && target > 0.0 && fps < 0.93 * target, free = gpuLoad > 0.0 && gpuLoad < 88.0;
    if (state == 1)
    {
        if (++secs > kSettle) sum += fps;
        if (secs < kTry) return;
        const double after = sum / (kTry - kSettle);
        if (after >= 1.08 * before || (after >= 0.97 * target && after >= 1.04 * before))
        {
            state = 2; dry = 0;
            LOGI("BFI Presenter: frame start paced by the presenter (automatic): %.0f frames a second with it, %.0f with the driver's Reflex -- it stays on", after, before);
        }
        else Fail("made no difference", after);
        return;
    }
    if (state == 2)
    {
        dry = shortOf && free ? dry + 1 : std::max(0, dry - 1);
        if (dry >= 5) Fail("the GPU runs dry with it", fps);
        return;
    }
    if (wait > 0 || fails >= kMaxFails || !shortOf || !free) { slow = 0; sum = 0.0; return; }
    if (state == 3) state = 0;
    sum += fps;
    if (++slow < kHeld) return;
    before = sum / kHeld;
    LOGI("BFI Presenter: the driver's Reflex may hold the game back: %.0f frames a second of %.0f with the GPU at %.0f%% -- trying the presenter's own pacing (ReflexOwnPacing=2)",
         before, target, gpuLoad);
    slow = 0; secs = 0; sum = 0.0; state = 1; on = true;
}
}
