// BFI Presenter (Vulkan) -- the driver's Reflex behind the presenter (1.0.79; part of bfi_presenter_vk.cpp), as the DX add-on:
//   FrameGenReflexFix  the driver's low latency mode off while it holds frame generation back (common/bfi_fgreflex.h)
//   ReflexOwnPacing    (test, off by default) the game's frame start paced by the presenter instead of the driver (dx/bfi_simpace.h)
//   Ctrl+Shift+T       cost test: parts of the presenter switched off in turn, the game's frame rate and GPU times under each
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

namespace pace
{
static const int kN = 64;
struct Rec { std::atomic<uint64_t> id{0}; std::atomic<double> t{0.0}; };
static Rec rec[kN];
static std::atomic<bool> on{false}, bad{false}, marks{false};
static std::atomic<const char *> why{"off"};             // for the settings window
static std::atomic<uint64_t> lastSim{0}, presentId{0}, newestDone{0}, staged{0};
static std::atomic<double> simT{-1e9}, presT{-1e9};      // the last markers
static std::atomic<long> simSec{0}, presSec{0};          // markers this second (the cost test's log)
static std::atomic<double> gpuS{0.0}, leadS{0.0};
static std::atomic<long long> waitUs{0}; static std::atomic<int> waits{0}, stuck{0};
static uint64_t key[kLr];                                // frame of the layer -> the game's frame number (written before lrStaged)

static void Reset()                                      // a new swap chain: frames are counted from 1 again
{
    for (Rec &r : rec) { r.id.store(0); r.t.store(0.0); }
    newestDone.store(0); staged.store(0);
}
static void Marker(const VkSetLatencyMarkerInfoNV *m)    // any thread of the game
{
    if (!m) return;
    if (m->marker == VK_LATENCY_MARKER_SIMULATION_START_NV) { lastSim.store(m->presentID); simT.store(Now()); simSec.fetch_add(1); }
    else if (m->marker == VK_LATENCY_MARKER_PRESENT_START_NV) { presentId.store(m->presentID); presT.store(Now()); presSec.fetch_add(1); }
}
// Without the game's markers its frames are counted by its presents.
static void Staged(uint64_t id) { key[id % kLr] = marks.load() ? presentId.load() : id; staged.store(id); }
static void Done(uint64_t id, double t)                  // the frame's copy is done on the GPU (the just-in-time watcher)
{
    const uint64_t k = key[id % kLr];
    Rec &r = rec[k % kN];
    r.t.store(t); r.id.store(k); newestDone.store(k);
}
// When frame n should start, from the newest frame done on the GPU; 0 = now.
static double StartTime(uint64_t n, uint64_t done, double doneT, double gpu, double lead)
{
    if (!done || done + 1 >= n) return 0.0;
    const uint64_t j = n - 1 - done;                     // frames started before this one and not done
    if (j > 4) return 1e30;
    return doneT + (double)j * gpu - lead;
}
static void Wait()                                       // in the game's Reflex sleep, at the start of a frame
{
    if (!on.load()) return;
    const double t0 = Now(), gpu = gpuS.load(), lead = leadS.load();
    if (gpu <= 0.0) return;
    const uint64_t n = (marks.load() ? lastSim.load() : staged.load()) + 1;
    bool late = false;
    for (;;)
    {
        const double now = Now();
        if (!on.load()) break;
        if (now - t0 > 0.1) { late = true; break; }
        const uint64_t d = newestDone.load();
        const Rec &r = rec[d % kN];
        const double dt = r.t.load();
        if (r.id.load() != d) break;
        const double at = StartTime(n, d, dt, gpu, lead);
        if (at <= now) break;
        SleepUntil(std::min(at, now + 0.001));
    }
    waitUs.fetch_add((long long)((Now() - t0) * 1e6));
    waits.fetch_add(1);
    if (!late) stuck.store(0);
    else if (stuck.fetch_add(1) >= 4) { bad.store(true); on.store(false); }
}
static double NextLead(double leadMs, double idleMs, double heldMs)
{
    if (idleMs > 0.8 && heldMs > 0.3) leadMs += std::min(3.0, 0.5 * idleMs + 0.3);
    else if (idleMs < 0.3) leadMs -= idleMs < 0.05 ? 2.0 : 0.5;
    return std::max(1.0, std::min(60.0, leadMs));
}
}

