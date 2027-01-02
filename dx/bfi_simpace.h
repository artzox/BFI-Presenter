// BFI Presenter -- the game's frame start paced by the presenter instead of the driver's Reflex (ReflexOwnPacing, test, 1.0.79 t12;
// part of bfi_presenter.cpp). Direct3D 12 games with Reflex, without frame generation.
//
// Reflex's low-latency mode holds the start of each game frame so that its work reaches the GPU just as the GPU is done with the
// frame before. Behind the presenter the driver gets that wrong: it sees the presenter's 120 presents a second on the swap chain
// and held Oblivion back until the GPU stood idle 5.5 ms of every frame (33.6 fps; 48.7 with the game's Reflex off, but then
// 75 ms from a frame's start to its picture instead of 27). Here the driver's mode is off, and the game's own call of Reflex's
// sleep waits until the GPU is about to run out of work:
//   start of frame n = expected end of frame n-1 on the GPU - lead
// The ends come from the frames' fences (a thread of its own notes when each is done), which frame a present belongs to from the
// game's latency markers, a frame's GPU time and the lead (learned: longer while the GPU idles, shorter while it doesn't) once a
// second from the game's Reflex reports, which go on with the mode off.
namespace pace
{
struct MarkerParams { uint32_t version; uint32_t pad; uint64_t frameID; uint32_t type; };   // NV_LATENCY_MARKER_PARAMS, its start
static const int kN = 64;
static std::atomic<bool> asked{false};                   // the game switched Reflex on before its calls were watched: the driver said so
static std::atomic<const char *> why{"off"};             // for the settings window: why it isn't in use
struct Rec { std::atomic<UINT64> id{0}; std::atomic<double> doneT{0.0}; };
static Rec rec[kN];
static std::atomic<bool> on{false}, bad{false};
static std::atomic<int> simN{0};                         // simulation starts since last asked
static std::atomic<UINT64> lastSim{0}, presentId{0}, newestDone{0};
static std::atomic<double> gpuS{0.0}, leadS{0.0};        // a frame's GPU time and the lead, seconds
static std::atomic<long long> waitUs{0}; static std::atomic<int> waits{0};
static std::atomic<int> stuck{0};                       // frames in a row held for as long as it goes
static std::atomic<bool> run{false};
static HANDLE thread = nullptr;
static std::mutex qLk;
struct Item { UINT64 id, v; ID3D12Fence *f; };
static std::deque<Item> queue;                           // frames handed over, not done yet
static HANDLE wake = nullptr;

static bool Active() { return on.load(); }
static DWORD WINAPI DoneThread(void *)
{
    HANDLE ev = CreateEventA(nullptr, FALSE, FALSE, nullptr);
    while (run.load())
    {
        Item it = {};
        {
            std::lock_guard<std::mutex> l(qLk);
            if (!queue.empty()) { it = queue.front(); queue.pop_front(); }
        }
        if (!it.f) { WaitForSingleObject(wake, 50); continue; }
        while (run.load() && it.f->GetCompletedValue() < it.v)
        {
            if (FAILED(it.f->SetEventOnCompletion(it.v, ev))) break;
            WaitForSingleObject(ev, 100);
        }
        Rec &r = rec[it.id % kN];
        r.doneT.store(Now());
        r.id.store(it.id);
        newestDone.store(it.id);
        it.f->Release();
    }
    CloseHandle(ev);
    return 0;
}
static void Start()
{
    if (thread) return;
    if (!wake) wake = CreateEventA(nullptr, FALSE, FALSE, nullptr);
    for (Rec &r : rec) { r.id.store(0); r.doneT.store(0.0); }
    newestDone.store(0);
    run.store(true);
    thread = CreateThread(nullptr, 0, DoneThread, nullptr, 0, nullptr);
    if (thread) SetThreadPriority(thread, THREAD_PRIORITY_HIGHEST);
    else run.store(false);
}
static void Stop()                                       // the presenter stops
{
    on.store(false);
    if (thread)
    {
        run.store(false);
        SetEvent(wake);
        WaitForSingleObject(thread, 1000);
        CloseHandle(thread);
        thread = nullptr;
    }
    std::lock_guard<std::mutex> l(qLk);
    for (Item &i : queue) i.f->Release();
    queue.clear();
}
static void Marker(const void *p)                        // the game's latency markers, any thread
{
    const MarkerParams *m = (const MarkerParams *)p;
    if (!m) return;
    if (m->type == 0) { lastSim.store(m->frameID); simN.fetch_add(1); }   // simulation start
    else if (m->type == 4) presentId.store(m->frameID);  // present start
}
static void Submitted(ID3D12Fence *f, UINT64 v)          // the game's present thread: the frame's last work is on its queue
{
    if (!run.load() || !f) return;
    const UINT64 id = presentId.load();
    if (!id) return;
    f->AddRef();
    { std::lock_guard<std::mutex> l(qLk); queue.push_back({ id, v, f }); }
    SetEvent(wake);
}
// When frame n should start, from the newest frame done on the GPU; 0 = now.
static double StartTime(UINT64 n, UINT64 done, double doneT, double gpu, double lead)
{
    if (!done || done + 1 >= n) return 0.0;              // nothing left on the GPU
    const UINT64 j = n - 1 - done;                       // frames started before this one and not done
    if (j > 4) return 1e30;                              // too many on their way: held until some are done
    return doneT + (double)j * gpu - lead;
}
static void Wait(HANDLE timer)                           // in the game's Reflex sleep, at the start of a frame
{
    if (!on.load() || FgMaybe()) return;
    const double t0 = Now(), gpu = gpuS.load(), lead = leadS.load();
    if (gpu <= 0.0) return;
    const UINT64 n = lastSim.load() + 1;
    bool late = false;
    for (;;)
    {
        const double now = Now();
        if (!on.load()) break;
        if (now - t0 > 0.1) { late = true; break; }
        const UINT64 d = newestDone.load();
        const Rec &r = rec[d % kN];
        const double dt = r.doneT.load();
        if (r.id.load() != d) break;
        const double at = StartTime(n, d, dt, gpu, lead);
        if (at <= now) break;
        SleepUntil(std::min(at, now + 0.001), timer);
    }
    waitUs.fetch_add((long long)((Now() - t0) * 1e6));
    waits.fetch_add(1);
    if (!late) stuck.store(0);
    else if (stuck.fetch_add(1) >= 4) { bad.store(true); on.store(false); }   // the numbers don't add up in this game
}
// The lead after a second in which the GPU idled idleMs a frame and the frame start was held heldMs on average.
static double NextLead(double leadMs, double idleMs, double heldMs, bool capped)
{
    if (idleMs > 0.8 && heldMs > 0.3 && !capped) leadMs += std::min(3.0, 0.5 * idleMs + 0.3);
    else if (idleMs < 0.3) leadMs -= leadMs > 25.0 ? 2.0 : idleMs < 0.1 ? 1.0 : 0.5;
    return std::max(1.0, std::min(60.0, leadMs));
}
// Once a second, presenter thread: whether it can be used, then what it goes by.
// What the driver answered the game when it asked (many games do, every frame), while its own mode is in force. Only a yes
// counts: after the presenter's pacing the mode may not be back yet.
static void Status(bool low) { if (low && !asked.load() && !cost::noReflex) asked.store(true); }
static void Decide(bool want, const char *whyNot)
{
    static int last = -1;
    if (want && !asked.load() && !on.load() && g_nvGetSleepStatus)
    {
        // Set once at the game's start, before the hook (Hellraiser: Revival): asked of the driver instead
        IUnknown *dev = nullptr; bool seen;
        AcquireSRWLockShared(&g_rfxLock); dev = g_rfxDev; seen = g_rfxGameSeen; ReleaseSRWLockShared(&g_rfxLock);
        NvSleepStatus ss = {};
        ss.version = BFI_NVVER(NvSleepStatus);
        const int r = !seen && dev ? g_nvGetSleepStatus(dev, &ss) : -999;
        if (r == 0 && ss.lowLatency) asked.store(true);
        static int lastR = 12345;
        const int now = r * 2 + (ss.lowLatency ? 1 : 0);
        if (!seen && now != lastR)
        {
            lastR = now;
            LOGI("BFI Presenter: frame start paced by the presenter: the game's sleep mode was set before the presenter watched it; asked of the driver (device %p): result %d, low latency %d",
                 (void *)dev, r, (int)ss.lowLatency);
        }
    }
    const bool gameOn = [] { AcquireSRWLockShared(&g_rfxLock); const bool b = g_rfxGameSeen ? g_rfxGame.lowLatency != 0 : asked.load(); ReleaseSRWLockShared(&g_rfxLock); return b; }();
    if (!want) { bad.store(false); stuck.store(0); }
    const bool use = want && !bad.load() && gameOn && lastSim.load() != 0 && presentId.load() != 0;
    if (want) Start();
    if (!use) { on.store(false); gpuS.store(0.0); }
    const int st = use ? 1 : bad.load() ? 3 : want ? 2 : 0;
    if (st != last)
    {
        if (st == 1) LOGI("BFI Presenter: frame start paced by the presenter instead of the driver's Reflex (ReflexOwnPacing): on");
        else if (st == 3) LOGW("BFI Presenter: frame start paced by the presenter: given up -- frames were held for 0.1 s and more; the driver's Reflex again");
        else if (st == 2) LOGI("BFI Presenter: frame start paced by the presenter: waiting -- %s", gameOn ? "no latency markers from the game yet" : "the game's Reflex is off");
        else if (last > 0) LOGI("BFI Presenter: frame start paced by the presenter: off (%s)", whyNot);
        last = st;
    }
    why.store(!want ? whyNot : bad.load() ? "given up in this game, see the log" : !gameOn ? "the game's Reflex is off" : "no latency markers from the game");
    on.store(use);
}
static void Learn(const ReflexSecond &r, double gameFps, double load)   // load: the card, %, -1 not known
{
    static double logT = 0.0;
    const int n = waits.exchange(0);
    const double held = n ? waitUs.exchange(0) / 1000.0 / n : 0.0;
    if (!n) waitUs.store(0);
    if (!on.load() || r.frames <= 0 || r.gpuActiveMs <= 0.0) return;
    // t29: the reports' GPU frame time can be too short (God of War Ragnarok: 11.7 ms at 47.7 fps, shorter than its GPU's 19.7 ms of
    // work): the idle time read 0, the lead went down to 1 ms and the GPU ran dry (34 fps instead of 48)
    const double frameMs = std::max(r.gpuFrameMs, gameFps > 5.0 ? 1000.0 / gameFps : 0.0);
    // 1.0.80 t35: what is left of a frame after the game's work isn't idle time: the presenter works on the card too, and other programs. Taken
    // for it (1-3 ms a frame with the card 99.9% busy) the lead crept up to its limit within a minute or two, 60 ms, and every frame was started
    // far too early: up to 45 ms more from a frame's start to its end, for no frame more. The card's load tells the two apart.
    const double left = std::max(0.0, frameMs - r.gpuActiveMs);
    const double idle = load > 0.0 ? std::min(left, std::max(0.0, 100.0 - load) / 100.0 * frameMs) : left;
    if (gpuS.load() <= 0.0)
    {
        leadS.store(std::max(4.0, std::min(30.0, r.simGpuMs - r.gpuActiveMs + idle)) / 1000.0);
        gpuS.store(r.gpuActiveMs / 1000.0);
        return;
    }
    gpuS.store(0.5 * gpuS.load() + 0.5 * r.gpuActiveMs / 1000.0);
    // at the cap, held here or by the presenter at the present (t15 didn't know the latter: the lead grew to 51 ms at 36 fps in
    // Hellraiser: Revival, the GPU's idle time being the cap's)
    const int us = std::max(g_sleepLimitUs.load(), g_fgPaceUs.load());
    const bool capped = us > 0 && gameFps > 0.97e6 / us;
    if (!capped) leadS.store(NextLead(leadS.load() * 1000.0, idle, held, capped) / 1000.0);
    if (Now() - logT > 10.0)
    {
        logT = Now();
        LOGI("BFI Presenter: frame start paced by the presenter: GPU %.1f ms a frame, idle %.1f; started %.1f ms before the GPU is free, held %.1f ms; %.1f ms from a frame's start to its end on the GPU",
             r.gpuActiveMs, idle, leadS.load() * 1000.0, held, r.simGpuMs);
    }
}
}
