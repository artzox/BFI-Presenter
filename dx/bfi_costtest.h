// BFI Presenter -- cost test (test, 1.0.79 t10; part of bfi_presenter.cpp). Ctrl+Shift+T while standing still in the game: the
// parts of the presenter are switched off one after another, 8 s each, and the game's frame rate and GPU times under each are
// written to the log and to BFIPresenter_cost_<date>_<time>.txt beside it. The settings are put back at the end (or when the keys
// are pressed again); nothing is saved to the ini. Everything runs on the presenter thread, once a second.
namespace cost
{
struct Step { const char *name; bool noCap, noAhead, noWarp, noCrt, noHud, noBfi; };
static const Step kSteps[] = {
    { "as set",                                        false, false, false, false, false, false },
    { "cap off",                                       true,  false, false, false, false, false },
    { "cap off, no limit on frames ahead",             true,  true,  false, false, false, false },
    { "cap off, frame warp off",                       true,  false, true,  false, false, false },
    { "cap off, CRT hand-off off",                     true,  false, false, true,  false, false },
    { "cap off, frame warp and CRT hand-off off",      true,  false, true,  true,  false, false },
    { "cap off, HUD capture and HUD layer off",        true,  false, false, false, true,  false },
    { "cap off, BFI off",                              true,  false, false, false, false, true  },
    { "everything above off",                          true,  true,  true,  true,  true,  true  },
    { "as set, again",                                 false, false, false, false, false, false },
};
constexpr int kStepN = (int)(sizeof(kSteps) / sizeof(kSteps[0]));
constexpr int kSecs = 8, kSettle = 4;                    // each step: seconds, and how many of them aren't counted
struct Sum
{
    double v[9] = {}; int n[9] = {};
    void Add(int k, double x) { if (x >= 0.0) { v[k] += x; n[k]++; } }
    double Get(int k) const { return n[k] ? v[k] / n[k] : -1.0; }
};
static int step = -1, sec = 0;                           // presenter thread only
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
    if (k >= 0)
    {
        const Step &p = kSteps[k];
        if (p.noCap)   { n.gameCap = 0; n.autoCap = 0; }
        if (p.noAhead) { n.maxAhead = 0; n.autoAhead = 0; }
        if (p.noWarp)  n.frameWarp = 0;
        if (p.noCrt)   n.crtHandoff = 0;
        if (p.noHud)   n.warpGameHud = n.hudLayer = n.hudCapture = 0;
        if (p.noBfi)   n.enabled = 0;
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
    snprintf(line, sizeof(line), "%-44s %6s %9s %9s %9s %9s %9s %9s %9s %9s", "", "fps", "GPU frame", "GPU busy", "GPU idle", "game CPU", "sim>GPU", "GPU load", "flash ms", "moved ms");
    out(line);
    for (int k = 0; k < kStepN; k++)
    {
        const Sum &s = sum[k];
        if (!s.n[0]) continue;
        const double fr = s.Get(1), ac = s.Get(2);
        snprintf(line, sizeof(line), "%-44s %6.1f %9.2f %9.2f %9.2f %9.2f %9.2f %9.1f %9.2f %9.2f", kSteps[k].name, s.Get(0), fr, ac, fr >= 0.0 && ac >= 0.0 ? fr - ac : -1.0,
                 s.Get(3), s.Get(4), s.Get(5), s.Get(6), s.Get(7));
        out(line);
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
static void Tick(const Status &now, const ReflexSecond &r, double plainMs, double movedMs)
{
    if (asked)
    {
        asked = false;
        if (step >= 0) { End(false); return; }
        EnterCriticalSection(&g_cfgLock);
        kept = g_shared;
        LeaveCriticalSection(&g_cfgLock);
        for (int k = 0; k < kStepN; k++) sum[k] = Sum();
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
        s.Add(5, now.gpuLoad); s.Add(6, plainMs); s.Add(7, movedMs);
    }
    if (sec < kSecs) return;
    sec = 0;
    if (++step >= kStepN) { End(true); return; }
    LOGI("BFI Presenter: cost test: %d of %d: %s", step + 1, kStepN, kSteps[step].name);
    Use(step);
}
static void Stop() { if (step >= 0) End(false); }        // the presenter stops: the settings back
}