namespace rfx
{
// ---- the driver's mode, set from the game's calls
static std::mutex lk;
static VkLatencySleepModeInfoNV game = {};               // as the game set it last (without its limit)
static VkSwapchainKHR gameSc = VK_NULL_HANDLE;           // ... for this swap chain
static bool offNow = false;                              // the driver has it off for us
static bool WantOff() { return cost::noReflex.load() || pace::on.load() || fgr::Active(); }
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

// ---- the driver's report of the last second's frames (only asked for while it is needed)
struct Second { int frames = 0; double gpuFrame = -1, gpuActive = -1, simPresent = -1, simGpu = -1, sim = -1; };
static Second Read(DeviceData *d, VkDevice device, VkSwapchainKHR sc)
{
    Second o;
    static uint64_t seen = 0; static VkSwapchainKHR seenSc = VK_NULL_HANDLE;
    if (!d->GetLatencyTimingsNV || !GameLowLatency()) return o;
    if (sc != seenSc) { seenSc = sc; seen = 0; }
    VkLatencyTimingsFrameReportNV r[64] = {};
    for (auto &x : r) x.sType = VK_STRUCTURE_TYPE_LATENCY_TIMINGS_FRAME_REPORT_NV;
    VkGetLatencyMarkerInfoNV g = { VK_STRUCTURE_TYPE_GET_LATENCY_MARKER_INFO_NV };
    g.timingCount = 64; g.pTimings = r;
    d->GetLatencyTimingsNV(device, sc, &g);
    std::vector<VkLatencyTimingsFrameReportNV> v;
    for (uint32_t i = 0; i < 64 && i < g.timingCount; i++) if (r[i].presentID && r[i].gpuRenderEndTimeUs > r[i].gpuRenderStartTimeUs) v.push_back(r[i]);
    std::sort(v.begin(), v.end(), [](const VkLatencyTimingsFrameReportNV &a, const VkLatencyTimingsFrameReportNV &b) { return a.gpuRenderEndTimeUs < b.gpuRenderEndTimeUs; });
    double fr = 0, ac = 0, sp = 0, sg = 0, sm = 0; int n = 0;
    for (size_t i = 1; i < v.size(); i++)
    {
        const auto &a = v[i - 1], &b = v[i];
        if (b.gpuRenderEndTimeUs <= seen) continue;
        const double f = (double)(b.gpuRenderEndTimeUs - a.gpuRenderEndTimeUs) * 0.001;
        if (f <= 0.0 || f > 250.0) continue;
        fr += f;
        ac += (double)(b.gpuRenderEndTimeUs - std::max(b.gpuRenderStartTimeUs, a.gpuRenderEndTimeUs)) * 0.001;
        if (b.simStartTimeUs && b.gpuRenderEndTimeUs > b.simStartTimeUs) sg += (double)(b.gpuRenderEndTimeUs - b.simStartTimeUs) * 0.001;
        if (b.simStartTimeUs && b.presentStartTimeUs > b.simStartTimeUs) sp += (double)(b.presentStartTimeUs - b.simStartTimeUs) * 0.001;
        if (b.simEndTimeUs > b.simStartTimeUs) sm += (double)(b.simEndTimeUs - b.simStartTimeUs) * 0.001;
        n++;
    }
    if (!v.empty()) seen = v.back().gpuRenderEndTimeUs;
    if (n) { o.frames = n; o.gpuFrame = fr / n; o.gpuActive = ac / n; o.simPresent = sp / n; o.simGpu = sg / n; o.sim = sm / n; }
    return o;
}
}

