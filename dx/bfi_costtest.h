// BFI Presenter -- cost test (test, 1.0.79 t10-t20; part of bfi_presenter.cpp). Ctrl+Shift+T while standing still in the game: the
// parts of the presenter are switched off one after another, 16 s each, and the game's frame rate and GPU times under each are
// written to the log and to BFIPresenter_cost_<date>_<time>.txt beside it. The settings are put back at the end (or when the keys
// are pressed again); nothing is saved to the ini. Everything runs on the presenter thread, once a second.
namespace cost
{
// What a step changes: c the cap and frame limits off, a frames ahead, warp, hand-off, HUD capture and BFI off, w frame warp off,
// h hand-off off, d dark refreshes left black, r the driver's Reflex off, o paced by the presenter, p by the driver's Reflex,
// l four more frames of latency, e only new frames presented (no repeats, no dark refreshes), s the driver's Reflex sleep not
// called, m flip metering (NvAPI_D3D12_SetFlipConfig) off, n off and reported as not available, 1 frame statistics as if each frame were shown when handed over, 2 frame statistics not available
struct Step { const char *name, *fl; };
// 1.0.79 t20: i, q, b the presenter's queue reported to the driver as out of band (NvAPI_D3D12_NotifyOutOfBandCommandQueue:
// ignore, present, render and present; it can't be taken back, so these come after the steps without), x a present marker too.
// t19 in Control Resonant: with only new frames presented, frame generation made 52 frames a second instead of 30.
static const Step kPlain[] = {
    { "the driver's Reflex", "p" }, { "paced by the presenter", "o" },
    { "cap off, paced by the presenter", "co" }, { "cap off, the driver's Reflex", "cp" },
    { "cap off, driver's Reflex, out of band: ignore", "cpi" }, { "cap off, driver's Reflex, out of band: present", "cpq" },
    { "cap off, driver's Reflex, out of band: both", "cpb" }, { "cap off, no Reflex at all", "cpr" },
};
static const Step kFg[] = {
    { "FG: as set", "" }, { "FG: out of band: ignore", "i" }, { "FG: out of band: present", "q" },
    { "FG: out of band: render and present", "b" }, { "FG: out of band: present, with markers", "qx" },
    { "FG: the driver's low latency mode off", "r" }, { "FG: only new frames presented", "e" },
};
static const Step *kSteps = kPlain;
static int kStepN = 8;
constexpr int kStepMax = 16;
constexpr int kSecs = 16, kSettle = 10;                  // each step: seconds, and how many of them aren't counted
struct Sum
{
    double v[11] = {}; int n[11] = {};
    void Add(int k, double x) { if (x >= 0.0) { v[k] += x; n[k]++; } }
    double Get(int k) const { return n[k] ? v[k] / n[k] : -1.0; }
};
static std::atomic<int> step{-1};                        // changed by the presenter thread only
static int sec = 0;
static std::atomic<bool> darkClear{false}, noDraw{false}, noReflex{false}, onlyNew{false}, skipSleep{false};
static std::atomic<bool> marks{false};                  // x
static std::atomic<int> meter{0};                        // 1, 2: m, n
static std::atomic<long> meterCalls{0};
static std::atomic<int> statMode{0};                     // 1, 2: see Step
static std::atomic<long> statCalls{0}, countCalls{0};    // GetFrameStatistics, GetLastPresentCount by the game (or its frame generation)
static bool extra = false;                               // four more frame-latency slots given to the game
static Sum lit, dark, moves, pass[1 + kCrtPostN];        // this second's GPU times on the presenter's queue: [0] ms, [1] a count
static bool Running() { return step.load(std::memory_order_relaxed) >= 0; }
static void Draw(bool d, double ms) { (d ? dark : lit).Add(0, ms); }
static void Moves(double ms) { moves.Add(0, ms); }
static void Pass(int k, double ms) { if (k >= 0 && k <= kCrtPostN) pass[k].Add(0, ms); }
struct PSum { double ms[3 + 1 + kCrtPostN] = {}; int n[3 + 1 + kCrtPostN] = {}; int secs = 0; };   // lit, dark, moves, the CRT passes
static PSum psum[kStepMax];
static Settings kept;
static Sum sum[kStepMax];
static bool asked = false;

static void Ask() { asked = true; }
// The switched parts of a into b, nothing else (the rest may have been changed in the settings window meanwhile).
static void Parts(Settings &b, const Settings &a)
{
    b.gameCap = a.gameCap; b.autoCap = a.autoCap; b.maxAhead = a.maxAhead; b.autoAhead = a.autoAhead; b.frameWarp = a.frameWarp;
    b.crtHandoff = a.crtHandoff; b.warpGameHud = a.warpGameHud; b.hudLayer = a.hudLayer; b.hudCapture = a.hudCapture; b.enabled = a.enabled; b.rfxOwnPace = a.rfxOwnPace;
}
static void Use(int k)
{
    Settings n = kept;
    const char *fl = k >= 0 ? kSteps[k].fl : "";
    auto has = [&](char c) { return strchr(fl, c) != nullptr; };
    if (has('c')) { n.gameCap = 0; n.autoCap = 0; }
    if (has('a'))
    {
        n.maxAhead = 0; n.autoAhead = 0;
        n.frameWarp = 0; n.crtHandoff = 0; n.warpGameHud = n.hudLayer = n.hudCapture = 0; n.enabled = 0;
    }
    if (has('o')) n.rfxOwnPace = 1;
    if (has('p')) n.rfxOwnPace = 0;
    if (has('w')) n.frameWarp = 0;
    if (has('h')) n.crtHandoff = 0;
    darkClear = has('d'); noReflex = has('r'); onlyNew = has('e'); skipSleep = has('s'); marks = has('x');
    if (has('i') || has('q') || has('b')) OobQueue(has('i') ? 2 : has('q') ? 1 : 3);
    meter = has('m') ? 1 : has('n') ? 2 : 0;
    statMode = has('1') ? 1 : has('2') ? 2 : 0;
    if (has('l') != extra && g_waitSem)
    {
        if (has('l')) ReleaseSemaphore(g_waitSem, 4, nullptr);
        else g_slotsOwed += 4;                           // the next four given back are kept
        extra = has('l');
    }
    EnterCriticalSection(&g_cfgLock);
    Parts(g_shared, n);
    g_cfgGen++;                                          // an open settings window takes them over
    LeaveCriticalSection(&g_cfgLock);
}
static void Report(bool whole)
{
    char path[MAX_PATH], line[480];
    SYSTEMTIME st; GetLocalTime(&st);
    snprintf(path, sizeof(path), "%.*sBFIPresenter_cost_%04d%02d%02d_%02d%02d%02d.txt", (int)(strlen(g_logPath) - strlen("BFIPresenter_log.csv")), g_logPath, st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    FILE *f = fopen(path, "w");
    auto out = [&](const char *t) { LOGI("BFI Presenter: cost test: %s", t); if (f) fprintf(f, "%s\n", t); };
    snprintf(line, sizeof(line), "BFI Presenter %s cost test%s -- -1 = not known (the times come from the game's Reflex reports)", BFI_ADDON_VERSION, whole ? "" : " (stopped early)");
    out(line);
    snprintf(line, sizeof(line), "%-44s %6s %6s %9s %9s %9s %9s %9s %9s %9s %9s %9s %9s", "", "fps", "real", "GPU frame", "GPU busy", "GPU idle", "game CPU", "sim>GPU", "GPU load", "sim ms", "stats/s", "count/s", "meter/s");
    out(line);
    for (int k = 0; k < kStepN; k++)
    {
        const Sum &s = sum[k];
        if (!s.n[0]) continue;
        const double fr = s.Get(1), ac = s.Get(2);
        snprintf(line, sizeof(line), "%-44s %6.1f %6.1f %9.2f %9.2f %9.2f %9.2f %9.2f %9.1f %9.2f %9.0f %9.0f %9.0f", kSteps[k].name, s.Get(0), s.Get(6), fr, ac, fr >= 0.0 && ac >= 0.0 ? fr - ac : -1.0,
                 s.Get(3), s.Get(4), s.Get(5), s.Get(2 + 5), s.Get(8), s.Get(9), s.Get(10));
        out(line);
    }
    out("The presenter's own drawing on the GPU: ms each (how many a second)");
    static const char *const kP[3] = { "lit", "dark", "motion" };
    for (int k = 0; k < kStepN; k++)
    {
        const PSum &s = psum[k];
        if (!s.secs) continue;
        double all = 0.0;
        std::string l;
        for (int i = 0; i < 4 + kCrtPostN; i++)
        {
            if (!s.n[i]) continue;
            if (i < 3) all += s.ms[i];
            char one[96];
            const char *nm = i < 3 ? kP[i] : i == 3 ? "CRT pattern" : kCrtPost[i - 4].entry;
            snprintf(one, sizeof(one), "%s%s %.2f (%.0f)", l.empty() ? "" : i == 3 ? "; of lit: " : ", ", nm, s.ms[i] / s.n[i], (double)s.n[i] / s.secs);
            l += one;
        }
        char head[96];
        snprintf(head, sizeof(head), "%-44s %5.0f ms a second: ", kSteps[k].name, all / s.secs);
        out((head + (l.empty() ? std::string("nothing drawn") : l)).c_str());
    }
    if (f) { fclose(f); LOGI("BFI Presenter: cost test: written to %s", path); }
    else LOGW("BFI Presenter: cost test: %s can't be made (error %lu)", path, GetLastError());
}
static void End(bool whole)
{
    Use(-1);
    Report(whole);
    step = -1;
    MessageBeep(whole ? MB_ICONASTERISK : MB_ICONHAND);
}
// Once a second, after the second's numbers are in.
static void Tick(const Status &now, const ReflexSecond &r)
{
    // the second's drawing, taken and emptied
    Sum d[4 + kCrtPostN] = { lit, dark, moves };
    for (int k = 0; k <= kCrtPostN; k++) { d[3 + k] = pass[k]; pass[k] = Sum(); }
    lit = dark = moves = Sum();
    const long statN = statCalls.exchange(0), countN = countCalls.exchange(0), meterN = meterCalls.exchange(0);
    if (asked)
    {
        asked = false;
        if (step >= 0) { End(false); return; }
        EnterCriticalSection(&g_cfgLock);
        kept = g_shared;
        LeaveCriticalSection(&g_cfgLock);
        const bool fg = now.fgActive != 0;               // with frame generation: its own steps
        kSteps = fg ? kFg : kPlain;
        kStepN = fg ? (int)(sizeof(kFg) / sizeof(kFg[0])) : (int)(sizeof(kPlain) / sizeof(kPlain[0]));
        for (int k = 0; k < kStepN; k++) { sum[k] = Sum(); psum[k] = PSum(); }
        step = 0; sec = 0;
        MessageBeep(MB_OK);
        LOGI("BFI Presenter: cost test: started (Ctrl+Shift+T), %d steps of %d s -- stand still until the second sound", kStepN, kSecs);
        Use(0);
        return;
    }
    if (step < 0) return;
    if (++sec > kSettle)
    {
        Sum &s = sum[step];
        s.Add(0, now.gameFps);
        if (r.frames > 0) { s.Add(1, r.gpuFrameMs); s.Add(2, r.gpuActiveMs); s.Add(3, r.simPresentMs); s.Add(4, r.simGpuMs); }
        s.Add(5, now.gpuLoad); s.Add(6, r.renderedFps);
        if (r.frames > 0) s.Add(7, r.simMs);
        s.Add(8, (double)statN); s.Add(9, (double)countN); s.Add(10, (double)meterN);
        PSum &q = psum[step];
        for (int i = 0; i < 4 + kCrtPostN; i++) { q.ms[i] += d[i].v[0]; q.n[i] += d[i].n[0]; }
        q.secs++;
    }
    if (sec < kSecs) return;
    sec = 0;
    if (++step >= kStepN) { End(true); return; }
    LOGI("BFI Presenter: cost test: %d of %d: %s", step.load() + 1, kStepN, kSteps[step].name);
    Use(step);
}
static void Stop() { if (step >= 0) End(false); }        // the presenter stops: the settings back
}
