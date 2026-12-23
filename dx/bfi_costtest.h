// BFI Presenter -- cost test (test, 1.0.79 t10, t11; part of bfi_presenter.cpp). Ctrl+Shift+T while standing still in the game: the
// parts of the presenter are switched off one after another, 8 s each, and the game's frame rate and GPU times under each are
// written to the log and to BFIPresenter_cost_<date>_<time>.txt beside it. The settings are put back at the end (or when the keys
// are pressed again); nothing is saved to the ini. Everything runs on the presenter thread, once a second.
namespace cost
{
struct Step { const char *name; bool noCap, allOff, noWarp, noCrt, darkClear, noDraw, noReflex, latency3; };
static const Step kSteps[] = {                           // allOff: the cap, frames ahead, warp, hand-off, HUD capture and BFI off
    { "as set",                                          false, false, false, false, false, false, false, false },
    { "cap off",                                         true, false, false, false, false, false, false, false },
    { "cap off, dark refreshes left black",              true, false, false, false, true, false, false, false },
    { "cap off, frame warp off",                         true, false, true, false, false, false, false, false },
    { "cap off, CRT hand-off off",                       true, false, false, true, false, false, false, false },
    { "cap off, the game's Reflex off",                  true, false, false, false, false, false, true, false },
    { "cap off, 2 more frames of latency",               true, false, false, false, false, false, false, true },
    { "all off",                                         true, true, false, false, false, false, false, false },
    { "all off, nothing drawn",                          true, true, false, false, false, true, false, false },
    { "all off, the game's Reflex off",                  true, true, false, false, false, false, true, false },
    { "all off, 2 more frames of latency",               true, true, false, false, false, false, false, true },
    { "all off, nothing drawn, no Reflex, latency",      true, true, false, false, false, true, true, true },
    { "as set, again",                                   false, false, false, false, false, false, false, false },
};
constexpr int kStepN = (int)(sizeof(kSteps) / sizeof(kSteps[0]));
constexpr int kSecs = 8, kSettle = 4;                    // each step: seconds, and how many of them aren't counted
struct Sum
{
    double v[9] = {}; int n[9] = {};
    void Add(int k, double x) { if (x >= 0.0) { v[k] += x; n[k]++; } }
    double Get(int k) const { return n[k] ? v[k] / n[k] : -1.0; }
};
static std::atomic<int> step{-1};                        // changed by the presenter thread only
static int sec = 0;
static std::atomic<bool> darkClear{false}, noDraw{false}, noReflex{false};
static bool extra = false;                               // two more frame-latency slots given to the game
static Sum lit, dark, moves, pass[1 + kCrtPostN];        // this second's GPU times on the presenter's queue: [0] ms, [1] a count
static bool Running() { return step.load(std::memory_order_relaxed) >= 0; }
static void Draw(bool d, double ms) { (d ? dark : lit).Add(0, ms); }
static void Moves(double ms) { moves.Add(0, ms); }
static void Pass(int k, double ms) { if (k >= 0 && k <= kCrtPostN) pass[k].Add(0, ms); }
struct PSum { double ms[3 + 1 + kCrtPostN] = {}; int n[3 + 1 + kCrtPostN] = {}; int secs = 0; };   // lit, dark, moves, the CRT passes
static PSum psum[kStepN];
static Settings kept;
static Sum sum[kStepN];
static bool asked = false;

static void Ask() { asked = true; }
// The switched parts of a into b, nothing else (the rest may have been changed in the settings window meanwhile).
static void Parts(Settings &b, const Settings &a)
{
    b.gameCap = a.gameCap; b.autoCap = a.autoCap; b.maxAhead = a.maxAhead; b.autoAhead = a.autoAhead; b.frameWarp = a.frameWarp;
    b.crtHandoff = a.crtHandoff; b.warpGameHud = a.warpGameHud; b.hudLayer = a.hudLayer; b.hudCapture = a.hudCapture; b.enabled = a.enabled;
}
static void Use(int k)
{
    Settings n = kept;
    const Step off = {}, &p = k >= 0 ? kSteps[k] : off;
    if (p.noCap) { n.gameCap = 0; n.autoCap = 0; }
    if (p.allOff)
    {
        n.maxAhead = 0; n.autoAhead = 0;
        n.frameWarp = 0; n.crtHandoff = 0; n.warpGameHud = n.hudLayer = n.hudCapture = 0; n.enabled = 0;
    }
    if (p.noWarp) n.frameWarp = 0;
    if (p.noCrt)  n.crtHandoff = 0;
    darkClear = p.darkClear; noDraw = p.noDraw; noReflex = p.noReflex;
    if (p.latency3 != extra && g_waitSem)
    {
        if (p.latency3) ReleaseSemaphore(g_waitSem, 2, nullptr);
        else g_slotsOwed += 2;                           // the next two given back are kept
        extra = p.latency3;
    }
    EnterCriticalSection(&g_cfgLock);
    Parts(g_shared, n);
    g_cfgGen++;                                          // an open settings window takes them over
    LeaveCriticalSection(&g_cfgLock);
}
static void Report(bool whole)
{
    char path[MAX_PATH], line[400];
    SYSTEMTIME st; GetLocalTime(&st);
    snprintf(path, sizeof(path), "%.*sBFIPresenter_cost_%04d%02d%02d_%02d%02d%02d.txt", (int)(strlen(g_logPath) - strlen("BFIPresenter_log.csv")), g_logPath, st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    FILE *f = fopen(path, "w");
    auto out = [&](const char *t) { LOGI("BFI Presenter: cost test: %s", t); if (f) fprintf(f, "%s\n", t); };
    snprintf(line, sizeof(line), "BFI Presenter %s cost test%s -- -1 = not known (the times come from the game's Reflex reports)", BFI_ADDON_VERSION, whole ? "" : " (stopped early)");
    out(line);
    snprintf(line, sizeof(line), "%-44s %6s %9s %9s %9s %9s %9s %9s", "", "fps", "GPU frame", "GPU busy", "GPU idle", "game CPU", "sim>GPU", "GPU load");
    out(line);
    for (int k = 0; k < kStepN; k++)
    {
        const Sum &s = sum[k];
        if (!s.n[0]) continue;
        const double fr = s.Get(1), ac = s.Get(2);
        snprintf(line, sizeof(line), "%-44s %6.1f %9.2f %9.2f %9.2f %9.2f %9.2f %9.1f", kSteps[k].name, s.Get(0), fr, ac, fr >= 0.0 && ac >= 0.0 ? fr - ac : -1.0,
                 s.Get(3), s.Get(4), s.Get(5));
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
    if (asked)
    {
        asked = false;
        if (step >= 0) { End(false); return; }
        EnterCriticalSection(&g_cfgLock);
        kept = g_shared;
        LeaveCriticalSection(&g_cfgLock);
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
        s.Add(5, now.gpuLoad);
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
