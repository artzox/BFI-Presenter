// BFI Presenter -- frame generation freed from the driver's Reflex hold (FrameGenReflexFix, 1.0.79; shared by bfi_presenter.cpp and bfi_presenter_vk.cpp).
// The driver's low latency mode times the game's frames by the presents it sees on the swap chain. With the presenter those are
// its own, one per refresh, repeats included. With DLSS frame generation it held Control Resonant at 30 frames a second (15
// rendered) with the GPU half idle; with the mode off: 69, GPU 99.7% (t20; repeats left out instead: 52; statistics, latency,
// flip metering, out-of-band queues: no change). So while frame generation runs, the driver's mode is switched off and the game
// is told it is on: frame generation needs that. The presenter's frame limit at the game's Reflex sleep still holds the game.
// Automatic (1): only when the game is well under its target with the GPU not busy, and kept only if the frame rate rises.
namespace fgr
{
static std::atomic<bool> on{false};                      // the driver's mode is off for this
static std::atomic<int> state{0};                        // for the window: 0 not needed, 1 trying, 2 in use, 3 didn't help
static int slow = 0, secs = 0, wait = 0, tries = 0;
static double before = 0.0, after = 0.0, sum = 0.0;
static bool helped = false;                              // in this session: straight on the next time
static std::atomic<bool> learnt{false};                  // 1.0.80 t10: in an earlier session of this game (LearnPerGame): straight on
static std::atomic<bool> proved{false};                  // a try has just helped: to be kept for the game
static bool Active() { return on.load() && !cost::keepDrv.load(); }
static void Off() { on = false; slow = secs = 0; sum = 0.0; }
static void Stop() { Off(); state = 0; wait = 0; }
// Once a second. target: the frame rate the game could be shown at (the strobe rate, or the frame limit in use).
static void Tick(int mode, bool fg, bool lowLatency, double fps, double target, double gpuLoad, bool idle = false)
{
    if (wait > 0) wait--;
    if (mode == 0 || !fg || !lowLatency)
    {
        if (on) LOGI("BFI Presenter: frame generation: the driver's low latency mode is the game's again (%s)",
                     mode == 0 ? "FrameGenReflexFix=0" : !fg ? "frame generation stopped" : "the game switched it off");
        // 1.1.0 t89: frame generation stopped after a try that changed nothing: the next time it runs it may do so at another factor, and is
        // judged anew (Directive 8020: nothing gained at 3x, then a minute at 50 of 60 at 2x before the next try gave 60)
        if (!fg && state == 3 && tries <= 4) wait = std::min(wait, 3);
        Off();
        if (state != 3 || !fg) state = 0;
        return;
    }
    // 1.0.80 t2: the game makes no extra frames for now (its menu): nothing to judge by. A try cut short by Control Resonant's menu was
    // read as "made no difference", and the game then stayed at 30 frames a second for 2 minutes.
    if (idle)
    {
        if (on && state == 1) { Off(); state = 0; LOGI("BFI Presenter: frame generation: the game switched it off during the try -- tried again when it is back"); }
        slow = 0; if (!on) sum = 0.0;
        return;
    }
    if (on)
    {
        if (state != 1) return;
        if (++secs > 4) sum += fps;                      // the first seconds: frame generation finding its new pace
        if (secs < 8) return;
        after = sum / 4.0;
        if (after >= 1.15 * before || (after >= 0.97 * target && after >= 1.04 * before))
        {
            state = 2; helped = true; proved = true;
            LOGI("BFI Presenter: frame generation: %.0f frames a second with the driver's low latency mode off, %.0f with it -- it stays off while "
                 "frame generation runs", after, before);
        }
        else
        {
            const int w = tries == 0 ? 30 : std::min(1800, 60 << std::min(5, tries)); tries++;   // (30 s after the first: t89)
            LOGI("BFI Presenter: frame generation: the driver's low latency mode off made no difference (%.0f frames a second, %.0f before) -- "
                 "on again, next try in %d s at the earliest", after, before, w);
            Off(); state = 3; wait = w;
        }
        return;
    }
    if (mode >= 2 || helped || learnt.load())
    {
        if (++slow < 2) return;
        on = true; state = 2;
        LOGI("BFI Presenter: frame generation: the driver's low latency mode switched off (%s)", mode >= 2 ? "FrameGenReflexFix=2" : helped ? "it helped earlier in this session" : "it helped in an earlier session of this game");
        return;
    }
    const bool held = wait == 0 && fps > 5.0 && target > 0.0 && fps < 0.93 * target && gpuLoad > 0.0 && gpuLoad < 80.0;   // 0.8 until t22: Hellraiser went on at 48-58 of 60 for 2.5 minutes
    // t89: a second just at the limit doesn't start the count again (Control: 51-57 of 60 for a whole run with the GPU at 72 %)
    if (!held && slow > 0 && wait == 0 && target > 0.0 && fps < 0.975 * target && gpuLoad > 0.0 && gpuLoad < 85.0) return;
    if (!held) { slow = 0; sum = 0.0; return; }
    sum += fps;
    if (++slow < 5) return;
    before = sum / slow;
    LOGI("BFI Presenter: frame generation is held back: %.0f frames a second of %.0f with the GPU at %.0f%% -- trying the driver's low latency "
         "mode off (FrameGenReflexFix)", before, target, gpuLoad);
    on = true; state = 1; secs = 0; sum = 0.0;
}
}