namespace pace
{
static void Decide(bool want, const char *whyNot, bool reports)      // once a second, presenter thread
{
    static int last = -1;
    marks.store(Now() - simT.load() < 2.0 && Now() - presT.load() < 2.0);
    const bool gameOn = rfx::GameLowLatency();
    if (!want) { bad.store(false); stuck.store(0); }
    const bool use = want && gameOn && reports && !bad.load();
    if (!use) { on.store(false); gpuS.store(0.0); }
    const int st = use ? 1 : bad.load() ? 3 : want ? 2 : 0;
    why.store(!want ? whyNot : bad.load() ? "given up in this game, see the log" : !gameOn ? "the game's Reflex is off" : "no Reflex reports from the driver");
    if (st != last)
    {
        if (st == 1) LOGI("BFI Presenter: frame start paced by the presenter instead of the driver's Reflex (ReflexOwnPacing): on, frames counted by the game's %s", marks.load() ? "latency markers" : "presents");
        else if (st == 3) LOGW("BFI Presenter: frame start paced by the presenter: given up -- frames were held for 0.1 s and more; the driver's Reflex again");
        else if (st == 2) LOGI("BFI Presenter: frame start paced by the presenter: waiting -- %s", why.load());
        else if (last > 0) LOGI("BFI Presenter: frame start paced by the presenter: off (%s)", whyNot);
        last = st;
    }
    on.store(use);
}
static void Learn(const rfx::Second &r, bool capped)
{
    static double logT = 0.0;
    const int n = waits.exchange(0);
    const long long us = waitUs.exchange(0);
    const double held = n ? us / 1000.0 / n : 0.0;
    if (!on.load() || r.frames <= 0 || r.gpuActive <= 0.0) return;
    const double idle = std::max(0.0, r.gpuFrame - r.gpuActive);
    if (gpuS.load() <= 0.0)
    {
        leadS.store(std::max(4.0, std::min(30.0, r.simGpu - r.gpuActive + idle)) / 1000.0);
        gpuS.store(r.gpuActive / 1000.0);
        return;
    }
    gpuS.store(0.5 * gpuS.load() + 0.5 * r.gpuActive / 1000.0);
    if (!capped) leadS.store(NextLead(leadS.load() * 1000.0, idle, held) / 1000.0);
    if (Now() - logT > 10.0)
    {
        logT = Now();
        LOGI("BFI Presenter: frame start paced by the presenter: GPU %.1f ms a frame, idle %.1f; started %.1f ms before the GPU is free, held %.1f ms; %.1f ms from a frame's start to its end on the GPU",
             r.gpuActive, idle, leadS.load() * 1000.0, held, r.simGpu);
    }
}
}

