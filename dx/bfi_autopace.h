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
static std::atomic<const char *> why{nullptr};           // for the window: why it can't be used now (null: it can)
static int secs = 0, wait = 0, fails = 0, dry = 0, idle = 0;
static double before = 0.0, sum = 0.0, aim = 0.0;
static int full = 0, unfair = 0; static bool sooner = false;    // 1.0.80 t27, see Tick
// 1.0.80 t37: what the last try that showed nothing ran at, and how long it is still compared with what comes after it (Oblivion: 40 fps with
// the GPU at 93% against 44 before, called "no difference" -- and with the driver's Reflex back 31, 28, 24 fps at 77-63% for two minutes)
static double lastTry = 0.0; static int watch = 0, worse = 0, again = 0;
constexpr int kHeld = 5, kTry = 11, kSettle = 6, kMaxFails = 3;
static bool cand = false;                                // it could be tried now, by what the last second showed
static int held = 0;
// The automatic frame rate cap wants to step down: not during a try, and not for the first seconds while one may come (Oblivion, t31:
// 43 of 60 fps with GPU work for 77 -- 48 after one short second, 40 five seconds later, and at 40 nothing was short any more).
static bool HoldsCap(bool wants, double gpuLoad)
{
    if (state.load() == 1) return true;
    if (!wants) { held = std::max(0, held - 1); return false; }
    if (cand && gpuLoad > 0.0 && gpuLoad < 88.0 && held < 12) { held++; return true; }
    held = 0;
    return false;
}
static void Start(double was, double target)
{
    before = was; aim = target;
    slow = 0; secs = full = 0; sum = 0.0; watch = worse = 0; cand = false; state = 1; on = true;
}
static void Stop() { on = false; state = 0; slow = 0; secs = dry = idle = 0; sum = 0.0; cand = false; }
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
    // 1.0.80 t27: it failed at another rate than the game is held to now (Oblivion: tried at 48 with the GPU full, then two minutes at 26 of 30
    // with the GPU at 65%, waiting for the next try): that says little about this one. Once for each failure.
    if (state != 1 && state != 2 && wait > 15 && !sooner && usable && fails < kMaxFails && target > 0.0 && std::fabs(target - aim) > 1.0) { wait = 15; sooner = true; }
    if (mode != 2) { if (on || state) Stop(); fails = unfair = 0; wait = watch = again = 0; return; }
    if (!usable)                                         // a load, a menu without Reflex, frame generation
    {
        slow = 0; sum = 0.0; cand = false;
        if (on && ++idle >= 5) Stop();
        return;
    }
    idle = 0;
    const bool shortOf = fps > 15.0 && target > 0.0 && fps < 0.93 * target, free = gpuLoad > 0.0 && gpuLoad < 88.0;
    if (state == 1)
    {
        if (++secs > kSettle) { sum += fps; if (gpuLoad >= 95.0) full++; }
        if (secs < kTry) return;
        const double after = sum / (kTry - kSettle);
        lastTry = after; watch = 40; worse = 0;
        if (after >= 1.08 * before || (after >= 0.97 * aim && after >= 1.03 * before))
        {
            state = 2; dry = 0;
            LOGI("BFI Presenter: frame start paced by the presenter (automatic): %.0f frames a second with it, %.0f with the driver's Reflex -- it stays on", after, before);
        }
        else if (full >= 2 && unfair < 4)                 // t27: the scene filled the GPU meanwhile -- nothing could have shown
        {
            unfair++; wait = 20;
            LOGI("BFI Presenter: frame start paced by the presenter (automatic): the GPU was full during the try (%.0f frames a second, %.0f before) -- tried again soon", after, before);
            Stop();
        }
        else { sooner = false; Fail("made no difference", after); }
        return;
    }
    if (state == 2)
    {
        dry = shortOf && free ? dry + 1 : std::max(0, dry - 1);
        if (dry >= 5) { sooner = true; Fail("the GPU runs dry with it", fps); }
        return;
    }
    // t37: clearly slower again without it, and the GPU idle again: the try had helped after all (the scene had only got heavier meanwhile)
    if (watch > 0)
    {
        watch--;
        worse = free && shortOf && fps < 0.88 * lastTry ? worse + 1 : 0;
        if (worse >= 4 && again < 3)
        {
            again++; wait = 0; if (state == 3 && fails > 0) fails--;
            LOGI("BFI Presenter: frame start paced by the presenter (automatic): %.0f frames a second without it, %.0f during the try, the GPU at %.0f%% -- tried again now", fps, lastTry, gpuLoad);
            Start(fps, target);
            return;
        }
    }
    // t32: a second near the rate takes one off instead of starting again, and short counts from 3% (43-46 of 48 fps)
    cand = wait == 0 && fails < kMaxFails;
    if (!cand || !free) { slow = 0; sum = 0.0; return; }
    if (!(fps > 15.0 && fps < 0.97 * target))
    {
        if (slow > 0) { sum -= sum / slow; slow--; }
        return;
    }
    if (state == 3) state = 0;
    sum += fps;
    if (++slow < kHeld) return;
    before = sum / slow;
    if (before > 0.95 * target) { slow = 0; sum = 0.0; return; }      // hardly short: nothing a try could show
    LOGI("BFI Presenter: the driver's Reflex may hold the game back: %.0f frames a second of %.0f with the GPU at %.0f%% -- trying the presenter's own pacing (ReflexOwnPacing=2)",
         before, target, gpuLoad);
    Start(before, target);
}
}
