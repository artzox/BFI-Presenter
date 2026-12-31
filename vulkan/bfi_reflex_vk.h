// BFI Presenter (Vulkan) -- the driver's Reflex behind the presenter (1.0.79; part of bfi_presenter_vk.cpp), as the DX add-on:
//   FrameGenReflexFix  the driver's low latency mode off while it holds frame generation back (common/bfi_fgreflex.h)
//   Ctrl+Shift+T       cost test: parts of the presenter switched off in turn, the game's frame rate and the GPU's load under each
// The driver's low latency mode counts the presents on the swap chain. Those are the presenter's, one per refresh, repeats
// included. The game's Reflex calls keep coming either way; only the mode the driver gets changes, and that from the game's own
// calls (its thread), never from the presenter's.
namespace cost
{
static std::atomic<bool> noReflex{false}, keepDrv{false};
static std::atomic<int> step{-1};
static bool Running() { return step.load(std::memory_order_relaxed) >= 0; }
}
#include "../common/bfi_fgreflex.h"
#include "../common/bfi_tones.h"

namespace rfx
{
// ---- the driver's mode, set from the game's calls
static std::mutex lk;
static VkLatencySleepModeInfoNV game = {};               // as the game set it last (without its limit)
static VkSwapchainKHR gameSc = VK_NULL_HANDLE;           // ... for this swap chain
static bool offNow = false;                              // the driver has it off for us
static bool WantOff() { return cost::noReflex.load() || fgr::Active(); }
static VkResult Apply(DeviceData *d, VkDevice device, VkSwapchainKHR sc, const VkLatencySleepModeInfoNV &g, bool off)
{
    VkLatencySleepModeInfoNV m = g;
    if (off) { m.lowLatencyMode = VK_FALSE; m.lowLatencyBoost = VK_FALSE; m.minimumIntervalUs = 0; }
    return d->SetLatencySleepModeNV(device, sc, &m);
}
static VkResult GameSet(DeviceData *d, VkDevice device, VkSwapchainKHR sc, const VkLatencySleepModeInfoNV *info)
{
    if (!info || !g_active) return d->SetLatencySleepModeNV(device, sc, info);
    std::lock_guard<std::mutex> l(lk);
    VkLatencySleepModeInfoNV m = *info;
    m.minimumIntervalUs = 0;                             // the driver's limit counts the presenter's presents (it collapsed DX games to ~7 fps)
    game = m; game.pNext = nullptr; gameSc = sc;
    const bool off = info->lowLatencyMode && WantOff();
    offNow = off;
    return Apply(d, device, sc, m, off);
}
static void AtSleep(DeviceData *d, VkDevice device, VkSwapchainKHR sc)      // the game's sleep: the mode follows here
{
    if (!g_active || !d->SetLatencySleepModeNV) return;
    std::lock_guard<std::mutex> l(lk);
    if (gameSc != sc || !game.lowLatencyMode) return;
    const bool off = WantOff();
    if (off == offNow) return;
    offNow = off;
    const VkResult r = Apply(d, device, sc, game, off);
    LOGI("BFI Presenter: the driver's low latency mode %s (result %d)", off ? "switched off" : "is the game's again", (int)r);
}
static bool GameLowLatency() { std::lock_guard<std::mutex> l(lk); return gameSc != VK_NULL_HANDLE && game.lowLatencyMode; }
}

