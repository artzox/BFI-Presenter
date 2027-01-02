// BFI Presenter -- the game's frames kept from piling up while frame generation runs with the driver's low latency mode off
// (FrameGenQueue, 1.0.80 t7; part of bfi_presenter.cpp, after bfi_fgreflex.h).
// With that mode off nothing keeps the game's frames short of the GPU but the presenter's frame limit, and that only while the GPU
// is quicker than it. Once a slow stretch (a load) let them pile up, they stayed so: Control Resonant with about 4 frames on
// their way, 170-250 ms from a frame's start to its end on the GPU, and 50-60 ms of GPU work a frame -- against 28-30 ms in the
// same places with none waiting, which the limit holds at 60 fps. So each frame's start waits, in the game's own call of Reflex's
// sleep, until at most one frame handed to the upscaler is unfinished on the GPU (a number the GPU writes after each upscaler call).
namespace fgq
{
static std::atomic<uint32_t> rec{0};                     // upscaler calls recorded, numbered
static std::atomic<volatile uint32_t *> done{nullptr};   // the newest the GPU has finished
static std::atomic<long long> waitUs{0};
static std::atomic<int> starts{0}, held{0}, late{0};
static std::atomic<double> offT{0.0};                    // left alone until then (it held frames for as long as it goes)
static const uint32_t kMost = 1;                         // unfinished ones allowed as a frame starts
static bool Full(uint32_t r, uint32_t d) { const uint32_t n = r - d; return r && d && n > kMost && n < 16; }
static void Wait(HANDLE timer)                           // the game's thread, at the start of a frame
{
    volatile uint32_t *p = done.load();
    if (!p) return;
    const double t0 = Now();
    if (t0 < offT.load()) return;
    starts.fetch_add(1);
    if (!Full(rec.load(), *p)) { late = 0; return; }
    bool slow = false;
    while (Full(rec.load(), *p))
    {
        const double now = Now();
        if (now - t0 > 0.1) { slow = true; break; }
        SleepUntil(now + 0.0005, timer);
    }
    held.fetch_add(1);
    waitUs.fetch_add((long long)((Now() - t0) * 1e6));
    if (!slow) late = 0;
    else if (late.fetch_add(1) >= 9) { offT = Now() + 10.0; late = 0; }
}
static void Report(double t, bool on)                    // once a second, presenter thread
{
    static double last = 0.0; static int logs = 0;
    if (t - last < 10.0) return;
    last = t;
    const int n = starts.exchange(0), h = held.exchange(0); const long long us = waitUs.exchange(0);
    if (on && n > 0 && h > 0 && logs < 60)
    {
        logs++;
        LOGI("BFI Presenter: frame generation: last 10 s: %d of %d frame starts waited for the GPU (%.1f ms on average) so that frames don't pile up%s",
             h, n, us / 1000.0 / h, t < offT.load() ? "; left alone for 10 s, the GPU took too long" : "");
    }
}
}