namespace cost
{
// c the cap and frame limits off, r the driver's low latency mode off, o paced by the presenter, p not paced by it, w frame warp off,
// u HUD capture off, k FrameGenReflexFix not at work
struct Step { const char *name, *fl; };
static const Step kPlain[] = {
    { "the driver's Reflex", "p" }, { "low latency mode off", "pr" }, { "paced by the presenter", "o" },
    { "cap off, the driver's Reflex", "cp" }, { "cap off, low latency mode off", "cpr" }, { "cap off, paced by the presenter", "co" },
    { "cap off, mode off, frame warp off", "cprw" }, { "cap off, mode off, HUD capture off", "cpru" }, { "the driver's Reflex, again", "p" },
};
static const Step kFg[] = {
    { "FG: as set", "" }, { "FG: the driver's low latency mode on", "k" }, { "FG: the driver's low latency mode off", "r" },
    { "FG: mode off, cap and limits off", "rc" }, { "FG: as set, again", "" },
};
static const Step *kSteps = kPlain;
static int kStepN = 9;
constexpr int kStepMax = 12, kSecs = 15, kSettle = 9;
struct Sum { double v[12] = {}; int n[12] = {};
    void Add(int k, double x) { if (x >= 0.0) { v[k] += x; n[k]++; } }
    double Get(int k) const { return n[k] ? v[k] / n[k] : -1.0; } };
static Sum sum[kStepMax];
static int sec = 0;
static Settings kept;
static std::atomic<bool> asked{false};
static void Beep(bool good)
{
#ifdef _WIN32
    MessageBeep(good ? MB_ICONASTERISK : MB_ICONHAND);
#else
    (void)good;
#endif
}
// The switched parts only: the rest may be changed in the window meanwhile. With g_cfgLock held.
static void Use(int k)
{
    const char *fl = k >= 0 ? kSteps[k].fl : "";
    auto has = [&](char c) { return strchr(fl, c) != nullptr; };
    noReflex = has('r'); keepDrv = has('k');
    g_shared.gameCap = has('c') ? 0 : kept.gameCap;
    g_shared.autoCap = has('c') ? 0 : kept.autoCap;
    g_shared.frameWarp = has('w') ? 0 : kept.frameWarp;
    g_shared.hudCapture = has('u') ? 0 : kept.hudCapture;
    g_shared.rfxOwnPace = has('o') ? 1 : has('p') ? 0 : kept.rfxOwnPace;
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
    snprintf(line, sizeof(line), "BFI Presenter (Vulkan) %s cost test%s -- -1 = not known (the GPU times come from the driver's Reflex reports)", BFI_VERSION, whole ? "" : " (stopped early)");
    out(line);
    snprintf(line, sizeof(line), "%-38s %6s %9s %9s %9s %8s %8s %8s %8s %7s %7s %7s", "", "fps", "GPU frame", "GPU busy", "GPU idle", "game CPU", "sim>GPU", "sim ms", "GPU load", "sleeps", "sim mk", "pres mk");
    out(line);
    for (int k = 0; k < kStepN; k++)
    {
        const Sum &s = sum[k];
        if (!s.n[0]) continue;
        const double fr = s.Get(1), ac = s.Get(2);
        snprintf(line, sizeof(line), "%-38s %6.1f %9.2f %9.2f %9.2f %8.2f %8.2f %8.2f %8.1f %7.1f %7.1f %7.1f", kSteps[k].name, s.Get(0), fr, ac, fr >= 0.0 && ac >= 0.0 ? fr - ac : -1.0,
                 s.Get(3), s.Get(4), s.Get(5), s.Get(6), s.Get(7), s.Get(8), s.Get(9));
        out(line);
    }
    if (f) { fclose(f); LOGI("BFI Presenter: cost test: written to %s", path.c_str()); }
    else LOGW("BFI Presenter: cost test: %s can't be made", path.c_str());
}
static void End(bool whole) { Use(-1); Report(whole); step = -1; Beep(whole); }
// Once a second, presenter thread, with g_cfgLock held (the second's block has it).
static void Tick(double fps, double load, const rfx::Second &r, long sleeps, bool fg)
{
    const long sm = pace::simSec.exchange(0), pm = pace::presSec.exchange(0);
    if (asked.exchange(false))
    {
        if (step >= 0) { End(false); return; }
        kept = g_shared;
        kSteps = fg ? kFg : kPlain;
        kStepN = fg ? (int)(sizeof(kFg) / sizeof(kFg[0])) : (int)(sizeof(kPlain) / sizeof(kPlain[0]));
        for (Sum &s : sum) s = Sum();
        step = 0; sec = 0;
        Beep(true);
        LOGI("BFI Presenter: cost test: started (Ctrl+Shift+T), %d steps of %d s -- stand still until the second sound", kStepN, kSecs);
        Use(0);
        return;
    }
    if (step < 0) return;
    if (++sec > kSettle)
    {
        Sum &s = sum[step];
        s.Add(0, fps);
        if (r.frames > 0) { s.Add(1, r.gpuFrame); s.Add(2, r.gpuActive); s.Add(3, r.simPresent); s.Add(4, r.simGpu); s.Add(5, r.sim); }
        s.Add(6, load); s.Add(7, (double)sleeps); s.Add(8, (double)sm); s.Add(9, (double)pm);
    }
    if (sec < kSecs) return;
    sec = 0;
    if (++step >= kStepN) { End(true); return; }
    LOGI("BFI Presenter: cost test: %d of %d: %s", step.load() + 1, kStepN, kSteps[step].name);
    Use(step);
}
static void Stop() { if (step >= 0) { std::lock_guard<std::mutex> l(g_cfgLock); End(false); } fgr::Stop(); pace::on = false; pace::Reset(); }   // the presenter stops: the settings back
}