// The driver's own frame reports aren't used: behind the presenter they come out wrong on Vulkan (650 ms a frame, Uncharted).
namespace cost
{
// c the cap and frame limits off, r the driver's low latency mode off, w frame warp off,
// u HUD capture off, k FrameGenReflexFix not at work
struct Step { const char *name, *fl; };
static const Step kPlain[] = {
    { "as set", "" }, { "low latency mode off", "r" }, { "cap off", "c" }, { "cap off, low latency mode off", "cr" },
    { "cap off, mode off, frame warp off", "crw" }, { "cap off, mode off, HUD capture off", "cru" }, { "as set, again", "" },
};
static const Step kFg[] = {
    { "FG: as set", "" }, { "FG: the driver's low latency mode on", "k" }, { "FG: the driver's low latency mode off", "r" },
    { "FG: mode off, cap and limits off", "rc" }, { "FG: as set, again", "" },
};
static const Step *kSteps = kPlain;
static int kStepN = 7;
constexpr int kStepMax = 12, kSecs = 15, kSettle = 9;
struct Sum { double v[3] = {}; int n[3] = {};
    void Add(int k, double x) { if (x >= 0.0) { v[k] += x; n[k]++; } }
    double Get(int k) const { return n[k] ? v[k] / n[k] : -1.0; } };
static Sum sum[kStepMax];
static int sec = 0;
static Settings kept;
static std::atomic<bool> asked{false};
// The switched parts only: the rest may be changed in the window meanwhile. With g_cfgLock held.
static void Use(int k)
{
    const char *fl = k >= 0 ? kSteps[k].fl : "";
    auto has = [&](char c) { return strchr(fl, c) != nullptr; };
    noReflex = has('r'); keepDrv = has('k');
    g_shared.gameCap = has('c') ? 0 : kept.gameCap;
    g_shared.autoCap = has('c') ? 0 : kept.autoCap;
    g_shared.frameWarp = has('w') ? 0 : kept.frameWarp;
    g_shared.hudCapture = has('u') ? 0 : kept.hudCapture; g_shared.hudAuto = has('u') ? 0 : kept.hudAuto;
    g_cfgGen++;                                          // an open settings window takes them over
}
static void Report(bool whole)
{
    char name[80], line[480];
    time_t now = time(nullptr); struct tm lt;
#ifdef _WIN32
    localtime_s(&lt, &now);
#else
    localtime_r(&now, &lt);
#endif
    snprintf(name, sizeof(name), "BFIPresenterVK_cost_%04d%02d%02d_%02d%02d%02d.txt", lt.tm_year + 1900, lt.tm_mon + 1, lt.tm_mday, lt.tm_hour, lt.tm_min, lt.tm_sec);
    const std::string path = g_outDir + name;
    FILE *f = fopen(path.c_str(), "w");
    auto out = [&](const char *t) { LOGI("BFI Presenter: cost test: %s", t); if (f) fprintf(f, "%s\n", t); };
    snprintf(line, sizeof(line), "BFI Presenter (Vulkan) %s cost test%s -- -1 = not known", BFI_VERSION, whole ? "" : " (stopped early)");
    out(line);
    snprintf(line, sizeof(line), "%-38s %8s %9s %9s", "", "fps", "rendered", "GPU load");
    out(line);
    for (int k = 0; k < kStepN; k++)
    {
        const Sum &s = sum[k];
        if (!s.n[0]) continue;
        snprintf(line, sizeof(line), "%-38s %8.1f %9.1f %9.1f", kSteps[k].name, s.Get(0), s.Get(1), s.Get(2));
        out(line);
    }
    if (f) { fclose(f); LOGI("BFI Presenter: cost test: written to %s", path.c_str()); }
    else LOGW("BFI Presenter: cost test: %s can't be made", path.c_str());
}
static void End(bool whole) { Use(-1); Report(whole); step = -1; tones::Play(whole ? tones::Done : tones::Stopped); }
// Once a second, presenter thread, with g_cfgLock held (the second's block has it).
static void Tick(double fps, double load, long sleeps, bool fg)
{
    if (asked.exchange(false))
    {
        if (step >= 0) { End(false); return; }
        kept = g_shared;
        kSteps = fg ? kFg : kPlain;
        kStepN = fg ? (int)(sizeof(kFg) / sizeof(kFg[0])) : (int)(sizeof(kPlain) / sizeof(kPlain[0]));
        for (Sum &s : sum) s = Sum();
        step = 0; sec = 0;
        tones::Play(tones::Start);
        LOGI("BFI Presenter: cost test: started (Ctrl+Shift+T), %d steps of %d s -- stand still until the second sound", kStepN, kSecs);
        Use(0);
        return;
    }
    if (step < 0) return;
    if (++sec > kSettle)
    {
        Sum &s = sum[step];
        s.Add(0, fps); s.Add(1, sleeps > 0 ? (double)sleeps : -1.0); s.Add(2, load);
    }
    if (sec < kSecs) return;
    sec = 0;
    if (++step >= kStepN) { End(true); return; }
    LOGI("BFI Presenter: cost test: %d of %d: %s", step.load() + 1, kStepN, kSteps[step].name);
    Use(step);
}
static void Stop() { if (step >= 0) { std::lock_guard<std::mutex> l(g_cfgLock); End(false); } fgr::Stop(); }   // the presenter stops: the settings back
}
