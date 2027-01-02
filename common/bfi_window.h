// BFI Presenter -- the settings window (1.0.80), of the DX add-on (part of bfi_presenter.cpp) and the Vulkan layer (BFI_VK, part of
// bfi_presenter_vk.cpp): one window, so the two can't drift apart. Its rows and sections: common/bfi_ui.h.
//
// Top to bottom: the version, Simple / Full and BFI on / off; a status box (how the motion is, what limits the game, warnings);
// the tabs; the tab's settings; in Full, what the setting under the mouse does; unsaved changes, Undo and Save.
// Simple or Full, the last tab and the shortcut keys are kept for all games (common/bfi_keys.h), the settings per game.
namespace window
{
#ifndef BFI_VK
namespace gm = gmo;
#else
namespace gm = gvk;
#endif
using ui::kFull; using ui::kMain;
static const Settings kDef;                                  // the defaults, for "reset"
enum Tab { Picture, Pacing, Warp, Help, Tabs };
static const char *kTabs[Tabs] = { "Picture", "Frame pacing", "Fill missing frames", "Help" };
#ifndef BFI_VK
#define kNextBuf "Applies at the game's next resize."
#define kNextHow "at the game's next resize: change the resolution or display mode once (and back), or restart the game."
#else
#define kNextBuf "Applies when the swap chain is made again."
#define kNextHow "when the swap chain is made again: press {vk}, or restart the game."
#endif
static int  tab = Picture;
static bool ready = false;                                   // Simple / Full and the tab read from the user's file
static bool hudAdjust = false;                               // "Adjust the HUD" opened
static std::string keyMsg;                                   // under the shortcut being set
static bool folderFail = false;

// ---------------------------------------------------------------- small helpers
static bool Open(const char *what)                           // a web page or a folder
{
    typedef HINSTANCE (WINAPI *PFN)(HWND, LPCSTR, LPCSTR, LPCSTR, LPCSTR, INT);
    HMODULE sh = LoadLibraryW(L"shell32.dll");               // on the click only, so the add-on links nothing new
    PFN f = sh ? (PFN)(void *)GetProcAddress(sh, "ShellExecuteA") : nullptr;
    return f && (INT_PTR)f(nullptr, "open", what, nullptr, nullptr, SW_SHOWNORMAL) > 32;
}
static std::string Folder()
{
    std::string p = g_iniPath;
    const size_t k = p.rfind('\\');
    return k == std::string::npos ? std::string(".") : p.substr(0, k);
}
#ifndef BFI_VK
static bool EvenPaused() { return evp::paused.load(); }
static int CrtState() { return crt::StateNow(); }
static int FgFactor() { return g_sleepFgFactor.load(); }
static const char *const kLogFile = "ReShade.log";
#else
static bool EvenPaused() { return false; }
static int CrtState() { return crtvk::state.load(); }
static int FgFactor() { return g_vkFgFactor.load(); }
static const char *const kLogFile = "BFIPresenterVK.log";
static void IniWriteInt(const char *k, int v) { char b[16]; snprintf(b, sizeof(b), "%d", v); SaveKey(k, b); }
#endif
static double StrobeHz(const Status &st, const Settings &s) { return st.refreshHz > 1.0 ? st.refreshHz / std::max(1, s.frames) : 0.0; }

// ---------------------------------------------------------------- undo
// Only what a change touched is put back (compared in 4-byte steps: the settings are ints, floats and one text), so a shortcut
// used meanwhile isn't undone with it.
struct Step { Settings a, b; };
static std::vector<Step> undo;
static Settings snap;                                        // the settings before the mouse button went down
static bool pushed = false;
static void Changed(const Settings &now)
{
    if (!pushed) { undo.push_back({ snap, now }); if (undo.size() > 64) undo.erase(undo.begin()); pushed = true; }
    else if (!undo.empty()) undo.back().b = now;             // the same drag goes on
}
static void UndoLast(Settings &s)
{
    if (undo.empty()) return;
    const Step u = undo.back(); undo.pop_back();
    static_assert(sizeof(Settings) % 4 == 0, "compared in 4-byte steps");
    for (size_t i = 0; i < sizeof(Settings); i += 4)
        if (memcmp((const char *)&u.a + i, (const char *)&u.b + i, 4) != 0) memcpy((char *)&s + i, (const char *)&u.a + i, 4);
}
// The file as it is; Undo brings back what that replaced
static void ReloadIni(const Settings &was)
{
    LoadShared();
    Settings now;
#ifndef BFI_VK
    EnterCriticalSection(&g_cfgLock); now = g_shared; LeaveCriticalSection(&g_cfgLock);
#else
    { std::lock_guard<std::mutex> l(g_cfgLock); now = g_shared; }
#endif
    if (memcmp(&was, &now, sizeof(Settings)) == 0) return;
    undo.push_back({ was, now }); if (undo.size() > 64) undo.erase(undo.begin());
}
// How many settings differ from the file
static int Unsaved(const Settings &s)
{
    static int n = 0;
    static double nextT = 0.0;
    static Settings last;
    const double t = Now();
    if (t < nextT && memcmp(&last, &s, sizeof(s)) == 0) return n;
    nextT = t + 0.5; last = s;
    std::unique_lock<std::mutex> l(g_iniMx, std::try_to_lock);
    if (!l.owns_lock()) return n;
    n = 0;
    for (auto &k : SettingsKeys(s))
    {
        if (k.first == "FrameWarpHudLayerDebug") continue;   // for the session only
        if (g_tryDef && TryKey(k.first.c_str())) continue;    // never saved while the defaults are tried
        const std::string *b = IniSync::Find(g_iniBase, k.first);
        if (!b || *b != k.second) n++;
    }
    return n;
}

// ---------------------------------------------------------------- the status box
struct Head { int level; const char *key; std::string text; };        // 0 good, 1 uneven, 2 bad, 3 neither (off, waiting)
static double CapRate(const Status &st, const Settings &s)            // the frame rate the game is held to now (0 = none)
{
    if (st.refreshHz <= 1.0) return 0.0;
    if (s.gameCap == 6 && !st.fgActive) return st.autoFps > 0.0f ? st.autoFps : std::min((double)s.capFps, st.refreshHz);
    if (s.gameCap == 0 || st.fgActive) return 0.0;
    if (s.gameCap == 1) return s.autoCap && !st.autoCapDown ? st.refreshHz : st.refreshHz / std::max(1, s.autoCap ? s.frames : 1);
    return st.refreshHz / std::max(1, CapPeriod(s.gameCap, s.frames, s.capDivisor));
}
static Head Headline(const Status &st, const Settings &s)
{
    char b[160];
#ifndef BFI_VK
    if (st.deviceLost) return { 2, "lost", "Stopped: the graphics device was lost" };
#endif
    if (!st.managed) return { 3, "wait", "Not running in this game yet" };
#ifndef BFI_VK
    if (g_deferPresenter.load() && !g_ownPresentQueue) return { 3, "defer", "Waiting for the game to resize" };
#else
    if (st.layerOrder == 2) return { 2, "order", "Wrong order: the layer is above ReShade" };
#endif
    if (!s.enabled) return { 3, "off", "BFI is off" };
    if (st.hitchPaused) return { 1, "hitch", "Paused: loading, or missed refreshes" };
#ifndef BFI_VK
    if (st.vrrSuspect) return { 2, "vrr", "Flicker: the display runs slower than it can" };
#endif
    if (st.limitSuspect) return { 2, "limit", "Flicker: something limits the presenter" };
#ifndef BFI_VK
    if (st.glPresentBlocked) return { 2, "gl", "Flicker: the presenter's frames are blocked" };
    if (st.vsyncOverridden) return { 2, "vsync", "Tearing: the driver ignores VSync" };
#endif
#ifndef BFI_VK
    if (lpause::hold.load() && lpause::noRoom.load()) return { 1, "noroom", "Frame warp is off: no room in the video memory" };
#endif
    if (st.vramOver) return { 2, "vram", "Uneven: the video memory is full" };
    if (st.driftOn) return { 1, "drift", "Uneven: the game's clock drifts" };
#ifndef BFI_VK
    if (evp::state.load() == 2 && s.warpEven && !s.warpHalf && !s.fillAuto) return { 1, "evenpause", "Even pacing is paused: the graphics card is full" };
#endif
    if (st.flashHint) return { 1, "flash", "Flicker: refreshes keep being missed" };
    const double cap = CapRate(st, s);
    // Automatic goes down by itself until its lowest rate: short of the rate only counts there
    const double lowest = std::max(20.0, 0.5 * StrobeHz(st, s)) + 0.5;
    const bool stepsDown = (s.gameCap == 6 && s.capFpsAuto && st.autoFps > lowest) || (s.gameCap == 1 && s.autoCap && !st.autoCapDown);
    if (cap > 0.0 && !stepsDown && st.gameFps > 1.0 && st.gameFps < 0.95 * cap)
    {
        snprintf(b, sizeof(b), "Uneven: the game makes %.0f of %.0f fps", st.gameFps, cap);
        return { 1, "short", b };
    }
    if (s.gameCap == 6 && !st.fgActive && !(s.frameWarp && s.fillAuto) && (!s.frameWarp || !(s.warpInterp ? s.warpInterp != 1 : s.warpHalf || s.warpEven)) && cap > 0.0 && cap < 0.97 * StrobeHz(st, s))
        return { 1, "fill", "Uneven: some flashes repeat the last frame" };
    if (s.gameCap != 6 && st.unevenRep + st.unevenSkip >= 3)
    {
        snprintf(b, sizeof(b), "Uneven: %d flashes a second repeat or skip a frame", st.unevenRep + st.unevenSkip);
        if (st.warpOn == 2 || st.ipNow > 0) return { 0, "filled", "Smooth: the flashes without a frame are filled" };
        return { 1, "uneven", b };
    }
    return { 0, "ok", "Smooth: every flash is on time" };
}
static std::string Limits(const Status &st, const Settings &s, const Head &h)
{
    char b[400];
    if (h.level == 3 || !st.running || st.gameFps < 1.0) return "";
    if (!strcmp(h.key, "vram")) return "the video memory.";
    if (!strcmp(h.key, "limit")) return "a frame limiter outside the presenter.";
    if (!strcmp(h.key, "vrr") || !strcmp(h.key, "gl") || !strcmp(h.key, "vsync")) return "";
    const double cap = CapRate(st, s);
    if (st.gpuLoad >= 97.0)
    {
        snprintf(b, sizeof(b), "the graphics card is full%s.", s.frameWarp && !s.fillAuto && !s.warpInterp && !s.warpHalf && s.warpEven && !EvenPaused() && st.warpOn == 2
                 ? ". Even pacing takes part of it (5-10 % at 4K in God of War, 2-3 % with only the missing flashes)" : "");
        return b;
    }
    if (st.fgActive) return "not measured while frame generation is on.";
    if (cap > 0.0 && st.gameFps >= 0.95 * cap)
    {
        snprintf(b, sizeof(b), "nothing. The game holds %.0f fps%s.", cap, st.gpuLoad >= 0.0 && st.gpuLoad < 88.0 ? " with some room" : "");
        return b;
    }
    if (cap <= 0.0 && s.gameCap == 0) return "the game runs free (no frame cap).";
    if (st.gpuLoad < 0.0) return "unknown (the graphics card's load can't be read here).";
    if (st.gpuLoad < 90.0)
    {
#ifndef BFI_VK
        const bool tried = s.rfxOwnPace == 2 && autop::state.load() == 3;
#else
        const bool tried = false;
#endif
        snprintf(b, sizeof(b), "probably the game itself: its processor side or its own frame limit. The graphics card has room, so lower graphics "
                 "settings may not help.%s", tried ? " Reflex pacing was tried and made no difference." : "");
        return b;
    }
    return "the graphics card is nearly full.";
}
static void Pick(const char *label, Settings &s, int buffers) { if (ImGui::SmallButton(label)) { s.presBuffers = buffers; IniWriteInt("PresenterBuffers", buffers); } }
static void Listen(int i);
static void Open(int t)                                      // a tab
{
    if (tab == t) return;
    tab = t; ui::g.at.clear(); ui::g.helpHead.clear(); ui::g.helpText.clear(); Listen(-1); keys::UserWriteInt("Window", "Page", t);
}
// A line of the status box that opens the tab it is about (1.0.80 t52: in place of the Play tab, whose settings were copies of theirs)
static void Link(const char *text, int t, const char *id)
{
    const std::string l = std::string(text) + "  >###" + id;
    if (ui::TextW((std::string(text) + "  >").c_str()) > ui::Avail().x) { ui::Wrapped(ui::Soft(), text); return; }   // (a narrow window: it wraps, and opens nothing)
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImGui::GetStyle().Colors[ImGuiCol_FrameBgHovered]);
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImGui::GetStyle().Colors[ImGuiCol_FrameBgActive]);
    ImGui::PushStyleColor(ImGuiCol_Text, ui::Soft());
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(0.0f, 0.0f));
    if (ImGui::SmallButton(l.c_str())) Open(t);
    ImGui::PopStyleVar();
    ImGui::PopStyleColor(4);
}
// How flashes without a new frame are filled now
static std::string FillLine(const Status &st, const Settings &s)
{
    if (s.frameWarp && s.fillAuto)
    {
        Settings e = s; e.fillAuto = 0; e.warpInterp = 0; e.warpEven = 0; e.warpHalf = afill::state.load() == 2;
        if (s.enabled && afill::state.load() == 0 && afill::none.load()) return st.fgActive && !s.warpGameFg ? "Missing flashes, Automatic: the last frame again (frame generation)" : "Missing flashes, Automatic: the last frame again (no motion vectors)";
        if (afill::state.load() == 0 || !s.enabled) return "Missing flashes, Automatic: none to fill";
        return "Automatic: " + FillLine(st, e);
    }
    if (!s.frameWarp) return "Missing flashes: the last frame again";
    std::string n = s.warpInterp ? "Interpolation" : s.warpHalf ? "Halfway" : s.warpEven && s.warpGame ? "Frame warp, Even pacing" : "Frame warp";
    char b[80] = ": ready";
    if (st.warpOn < 0) snprintf(b, sizeof(b), ": not available here");
#ifndef BFI_VK
    else if (lpause::hold.load()) snprintf(b, sizeof(b), lpause::noRoom.load() ? ": off, no room in the video memory" : ": waiting for the level to load");
#endif
    else if (st.warpCycles + (s.warpInterp ? st.ipBetween : 0) > 0 && (st.warpOn == 2 || st.ipNow > 0)) snprintf(b, sizeof(b), ": %d flashes a second", s.warpInterp && st.ipNow > 0 ? st.ipBetween : st.warpCycles);
    else if (st.warpOn == 1 && st.warpRate > 0.0 && st.warpRate < 0.9 && !st.ipCan) snprintf(b, sizeof(b), ": waiting, the frame rate is too low for it");
    return n + b;
}
static void StatusBox(const Status &st, Settings &s)
{
    using ui::Wrapped;
    // The headline stays until another has held for 1.5 s, so it doesn't flicker with every second's numbers
    static Head cur{ 3, "", "" };
    static std::string nextKey;
    static double since = 0.0;
    static std::map<std::string, bool> dismissed;
    const Head h = Headline(st, s);
    const double t = Now();
    if (nextKey != h.key) { nextKey = h.key; since = t; }
    if (!cur.key[0] || !strcmp(cur.key, h.key) || t - since >= 1.5 || h.level == 3 || cur.level == 3) cur = h;

    const ImVec4 kGrey = ui::Soft();
    const ImVec4 col = cur.level == 0 ? ui::kGreen : cur.level == 1 ? ui::kAmber : cur.level == 2 ? ui::kRed : kGrey;
    {
        const float d = ImGui::GetFontSize() * 0.7f;
        const ImVec2 p = ui::ScreenPos();
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, cur.level == 0 ? d : 0.0f);
        ImGui::SetCursorPosY(ImGui::GetCursorPosY() + ImGui::GetFontSize() * 0.15f);
        ImGui::PushStyleColor(ImGuiCol_Button, col); ImGui::PushStyleColor(ImGuiCol_ButtonHovered, col); ImGui::PushStyleColor(ImGuiCol_ButtonActive, col);
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(0, 0));
        ImGui::Button("##light", ImVec2(d, d));
        ImGui::PopStyleVar(2);
        ImGui::PopStyleColor(3);
        ImGui::SetCursorScreenPos(ImVec2(p.x + d * 1.7f, p.y));
        Wrapped(col, cur.text.c_str());
    }
    {
        std::string n;
        char b[96];
        const double cap = CapRate(st, s);
        auto add = [&](const char *x) { if (!n.empty()) n += "    "; n += x; };
        if (st.managed && st.gameFps >= 1.0)
        {
            if (cap > 0.0 && st.gameFps < 0.95 * cap) snprintf(b, sizeof(b), "Game %.0f of %.0f fps", st.gameFps, cap);
            else snprintf(b, sizeof(b), "Game %.0f fps", st.gameFps);
            add(b);
        }
        if (st.managed && st.gpuLoad >= 0.0) { snprintf(b, sizeof(b), "Graphics card %.0f %%", st.gpuLoad); add(b); }
        if (st.managed && st.relFlashMs >= 0.0) { snprintf(b, sizeof(b), "Delay %.0f ms", st.relFlashMs); add(b); }
        if (!n.empty()) Link(n.c_str(), Pacing, "topacing");
        if (st.managed && s.enabled) Link(FillLine(st, s).c_str(), Warp, "towarp");
    }
    if (cur.level == 3 && strcmp(cur.key, "off") && st.reason[0]) Wrapped(ImGui::GetStyle().Colors[ImGuiCol_Text], st.reason);
    const std::string lim = Limits(st, s, cur);
    if (!lim.empty()) Wrapped(ImGui::GetStyle().Colors[ImGuiCol_Text], ("What limits it: " + lim).c_str());

    // ---- one suggestion for the headline, unless put off for this session
    const double strobe = StrobeHz(st, s);
    if (!dismissed[cur.key])
    {
        bool offered = true;
        if (!strcmp(cur.key, "fill"))
        {
            Wrapped(ImGui::GetStyle().Colors[ImGuiCol_Text], "At this frame rate, frame warp with Even pacing makes the steps even. No added delay.");
            if (ImGui::SmallButton("Use Even pacing")) { s.frameWarp = 1; s.fillAuto = 0; s.warpInterp = 0; s.warpHalf = 0; s.warpEven = 1; }
        }
#ifndef BFI_VK
        else if (!strcmp(cur.key, "noroom"))
        {
            char nb[240];
            snprintf(nb, sizeof(nb), "It needs %.0f MB and %.0f MB are free. With less than that the game slows down badly. Lower the game's textures one step and frame warp returns by itself.",
                     lpause::missing.load(), lpause::spare.load());
            Wrapped(ImGui::GetStyle().Colors[ImGuiCol_Text], nb);
            if (ImGui::SmallButton("Use it anyway")) lpause::force = true;
            ImGui::SameLine();
            if (ImGui::SmallButton("Turn frame warp off")) s.frameWarp = 0;
        }
        else if (!strcmp(cur.key, "evenpause"))
        {
            Wrapped(ImGui::GetStyle().Colors[ImGuiCol_Text], "Only the missing flashes are filled now, so the game gets its frames back. Lower the game's settings a little and Even pacing returns.");
            if (ImGui::SmallButton("Keep it on anyway")) s.warpEvenPause = 0;
            ImGui::SameLine();
            if (ImGui::SmallButton("Turn it off")) s.warpEven = 0;
        }
#endif
        else if (!strcmp(cur.key, "short") && s.gameCap == 6 && !s.capFpsAuto)
        {
            if (ImGui::SmallButton("Let it choose: Automatic")) s.capFpsAuto = 1;
        }
        else if (!strcmp(cur.key, "short") && s.gameCap >= 1 && s.gameCap != 6 && s.warpGame && strobe > 1.0)
        {
            Wrapped(ImGui::GetStyle().Colors[ImGuiCol_Text], "The Automatic cap with frame warp holds a steady rate it can keep.");
            if (ImGui::SmallButton("Use Automatic")) { s.gameCap = 6; s.capFpsAuto = 1; s.capFps = (float)strobe; s.frameWarp = 1; if (!s.fillAuto) { s.warpInterp = 0; s.warpHalf = 0; s.warpEven = 1; } }
        }
        else if (!strcmp(cur.key, "short") && st.gpuLoad >= 97.0 && s.frameWarp && !s.fillAuto && !s.warpInterp && !s.warpHalf && s.warpEven)
        {
            if (ImGui::SmallButton("Fill only the missing flashes")) s.warpEven = 0;
        }
        else if (!strcmp(cur.key, "uneven") && st.fgActive && s.pacingMode == 1)
        {
            Wrapped(ImGui::GetStyle().Colors[ImGuiCol_Text], "Frame generation hands its frames over in bunches, and Lowest latency shows only the newest of each.");
            if (ImGui::SmallButton("Use Smooth pacing")) s.pacingMode = 0;
        }
        else if (!strcmp(cur.key, "uneven"))
        {
            Wrapped(ImGui::GetStyle().Colors[ImGuiCol_Text], st.gpuLoad >= 0.0 && st.gpuLoad < 90.0
                ? "The graphics card has room, so the game finishes frames right at the refresh on its own clock. Frame warp fills the gaps; Smooth pacing or a lower cap also help."
                : "The graphics card is probably finishing frames right at the refresh. Frame warp fills the gaps; lower settings or a lower cap also help.");
            if (!s.frameWarp) { if (ImGui::SmallButton("Use frame warp")) { s.frameWarp = 1; s.fillAuto = 0; } } else offered = false;
        }
        else offered = false;
        if (offered) { ImGui::SameLine(); if (ImGui::SmallButton("Not now")) dismissed[cur.key] = true; }
    }

    // ---- what to do about it, and the warnings
#ifndef BFI_VK
    if (st.deviceLost) Wrapped(ui::kRed, "Report written to BFIPresenter_dred.txt.");
    for (DefaultFix &f : g_fixes)                            // a fix that switched a value in an existing ini (MigrateDefaults)
    {
        if (!f.note) continue;
        char b[240];
        snprintf(b, sizeof(b), "%s was set to %d by this update (it was %d): %s.", f.key, f.now, f.was, f.why);
        Wrapped(ui::kAmber, b);
        ImGui::PushID(f.key);
        if (ImGui::SmallButton("Put back"))
        {
            if (f.version == 39) s.reflexAlign = f.was; else s.virtualStats = f.was;
            IniWriteInt(f.key, f.was);
            f.note = false;
        }
        ImGui::SameLine();
        if (ImGui::SmallButton("OK")) f.note = false;
        ImGui::PopID();
    }
#else
    if (st.layerOrder == 2)
    {
        char b[240];
        snprintf(b, sizeof(b), "Its frames come from %s. Run install_vulkan_layer.bat again, so the layer is registered after ReShade.", st.caller);
        Wrapped(ui::kRed, b);
    }
#endif
    if (st.managed && st.gpuStalls > 0)
    {
        char b[200];
        snprintf(b, sizeof(b), "The game's work on the graphics card held up %d refreshes in the last 10 s (up to %.0f ms).", st.gpuStalls, st.gpuWaitMax);
        Wrapped(ui::kAmber, b);
    }
    if (RelimiterLoaded())
        Wrapped(ui::kRed, "ReLimiter is loaded. Its frame limit stacks with the presenter's cap, its G-SYNC handling can switch frame generation's mode back "
                          "and forth (a ~30 fps lock), and its smoothness reading looks worse than the screen. Remove relimiter.addon64 from the game's "
                          "folder, or turn its limiter off, and use the presenter's frame cap.");
#ifndef BFI_VK
    if (strstr(g_hooksSeen, "RTSS")) Wrapped(ui::kAmber, "RTSS is hooked: keep its frame limiter off and don't toggle its OSD while playing.");
#endif
    if (!st.managed) return;
#ifndef BFI_VK
    if (g_deferPresenter.load() && !g_ownPresentQueue)
        Wrapped(ui::kAmber, "BFI starts when the game resizes its swap chain. If it doesn't, change the resolution or display mode once (and back), or turn on "
                            "Frame pacing > Presenter > Resize the game to start BFI.");
    if (st.vrrSuspect)
        Wrapped(ui::kRed, "VRR (G-SYNC) or Windows' dynamic refresh rate is active. Turn G-SYNC off for this game in the NVIDIA profile, and Dynamic refresh rate "
                          "off in Windows' display settings (Advanced display), or turn on Queue one refresh ahead.");
#endif
    if (st.limitSuspect)
        Wrapped(ui::kRed, "A frame limiter holds the presenter below the display's refresh rate. Set the RTSS frame limit to 0 for this game, and NVIDIA's Max "
                          "Frame Rate off (global and for this exe).");
    if (st.vramOver)
    {
        char b[320];
        snprintf(b, sizeof(b), "The game uses more video memory than Windows gives it (%.0f of %.0f MB): the graphics card stalls, refreshes are missed, frame "
                               "generation drops frames. Lower its texture or memory settings, and close other programs that use it (e.g. a browser).", st.vramUse, st.vramBudget);
        Wrapped(ui::kRed, b);
#ifndef BFI_VK
        if (st.crtMB >= 64.0) { snprintf(b, sizeof(b), "Of that, %.0f MB are the CRT hand-off's: turning it off for this game frees them.", st.crtMB); Wrapped(ui::kRed, b); }
#endif
        // 1.0.60: 4 presenter buffers while over the budget (Returnal): offer 3 back, one full-size image less.
        if (s.presBuffers == 4 && st.presBufs >= 4)
        {
            Wrapped(ui::kRed, "The presenter runs 4 buffers: 3 free one full-size image (about 33 MB at 4K, 66 MB in HDR). " kNextBuf);
            Pick("Use 3 presenter buffers", s, 3);
        }
        else if (s.presBuffers == 3 && st.presBufs >= 4)
            Wrapped(ui::kRed, ui::Expand("3 presenter buffers apply " kNextHow).c_str());
    }
    {
        // System check: power plan, GPUs, displays (the displays note only while refreshes are missed).
        std::string always, withFlashes;
        SysCheck::Lines(g_sysCheck.Get(), always, withFlashes);
        if (!always.empty()) Wrapped(ui::kAmber, always.c_str());
        if (!withFlashes.empty() && st.flashHint && s.enabled) Wrapped(ui::kAmber, withFlashes.c_str());
    }
#ifndef BFI_VK
    if (st.glPresentBlocked)
        Wrapped(ui::kRed, "The presenter's presents are blocked (OpenGL). In this game's NVIDIA profile set Vulkan/OpenGL present method = Prefer layered on DXGI "
                          "swapchain (BFI Presenter Manager does it).");
    if (st.vsyncOverridden)
        Wrapped(ui::kRed, "The driver is ignoring VSync (NVIDIA profile: Force off / Fast Sync?). Pacing to vblank instead; tearing is likely. Set Vertical Sync to Force on.");
#endif
    if (st.driftOn)
    {
        char b[320];
        snprintf(b, sizeof(b), "The game runs at %.2f fps on a clock of its own, the display at %.2f Hz: its frames drift against the strobe cycle (a slip about every "
                               "%.0f s, with stutter and flashes). Set the display to %.2f Hz for this game.", st.driftFps, st.driftHz, st.driftSlip, st.driftSuggest);
        Wrapped(ui::kAmber, b);
    }
    // Flash hint: when missed refreshes keep coming back, the first step that isn't done yet (the red warnings above come first:
    // nothing below helps while one of them applies).
#ifndef BFI_VK
    const bool redWarn = st.vrrSuspect || st.limitSuspect || st.glPresentBlocked || st.vsyncOverridden;
#else
    const bool redWarn = st.limitSuspect || st.layerOrder == 2;
#endif
    // Not 4 presenter buffers when video memory is tight: each is a full-size image (about 33 MB at 4K).
    const bool vramTight = st.vramOver || (st.vramBudget > 0.0 && st.vramUse > st.vramBudget - 256.0);
    if (st.flashHint && s.flashHints && s.enabled && !redWarn && !st.driftOn)
    {
        const bool gpuBound = st.gpuStalls > 0 || st.gpuLoad >= 97.0;
        const bool qaNow = s.queueAhead == 1 || (s.queueAhead == 2 && st.qaAuto);
#ifndef BFI_VK
        const bool reuse = s.reuseBuffers != 0;
#else
        const bool reuse = true;
#endif
        const bool fewer = reuse && (s.frames == 2 || s.frames == 4) && st.presBufs > 0 && st.presBufs < 4;
        char b[420];
        auto queue = [&]
        {
            if (s.queueAhead != 2) { if (ImGui::SmallButton("Queue ahead: Automatic")) { s.queueAhead = 2; IniWriteInt("QueueAhead", 2); } ImGui::SameLine(); }
            if (ImGui::SmallButton("Queue ahead: On")) { s.queueAhead = 1; IniWriteInt("QueueAhead", 1); }
            ImGui::SameLine();
        };
#ifndef BFI_VK
        const bool lowPrio = s.queuePriority >= 2 && g_queuePriority == D3D12_COMMAND_QUEUE_PRIORITY_HIGH;
#else
        const bool lowPrio = s.queuePriority >= 2 && strstr(st.queueInfo, "high") != nullptr;
#endif
        if (lowPrio)
            Wrapped(ui::kAmber, "Give the presenter's GPU queue realtime priority, so the game's work can't hold up the flashes: BFI Presenter Manager > GPU priority > "
                                "Allow for my account (then sign out of Windows and back in), or start Steam (or the game's launcher) as administrator.");
        else if (fewer && s.presBuffers == 4)
            Wrapped(ui::kAmber, ui::Expand("4 presenter buffers apply " kNextHow).c_str());
        else if (fewer && !vramTight)
        {
            Wrapped(ui::kAmber, "Try 4 presenter buffers: more slack for the strobe, and refreshes that show the same picture again need no drawing. No extra delay.");
            Pick("Use 4 presenter buffers", s, 4);
            ImGui::SameLine();
        }
        else if (!qaNow && s.pacing)
        {
            snprintf(b, sizeof(b), "%sQueue one refresh ahead keeps a finished refresh ready, so a late one doesn't flash (about %.0f ms more delay; Automatic adds it only "
                                   "while this keeps happening).", gpuBound ? "Lower the game's settings until the graphics card stays below about 95 %, or: " : "",
                     st.refreshHz > 1.0 ? 1000.0 / st.refreshHz : 8.0);
            Wrapped(ui::kAmber, b);
            queue();
        }
        else if (gpuBound)
            Wrapped(ui::kAmber, "The graphics card is at its limit. Lower the game's settings or resolution until it stays below about 95 %, or use the Half cap.");
        else
            Wrapped(ui::kAmber, "The presenter isn't waiting on the graphics card: something else holds it up, e.g. background programs, overlays, or the processor at its "
                                "limit. Close what isn't needed, or use the Half cap.");
        if (ImGui::SmallButton("Hide flash hints")) { s.flashHints = 0; IniWriteInt("FlashHints", 0); }
    }
    if (st.fgActive)
    {
        const int f = FgFactor();
        char b[64];
        if (f >= 2) snprintf(b, sizeof(b), "Frame generation is on (%dx).", f); else snprintf(b, sizeof(b), "Frame generation is on.");
        Wrapped(kGrey, b);
    }
}

// ================================================================ the frame cap, the fill and the pacing
static void CapRows(const Status &st, Settings &s)
{
    // Automatic and Fixed are both the frame rate cap (6)
    static const int kToCap[8] = { 6, 6, 1, 0, 4, 2, 3, 5 };
    int v = s.gameCap == 6 ? (s.capFpsAuto ? 0 : 1) : s.gameCap == 1 ? 2 : s.gameCap == 0 ? 3 : s.gameCap == 4 ? 4 : s.gameCap == 2 ? 5 : s.gameCap == 3 ? 6 : 7;
    const int was = v;
    static const char *const kNames[] = { "Automatic", "Fixed", "Refresh rate", "Off", "One per cycle", "Half", "Quarter", "Custom" };
    static const char *const kHelp[] = {
        "The highest rate the game holds right now. Goes down when frames fall short, up again when there is room.",
        "Always this rate. Best when you know what the game holds everywhere. Use it with frame warp's Even pacing.",
        "A new frame for every flash. For games that hold it, or nearly. With frame generation, use this one.",
        "The game runs free. More delay, and uneven motion.",
        "One game frame per strobe cycle (the refresh rate divided by Frames per cycle).",
        "Half the refresh rate: 60 fps at 120 Hz. Every frame is lit once, the smoothest motion for a game that holds it.",
        "A quarter of the refresh rate: a steady 30 fps at 120 Hz.",
        "The refresh rate divided by a number." };
    if (ui::RowBegin("Game frame cap", kMain, v != 2))
    {
        ui::Segments("cap", v, kNames, ui::g.full || v > 3 ? 8 : 4);
        if (ui::RowEnd("Game frame cap", kHelp[v], v != 2)) v = 2;
    }
    if (v != was)
    {
        // from another cap to Automatic: up to the strobe rate, not the 45 the setting starts with
        if (v == 0 && s.gameCap != 6 && std::fabs(s.capFps - kDef.capFps) < 0.01f && StrobeHz(st, s) > 20.0) s.capFps = (float)std::round(StrobeHz(st, s));
        s.gameCap = kToCap[v];
        s.capFpsAuto = v == 0 ? 1 : 0;
    }
    const double strobe = StrobeHz(st, s);
    if (s.gameCap == 6)
    {
        char h[200];
        if (s.capFpsAuto && st.autoFps > 0.0f) snprintf(h, sizeof(h), "Now %.0f fps. %.0f is a new frame on every flash of your display.", (double)st.autoFps, strobe);
        else if (s.capFpsAuto) snprintf(h, sizeof(h), "Automatic never goes higher than this.");
        else snprintf(h, sizeof(h), "Simple fractions of the strobe rate look best: %.0f, %.0f or %.0f here.", strobe * 2 / 3, strobe * 3 / 4, strobe * 4 / 5);
        ui::Slider(s.capFpsAuto ? "At most" : "Frame rate", s.capFps, 20.0f, 240.0f, s.capFpsAuto && strobe > 20.0 ? (float)std::round(strobe) : kDef.capFps, "%.0f fps", kMain, h, 1.0f);
        if (strobe > 1.0 && s.capFps > strobe + 0.5 && !s.capFpsAuto)
            ui::Warn("Above the strobe rate (%.0f Hz): frames beyond %.0f a second are never shown.", strobe, strobe);
        if (st.fgActive) ui::Note("Stands aside while frame generation is on: capped as at Refresh rate.");
    }
    else
    {
        ui::Only o(false, "only with the cap on Automatic or Fixed");
        ui::Slider("Frame rate", s.capFps, 20.0f, 240.0f, kDef.capFps, "%.0f fps", kMain, "Fixed: the frame rate the game is held to. Automatic: the highest it goes (At most).", 1.0f);
    }
    { ui::Only o(s.gameCap == 5, "only with the cap on Custom");
      ui::SliderI("Refreshes per game frame", s.capDivisor, 1, 8, kDef.capDivisor, "%d", kMain, "A new game frame every this many refreshes. 3 at 120 Hz: 40 fps."); }
    const int per = CapPeriod(s.gameCap, s.frames, s.capDivisor);
    if (per >= 2 && st.fgActive && st.rfxLimitUs <= 0)
        ui::Warn("Frame generation with a cap below the refresh rate: half its frames never reach the screen and the delay doubles. Use Refresh rate.");
    if (per >= 2 && per % s.frames != 0)
        ui::Warn("%d refreshes per game frame doesn't fit %d frames per cycle: some frames start on a dark refresh and motion judders. Use a multiple of %d.", per, s.frames, s.frames);
}
#ifndef BFI_VK
static void MemoryRow(Settings &s);
#endif
static void FillRows(const Status &st, Settings &s)
{
    int v = !s.frameWarp ? 0 : s.fillAuto ? 4 : s.warpInterp ? 3 : s.warpHalf ? 2 : 1;
    const int was = v;
    static const char *const kHelp[] = {
        "The last frame once more. Costs nothing, but motion stutters when frames are missing. ({warp})",
        "The last frame, moved to where the motion is now. No added delay. ({warp})",
        "Between the two: half a game frame later than Frame warp, so it guesses half as far. Steadier in quick turns.",
        "A picture drawn between two real frames. Cleanest edges, but one game frame later. ({warp})",
        "Chosen while you play: Repeat while the game has a frame for every flash, Frame warp when a few are missing, Halfway when many are. Only where the game gives its motion vectors; without them the last frame is repeated." };
    ui::Choice("Fill them with", v, 4, kMain, { "Repeat", "Frame warp", "Halfway", "Interpolation", "Automatic" }, kHelp[v]);
    if (v != was) { s.frameWarp = v ? 1 : 0; s.fillAuto = v == 4; if (v && v < 4) { s.warpInterp = v == 3 ? 3 : 0; s.warpHalf = v == 2; } }
    if (s.frameWarp && s.fillAuto)
    {
        const int now = afill::state.load();
        if (!s.enabled) ui::Note("Only with BFI on: the last frame is repeated now.");
        else if (now == 0 && afill::none.load()) ui::Note(!s.warpGame ? "Now: Repeat. Game's motion vectors is off." : st.fgActive && !s.warpGameFg ? "Now: Repeat. Frame generation is on." : "Now: Repeat. The game gives no motion vectors. Frame warp can still be chosen: it then measures the motion from the picture.");
        else ui::Note("Now: %s", now == 2 ? "Halfway. The game misses many flashes." : now == 1 ? "Frame warp, only the missing flashes." : "Repeat. The game has a frame for every flash, so nothing extra runs.");
        ui::Toggle("Draw from both frames", s.warpInterpBoth, kDef.warpInterpBoth, kFull, "For Halfway. Checks every place in both frames: cleaner gaps between arms and body. A little more graphics card time.");
    }
    else if (s.frameWarp && s.warpInterp)
    {
        static const int toIni[3] = { 3, 1, 2 }, toUi[4] = { 0, 1, 2, 0 };
        int w = toUi[std::max(0, std::min(3, s.warpInterp))];
        const int w0 = w;
        static const char *const kW[] = {
            "Only the missing ones near the strobe rate, Even pacing clearly below it. Remembered for the game.",
            "Only flashes without a new frame. Best close to the strobe rate.",
            "Every flash at its point in time, so all steps are the same size. Smoothest well below the strobe rate, a little softer." };
        ui::Choice("Which flashes##ip", w, 0, kMain, { "Automatic", "Only missing", "Even pacing" }, kW[w]);
        if (w != w0) s.warpInterp = toIni[w];
        ui::Toggle("Draw from both frames", s.warpInterpBoth, kDef.warpInterpBoth, kFull, "Checks every place in both frames: cleaner gaps between arms and body, and shadows that stay put. A little more graphics card time.");
#ifndef BFI_VK
        if (ipbrake::on.load()) ui::Warn("Drawing from both frames cost too much graphics card time, so the simple way is used for a while. It is tried again by itself.");
#endif
        const int ip = st.ipNow;
        ui::Note("%s", ip == -1 ? "Not with frame generation: the last frame is moved instead." :
                       ip == -2 ? "Needs the game's motion vectors: the last frame is moved instead." :
                       ip == 1 ? "In use: only the missing frames are drawn between two." :
                       ip == 2 ? "In use: even pacing." : "Ready: frames as rendered until one is missing.");
    }
    else if (s.frameWarp && s.warpHalf)
    {
        ui::Toggle("Draw from both frames", s.warpInterpBoth, kDef.warpInterpBoth, kFull, "Checks every place in both frames: cleaner gaps between arms and body, and shadows that stay put. A little more graphics card time.");
        if (st.fgActive) ui::Note("Not with frame generation: works as Frame warp.");
        else if (!s.warpGame || st.warpGameState <= 0) ui::Note("Needs the game's motion vectors: works as Frame warp until then.");
        else if (st.ipBetween > 0) ui::Note("In use: %d flashes a second drawn between two frames, the others moved half a frame at most.", st.ipBetween);
        else ui::Note("Ready: frames as rendered while the game holds the strobe rate.");
    }
    else if (s.frameWarp && s.warpGame)
    {
        static const char *const kW[] = {
            "Only flashes without a new frame. Lowest cost. Best close to the strobe rate.",
            "Every flash, so all steps are the same size. Best at 40-48 fps on a 60 Hz strobe. More graphics card time." };
        ui::Choice("Which flashes", s.warpEven, kDef.warpEven, kMain, { "Only missing", "Even pacing" }, kW[s.warpEven ? 1 : 0]);
#ifndef BFI_VK
        if (s.warpEven && s.gameCap != 6)
            ui::Toggle("Pause it when the card is full", s.warpEvenPause, kDef.warpEvenPause, kFull, "While the graphics card is full and the game falls short, only the missing flashes are filled, "
                       "if that brings frames back. Not with the frame rate cap.");
        if (s.warpEven && evp::state.load() == 2) ui::Warn("Paused now: the graphics card is full. Lower the game's settings to get it back.");
        else if (s.warpEven && evp::state.load() == 3) ui::Warn("The graphics card is full, and pausing Even pacing didn't help. Lower the game's settings.");
#endif
        if (s.warpEven && st.fgActive && !s.warpGameFg)
            ui::Note("With frame generation only the missing flashes are moved now: Even pacing needs Game's motion vectors on Always.");
        else if (st.fgActive && s.warpGameFg && s.warpMaxGameFg < 0.5f)
            ui::Note("Moved by %.2f of a frame at most, so gaps are hardly filled: Furthest ahead with FG sets it.", s.warpMaxGameFg);
    }
    // What the choice above leaves out
    if (!s.frameWarp || s.fillAuto || (!s.warpInterp && (s.warpHalf || !s.warpGame)))
    {
        ui::Only o(false, !s.frameWarp ? "not with Repeat" : s.fillAuto ? "chosen by Automatic" : s.warpHalf ? "not with Halfway" : "needs the game's motion vectors");
        int none = 0;
        ui::Choice("Which flashes", none, 0, kMain, { "Only missing", "Even pacing" }, "Only the flashes without a new frame, or every flash at its point in time (Even pacing). For Frame warp and Interpolation.");
    }
    if (!s.frameWarp || (!s.fillAuto && !s.warpInterp && !s.warpHalf))
    {
        ui::Only o(false, "only with Halfway, Interpolation or Automatic");
        ui::Toggle("Draw from both frames", s.warpInterpBoth, kDef.warpInterpBoth, kFull, "Checks every place in both frames: cleaner gaps between arms and body, and shadows that stay put. A little more graphics card time.");
    }
#ifndef BFI_VK
    if (!(s.frameWarp && !s.fillAuto && !s.warpInterp && !s.warpHalf && s.warpGame && s.warpEven && s.gameCap != 6))
    {
        ui::Only o(false, s.gameCap == 6 ? "not with the cap on Automatic or Fixed" : "only with Frame warp and Even pacing");
        ui::Toggle("Pause it when the card is full", s.warpEvenPause, kDef.warpEvenPause, kFull, "While the graphics card is full and the game falls short, only the missing flashes are filled, if that brings frames back.");
    }
    MemoryRow(s);
#endif
}
#ifndef BFI_VK
// 1.0.80 t16: FrameWarpLoadPause the other way round -- the switch says what it lets you do.
static void MemoryRow(Settings &s)
{
    ui::Only o(s.frameWarp && s.warpGame && !g_dx11.load(), !s.frameWarp ? "not with Repeat" : g_dx11.load() ? "not in DirectX 11" : "needs the game's motion vectors");
    if (ui::g.off) {}
    else if (lpause::hold.load() && lpause::noRoom.load())
        ui::Warn("Off for now: it needs %.0f MB of video memory and %.0f MB are free. Lower the game's textures one step.", lpause::missing.load(), lpause::spare.load());
    else if (lpause::hold.load()) ui::Warn("Waiting while a level loads, to leave the game its video memory (%.0f MB free now). Back once the game runs steadily for 4 seconds.", lpause::spare.load());
    int any = s.warpLoadPause ? 0 : 1;
    const bool held = !ui::g.off && lpause::hold.load();
    if (ui::Toggle("Ignore low video memory", any, 0, held ? kMain : kFull, "Frame warp and interpolation then never wait for video memory. For testing, or a game that copes with it. "
                   "The game can drop to a fraction of its frame rate and stay there until its settings are lowered or it is restarted."))
        s.warpLoadPause = any ? 0 : 1;
    if (any) ui::Warn("Not waiting for video memory%s", g_status.vramOver ? ": it is full now. If the game runs far slower than usual, this is why." : ". If the game gets far slower, turn this off.");
}
#endif
static void PacingRow(Settings &s)
{
    static const char *const kHelp[] = {
        "Every frame once, in order. Better with frame generation. About one refresh more delay.",
        "Always the newest frame. Needed by the hold at the frame start." };
    int v = s.pacingMode == 1 ? 0 : 1;
    const int was = v;
    ui::Choice("Frame pacing", v, 0, kMain, { "Lowest latency", "Smooth" }, kHelp[v ? 0 : 1]);
    if (v != was) s.pacingMode = v ? 0 : 1;
}

// ================================================================ the tabs
static void TabPicture(const Status &st, Settings &s)
{
    ui::Section("Strobe");
    {
        int m = s.method ? 0 : 1;
        const int was = m;
        ui::Choice("Method", m, 0, kMain, { "Variable MPRT", "BFI" }, m ? "Plain dark frames. Sharpest, and dimmer. ({method})"
                                                                         : "Spreads highlights over the dark part, so they keep their brightness. ({method})");
        if (m != was) s.method = m ? 0 : 1;
        char h[160];
        if (StrobeHz(st, s) > 1.0) snprintf(h, sizeof(h), "%d at %.0f Hz: %.0f flashes a second.", s.frames, st.refreshHz, StrobeHz(st, s));
        else snprintf(h, sizeof(h), "Refreshes per flash. 2 at 120 Hz: 60 flashes a second.");
        ui::SliderI("Frames per cycle", s.frames, 2, 8, kDef.frames, "%d", kMain, h);
        ui::Slider("Gain vs blur", s.gain, 0.3f, 1.0f, kDef.gain, "%.2f", kMain, "Lower: sharper motion. Higher: a brighter picture. 0.5 leaves the lit frame as it is.");
        ui::Slider("Dark frame floor", s.dfloor, 0.0f, 0.5f, kDef.dfloor, "%.2f", kFull, "Light left in the dark frames. Helps against flicker, costs sharpness.");
        {
            ui::Only a(s.method == 0, "only with the BFI method");
            ui::Toggle("Highlight roll-off", s.rolloff, kDef.rolloff, kFull, "Eases bright areas in instead of clipping them. BFI method only.");
            ui::Only b(s.rolloff != 0, "needs Highlight roll-off");
            ui::Slider("Roll-off knee", s.knee, 0.5f, 0.95f, kDef.knee, "%.2f", kFull,
                                      "Where the easing starts. Lower: earlier and gentler. Lower it a little if bright skies or lamps look flat.");
        }
        ui::Toggle("Sine BFI", s.sine, kDef.sine, kFull, "Brightness rises and falls in a soft wave instead of a hard on and off. Softer flicker, a little more blur. "
                                                         "Mostly for 3 or more frames per cycle.");
        { ui::Only o(s.frames > 2 || s.invert, "needs 3 or more frames per cycle");
          ui::Toggle("Invert cycle", s.invert, kDef.invert, kFull, "Lit, lit, dark instead of lit, dark, dark. Brighter and less flicker, but less sharp.",
                       s.frames > 2 ? nullptr : "(needs 3 frames per cycle or more)"); }
    }
    ui::EndSection();

    ui::Section("Brightness");
    {
        ui::Slider("Display peak", s.peakNits, 50.0f, 4000.0f, kDef.peakNits, "%.0f nits", kMain, "The peak brightness from a review of your display (a 10 % window).");
        if (s.peakNits < 100.0f)
            ui::Warn("Below 100 nits the lit refresh can't reach SDR white: the picture is darker than with BFI off, and highlights are flattened. Only for a dim display.");
        ui::Toggle("ABL guard", s.ablGuard, kDef.ablGuard, kMain, "Keeps bright scenes steady, within what the panel can hold. HDR only.");
        {
            ui::Only a(s.ablGuard != 0, "needs ABL guard");
            ui::SliderI("Panel budget", s.ablBudget, 50, 1500, kDef.ablBudget, "%d nits", kMain, "From the same review: the 100 % window. Lower it if bright scenes still darken.");
            if (s.ablBudget < 100) ui::Warn("Below 100 nits bright scenes are cut hard. Only if your panel really holds this little on a full white screen.");
            ui::Toggle("Count by brightest channel", s.ablColor, kDef.ablColor, kFull,
                       "A large red or blue area costs an OLED more than its brightness suggests. On: the ceiling is lowered sooner in such scenes.");
            #ifndef BFI_VK
            const double after = st.hotArea;
#else
            const double after = st.litAvg;
#endif
            if (s.ablGuard && after >= 0.0) ui::Line(kFull, "The scene asks for %.0f nits on average, %.0f after the ceiling. Ceiling now: %.0f nits.", st.rawAvg, after, st.ceilInUse);
        }
        int out = s.output + 1;
        const int was = out;
        ui::Choice("Output", out, 0, kFull, { "Auto", "SDR", "scRGB", "HDR10" }, "Auto follows the game. The others force a format, for games where Auto picks the wrong one.");
        if (out != was) s.output = out - 1;
    }
    ui::EndSection();

    // SDR to HDR: the presenter's own swap chain (DX11, DX9, OpenGL), or a DX12 game's real buffers.
    ui::Section("SDR games as HDR10");
    if (s.output >= 0) ui::Line(kMain, "Only with Output: Auto.");
    {
        ui::Only a(s.output < 0, "only with Output: Auto");
#ifndef BFI_VK
        const bool dx12Game = st.managed && !g_dx11.load(), up = g_hdrUp.load();
#else
        const bool dx12Game = false, up = st.outType >= 4;
#endif
        ui::Toggle("Present as HDR10", s.sdrToHdr, kDef.sdrToHdr, kMain, dx12Game
                   ? "Gives SDR games the brightness BFI needs. Applies when the game resizes: change its resolution or display mode once, or restart it. 8-bit games only."
                   : "Gives SDR games the brightness BFI needs. Applies when the game next creates its window.", up ? "in use" : nullptr);
        if (ui::g.vis && (GetModuleHandleA("AutoHDR.addon64") || GetModuleHandleA("AutoHDR.addon32") || GetModuleHandleA("AutoHDR.addon")))
            ui::Warn("The AutoHDR add-on is loaded: it turns the game into HDR and its effect converts the picture. This one then stays off. Use one or the other.");
        {
            ui::Only b(s.sdrToHdr != 0, "needs Present as HDR10");
            ui::Slider("SDR white", s.sdrWhite, 80.0f, 600.0f, kDef.sdrWhite, "%.0f nits", kMain, "How bright white is. Raise it if the picture is dim. Windows' own slider: 80 + 4 x its value.");
            ui::Slider("Highlights expand to", s.sdrHiNits, 0.0f, 2000.0f, kDef.sdrHiNits, "%.0f nits", kFull, "How bright the brightest parts of an SDR game become. 0: no stretching.");
            { ui::Only o(s.sdrMethod != 2, "not with RenoFX");
              ui::Slider("Expansion starts at", s.sdrKnee, 0.3f, 0.95f, kDef.sdrKnee, "%.2f", kFull, "Below this level the picture is unchanged. Above it, the brightest parts stretch."); }
            ui::Choice("Highlights stretched by", s.sdrMethod, kDef.sdrMethod, kFull, { "Channel", "Luminance", "RenoFX" },
                       "Channel also brightens strong colours. Luminance stretches mostly near-white highlights. RenoFX is the HDR Boost by ShortFuse (MIT).");
            {
                ui::Only c(s.sdrMethod == 2, "only with Highlights stretched by: RenoFX");
                ui::Slider("Boost start", s.sdrBoostStart, 0.001f, 0.99f, kDef.sdrBoostStart, "%.3f", kFull, "Where the boost begins. Lower affects more of the picture, higher only the brightest parts.");
                ui::Slider("Ramp intensity", s.sdrBoostRamp, 0.25f, 4.0f, kDef.sdrBoostRamp, "%.2f", kFull, "How steeply the boost rises from its start to the peak.");
                ui::Choice("Boost working space", s.sdrBoostSpace, kDef.sdrBoostSpace, kFull, { "LMS", "Brightness" }, "LMS is the RenoFX default. Brightness keeps the colour balance.");
                ui::Slider("Boost colour", s.sdrBoostColor, 0.0f, 100.0f, kDef.sdrBoostColor, "%.0f", kFull, "How much colour the boost adds. 0: the original colours. 100: the full effect.");
                char b[80] = "";
                if (s.sdrBoostApl && st.aplNow >= 0.0) snprintf(b, sizeof(b), "scene %.0f %%, boost %.0f %%", st.aplNow * 100.0, (1.0 - st.aplCut) * 100.0);
                ui::Toggle("APL limiter", s.sdrBoostApl, kDef.sdrBoostApl, kFull, "Lowers the boost in bright scenes. An all-white screen gets none.", b);
            }
            ui::Choice("SDR decoding", s.sdrGamma, kDef.sdrGamma, kFull, { "sRGB", "2.2", "2.4" },
                       "How the SDR picture is turned into light. Most SDR games were made on gamma 2.2 screens; sRGB shows their shadows a little raised.");
            ui::Slider("Gamut expansion", s.sdrGamut, 0.0f, 1.0f, kDef.sdrGamut, "%.2f", kFull, "Moves strong colours past the SDR range, toward the wider colours of HDR games. 0: the exact SDR colours.");
        }
    }
    ui::EndSection();

    ui::Section("Split comparison");
    ui::Toggle("Split screen", s.split, kDef.split, kMain, "One half without BFI, at the same brightness, to see what BFI does. ({split})");
    {
        ui::Only a(s.split != 0, "needs Split screen");
        ui::Choice("Without BFI", s.splitSide, kDef.splitSide, kFull, { "Left", "Right" }, "Which half is shown without BFI.");
        ui::SliderI("Seam position", s.splitPos, 5, 95, kDef.splitPos, "%d %%", kFull, "Where the two halves meet, in % of the screen width.");
        ui::SliderI("Seam softness##split", s.splitSeam, 0, 400, kDef.splitSeam, "%d px", kFull, "Blends the two halves over this many pixels. 0: a hard line.");
    }
    ui::EndSection();

    ui::Section("Rolling scan");
    ui::Toggle("Rolling scan", s.rolling, kDef.rolling, kFull, "Lights the screen in bands from the top down, like a CRT beam. Less flicker, but a step can show in fast pans. ({roll})");
    {
        ui::Only a(s.rolling != 0, "needs Rolling scan");
        ui::Slider("Phosphor decay", s.rollDecay, 0.0f, 1.0f, kDef.rollDecay, "%.2f", kFull, "Each row fades out over this long, like CRT phosphor. Longer: smoother, but more blur. 0.2-0.4 is a good start.");
        { ui::Only o(s.rollDecay <= 0.0f, "only with Phosphor decay at 0");
          ui::Slider("Seam softness##roll", s.rollSeam, 0.0f, 0.3f, kDef.rollSeam, "%.2f", kFull, "Blends the zone where two bands meet. Hides the edge, but blurs it in motion."); }
    }
    ui::EndSection();

    ui::Section("LCD monitors");
    ui::Toggle("Prevent image retention", s.lcdSwap, kDef.lcdSwap, kFull, "For LCD monitors, not needed on OLED. Swaps the lit and dark refresh now and then, so the panel keeps no ghost of the picture.");
    {
        ui::Only a(s.lcdSwap != 0, "needs Prevent image retention");
        if (s.frames % 2) ui::Note("Odd frames per cycle: the lit refresh already alternates, nothing to do.");
        ui::Choice("Mode", s.lcdGradual, kDef.lcdGradual, kFull, { "Immediate", "Gradual" }, "Immediate: a short fade and shift every few seconds. Best at 120 Hz. Gradual: a slow drift, best at 240 Hz and up.");
        if (s.lcdGradual && (s.sine || s.invert || s.rolling)) ui::Note("Sine BFI, Invert cycle or Rolling scan is on: Immediate is used.");
        {
            ui::Only b(!s.lcdGradual, "only with Mode: Immediate");
            ui::SliderI("Between swaps", s.lcdSwapSec, 1, 300, kDef.lcdSwapSec, "%d s", kFull, "How often the lit and dark refreshes swap places.");
        }
        {
            ui::Only b(s.lcdGradual != 0, "only with Mode: Gradual");
            const bool drift = s.frames == 2 && s.lcdHoldSec > 0;
            { ui::Only c(s.frames == 2, "only with 2 frames per cycle"); ui::SliderI("Hold", s.lcdHoldSec, 0, 600, kDef.lcdHoldSec, "%d s", kFull, "How long the picture is held sharp between drifts. 0: it drifts all the time."); }
            { ui::Only c(drift, "only with a Hold, at 2 frames per cycle"); ui::SliderI("Drift", s.lcdDriftSec, 2, 60, kDef.lcdDriftSec, "%d s", kFull, "How long one drift to the other refresh takes."); }
            { ui::Only c(!drift, "not with a Hold"); ui::SliderI("Full drift", s.lcdGradSec, 20, 1200, kDef.lcdGradSec, "%d s", kFull, "How long the lit part takes to drift through the whole cycle."); }
        }
    }
    ui::EndSection();
}

static void TabPacing(const Status &st, Settings &s)
{
    const int per = CapPeriod(s.gameCap, s.frames, s.capDivisor);
    static const char *const kTry[] = { "not needed", "trying", "in use", "made no difference here" };
#ifndef BFI_VK
    static const char *kNoRfx = "not in use: no Reflex reports from the game, its Reflex may be off";
#endif
    ui::Section("Frame rate");
    CapRows(st, s);
#ifndef BFI_VK
    { ui::Only o(s.gameCap == 6, "only with the cap on Automatic or Fixed");
      ui::Toggle("Hold with Reflex's limit", s.capFpsReflex, kDef.capFpsReflex, kFull, "Games with Reflex are held by Reflex's own limit, usually much quicker to respond. Turn it off if motion stutters.",
                   !s.capFpsReflex ? nullptr : st.rfxLimitUs > 0 ? "in use" : st.rfxGameUses ? "not in use" : kNoRfx); }
#endif
    {
        ui::Only a(s.gameCap == 1, "only at the Refresh rate cap");
#ifndef BFI_VK
        const char *ac = !s.autoCap ? nullptr : st.rfxLimitUs > 0 ? "in use: Reflex's limit" : st.fgLimitUs > 0 ? "the limit for frame generation holds the game" :
                         st.feLimitUs > 0 ? "in use: held at the frame start" : st.fgActive && !st.rfxGameUses ? "frame generation without Reflex: at Refresh rate" :
                         st.autoCapProbe ? "trying Refresh rate" : st.autoCapDown ? "in use" : "at Refresh rate";
#else
        const char *ac = !s.autoCap ? nullptr : st.rfxLimitUs > 0 ? "in use: Reflex's limit" : st.fgActive ? "frame generation: at Refresh rate" :
                         st.autoCapProbe ? "trying Refresh rate" : st.autoCapDown ? "in use" : "at Refresh rate";
#endif
        ui::Toggle("Automatic frame cap", s.autoCap, kDef.autoCap, kFull, "When the game can't hold the refresh rate, the cap drops to one game frame per flash, and goes back up when there is room.", ac);
        {
            ui::Only b(s.autoCap != 0, "needs Automatic frame cap");
#ifndef BFI_VK
            const bool rfxPaces = st.rfxGameUses && (!s.autoCapOwn || st.fgActive);
            ui::Toggle("Own cap without FG", s.autoCapOwn, kDef.autoCapOwn, kFull, "Games with Reflex: the presenter's own cap while frame generation is off, and Reflex's limit while it is on.",
                       st.rfxGameUses ? nullptr : "no Reflex here: used anyway", !st.rfxGameUses);
            ui::Toggle("Hold at the frame start", s.autoCapFrameStart, kDef.autoCapFrameStart, kFull,
                       "The game waits before it starts a frame, not after it finished one. It reads your input later, so there is less delay.",
                       rfxPaces ? "not used: Reflex's limit paces this game" : s.autoCapFrameStart && s.pacingMode != 1 ? "needs Lowest latency" : nullptr, rfxPaces);
#else
            char fs[80] = "";
            if (st.fgActive) snprintf(fs, sizeof(fs), "not used with frame generation");
            else if (s.autoCapFrameStart && s.pacingMode != 1) snprintf(fs, sizeof(fs), "needs Lowest latency");
            else if (s.autoCapFrameStart && st.autoCapDown && !st.autoCapProbe)
            {
                if (st.fsState == 3) snprintf(fs, sizeof(fs), "in use: %.1f ms before the flash", st.fsLeadMs);
                else snprintf(fs, sizeof(fs), "%s", st.fsState == 1 ? "checking" : st.fsState == 2 ? "trying start times" : st.fsState == 4 ? "not needed: the log says why" :
                              st.fsState == 5 ? "not used: the game is slower than the strobe" : "");
            }
            ui::Toggle("Hold at the frame start", s.autoCapFrameStart, kDef.autoCapFrameStart, kFull,
                       "Tries start times across the strobe cycle and keeps the one with the least delay, so finished frames don't wait for their flash.", fs, st.fgActive != 0);
#endif
            ui::Toggle("Remember per game", s.learnPerGame, kDef.learnPerGame, kFull, "Starts the next session with the cap and frame start found for this game. Help > Settings file forgets it.");
        }
    }
    {
        ui::Only a(per >= 2, "only with Half, Quarter, One per cycle or Custom");
        static const char *const kLr[] = { "off (needs Wait for vblank)", "measuring", "in use", "at its limit: frames finish too close to the refresh" };
        ui::Toggle("Just-in-time release", s.capJit, kDef.capJit, kFull, "Lets each game frame start just in time for its flash. No repeats at Half, and fresher frames.", s.capJit ? kLr[st.lrState & 3] : nullptr);
        if (s.capJit && st.lrState >= 2)
            ui::Note("Frames take %.1f ms, margin %.1f ms: released %.1f ms before the refresh (misses last second: %d).", st.lrEst, st.lrMargin, st.lrEst + st.lrMargin, st.lrMisses);
#ifndef BFI_VK
        ui::Toggle("Apply with Reflex's limit", s.capReflex, kDef.capReflex, kFull, "Only for games with Reflex whose frames still arrive unevenly at Half or Quarter. Adds delay.",
                   !s.capReflex ? nullptr : st.rfxLimitUs > 0 ? "in use" : st.rfxGameUses ? "not in use" : kNoRfx);
#endif
    }
    ui::EndSection();

    ui::Section("Order and delay");
    PacingRow(s);
    { ui::Only o(s.pacingMode == 0, "only with Smooth");
      ui::Toggle("Catch up after a hitch", s.smoothCatchUp, kDef.smoothCatchUp, kFull, "On: skips one frame to get back to the lowest delay after a hitch, which shows as a second small stutter."); }
    {
        char b[48];
        snprintf(b, sizeof(b), "%d in use", st.aheadInUse);
        ui::Toggle("Automatic frames ahead", s.autoAhead, kDef.autoAhead, kFull, "How many frames the game may prepare in advance: 1, or 2 while it falls short.", s.autoAhead ? b : nullptr);
        { ui::Only o(!s.autoAhead, "set by Automatic frames ahead");
          ui::SliderI("Max frames ahead", s.maxAhead, 0, 3, kDef.maxAhead, "%d", kFull, "More frames ahead: steadier, but more delay. 0: no limit."); }
    }
    {
        ui::Only a(s.gameCap == 1, "only at the Refresh rate cap");
        static const char *const kLr[] = { "off (needs Wait for vblank and Lowest latency)", "measuring", "in use", "at its limit: frames finish too close to the refresh" };
        const bool idle = st.rfxLimitUs > 0;
        ui::Toggle("Later release", s.laterRelease, kDef.laterRelease, kFull, "The game starts each frame later, so input is fresher: up to about 5 ms less delay in light games.",
                   idle ? "not used: Reflex's limit paces this game" : s.laterRelease ? kLr[st.lrState & 3] : nullptr, idle);
    }
    { ui::Only o((s.gameCap == 1 && s.laterRelease) || (per >= 2 && s.capJit), "needs Later release or Just-in-time release");
      ui::Slider("Safety margin", s.laterReleaseMs, 0.5f, 5.0f, kDef.laterReleaseMs, "%.1f ms", kFull, "How long before its flash a frame should be ready. Widened by itself when frames come late."); }
    ui::EndSection();

    ui::Section("Reflex and frame generation");
    {
        char fg[48];
        const int f = FgFactor();
        if (st.fgActive && f >= 2) snprintf(fg, sizeof(fg), "on, %dx", f); else snprintf(fg, sizeof(fg), "%s", st.fgActive ? "on" : "off");
#ifndef BFI_VK
        ui::Line(kMain, "Reflex: %s. Frame generation: %s.", st.rfxGameUses ? "used by the game" : "not used by the game", fg);
        // With every cap: it works at all of them (until 1.0.79 it showed at the frame rate cap only)
        const char *apWhy = g_dx11.load() ? "not in DirectX 11" : autop::why.load();
        char b[120] = "";
        if (s.rfxOwnPace == 2 && apWhy) snprintf(b, sizeof(b), "Not used: %s.", apWhy);
        else if (s.rfxOwnPace == 2) snprintf(b, sizeof(b), "Now: %s.", kTry[std::max(0, std::min(3, autop::state.load()))]);
        else if (s.rfxOwnPace == 1 && pace::on.load()) snprintf(b, sizeof(b), "Now: in use.");
        else if (s.rfxOwnPace == 1) snprintf(b, sizeof(b), "Not in use: %s.", pace::why.load());
        static const char *const kH[] = {
            "Tried only when the game falls short with the graphics card under 88 % busy, and kept only if the frame rate rises.",
            "Always. Can make frames uneven where Reflex works well.",
            "The driver's Reflex starts the frames." };
        int v = s.rfxOwnPace == 2 ? 0 : s.rfxOwnPace == 1 ? 1 : 2;
        const int was = v;
        ui::Choice("Pace Reflex games itself", v, 0, kFull, { "Automatic", "On", "Off" }, kH[v]);
        if (v != was) s.rfxOwnPace = v == 0 ? 2 : v == 1 ? 1 : 0;
        if (b[0]) ui::Note("%s", b);
        char al[100] = "";
        if (!st.rfxGameUses) snprintf(al, sizeof(al), "not used: no Reflex in this game");
        else if (s.reflexAlign && st.alignSlackMs >= 0.0) snprintf(al, sizeof(al), "ready %.1f ms before the flash, moved %+.1f ms", st.alignSlackMs, st.alignShiftMs);
        else if (s.reflexAlign) snprintf(al, sizeof(al), "%s", s.pacingMode == 0 ? "not in use: needs Lowest latency" : "not in use");
        ui::Toggle("Line Reflex up with flashes", s.reflexAlign, kDef.reflexAlign, kFull, "Times the start of each frame so it is ready just before its flash. Needs Lowest latency.", al, !st.rfxGameUses);
#else
        ui::Line(kMain, "Reflex: %s. Frame generation: %s.", g_vkSleepSeen.load() ? "used by the game" : "not used by the game", fg);
        ui::Toggle("Pace Reflex games at their sleep", s.reflexAtSleep, kDef.reflexAtSleep, kFull, "The game waits before it reads your input, not with a finished frame in hand. Used by the automatic caps.",
                   st.rfxLimitUs > 0 ? "in use" : nullptr);
        ui::Toggle("Line Reflex up with flashes", s.reflexAlign, kDef.reflexAlign, kFull, "Times the start of each frame so it is ready just before its flash. Needs Lowest latency.");
#endif
        ui::Toggle("Free FG when Reflex holds it", s.fgReflexFix, kDef.fgReflexFix, kFull,
                   "When Reflex holds frame generation back, the driver's low latency mode is switched off while it runs, and on again if that doesn't help.",
                   !s.fgReflexFix ? nullptr : st.fgActive ? kTry[std::max(0, std::min(3, fgr::state.load()))] : "no frame generation now");
#ifndef BFI_VK
        {
            ui::Only a(s.gameCap == 1, "only at the Refresh rate cap");
            const bool idle = st.rfxGameUses || (!st.fgActive && g_fgFactNoRfx.load() <= 1 && st.fgLimitUs <= 0);
            char fl[80] = "";
            if (st.rfxGameUses) snprintf(fl, sizeof(fl), "not used: the game has Reflex");
            else if (idle) snprintf(fl, sizeof(fl), "not used: no frame generation now");
            else if (s.fgLimitNoReflex && st.fgLimitUs > 0) snprintf(fl, sizeof(fl), "in use: %.1f ms per rendered frame", st.fgLimitUs / 1000.0);
            ui::Toggle("Limit FG without Reflex", s.fgLimitNoReflex, kDef.fgLimitNoReflex, kFull,
                       "For frame generation without Reflex, e.g. XeSS through OptiScaler: holds the game so every flash shows the next frame.", fl, idle);
        }
#endif
    }
    ui::EndSection();

    ui::Section("Loading and hitches");
    ui::Toggle("Hitch guard", s.hitchGuard, kDef.hitchGuard, kFull, "Pauses BFI during loading and missed refreshes, at the same brightness.", st.hitchPaused ? "BFI is paused now" : nullptr);
    { ui::Only o(s.hitchGuard != 0, "needs Hitch guard");
      ui::SliderI("Loading: no new frame for", s.hitchGapMs, 150, 5000, kDef.hitchGapMs, "%d ms", kFull, "Counts as loading when the game shows no new frame for this long."); }
    ui::EndSection();

    ui::Section("Presenter");
    {
        ui::SliderI("Presenter buffers", s.presBuffers, 2, 4, kDef.presBuffers, "%d", kFull, "3 suits most games. 4 gives the strobe more slack against flashes, for one more full-size image of video memory. "
                                                                                               "" kNextBuf);
        if (st.presBufs > 0 && st.presBufs != s.presBuffers) ui::Note("%d now.", st.presBufs);
        ui::Choice("Queue one refresh ahead", s.queueAhead, kDef.queueAhead, kFull, { "Off", "On", "Automatic" },
                   "Keeps one extra refresh ready, so a late one doesn't flash. One refresh more delay (8 ms at 120 Hz). Automatic: only while refreshes keep being missed.");
        if (s.queueAhead == 2) ui::Note(st.qaAuto ? "Now: on." : "Now: off.");
        const bool qaOn = s.queueAhead == 1 || (s.queueAhead == 2 && st.qaAuto);
        const int bufs = st.presBufs > 0 ? st.presBufs : s.presBuffers;
#ifndef BFI_VK
        const int dk = g_darkState.load();
#else
        const int dk = 0;
#endif
        // Why it isn't running: the settings that rule it out, then what the presenter found.
        const char *why = !s.queueDark || !s.enabled ? nullptr : !s.pacing ? "Needs Wait for vblank on." : qaOn ? "Not used while Queue one refresh ahead is on." :
            bufs < 3 ? (s.presBuffers >= 3 ? "Not in use yet: 3 presenter buffers aren't there yet." : "Needs 3 presenter buffers.") :
            GradualSaverOn(s) ? "Not used while the LCD saver drifts." :
            dk == 2 ? "Off for now: the queued refreshes kept waiting (see the log; it tries again later)." :
            dk == 3 ? "Off for now: Show overlays holds the queued refresh up. Turn that off to use this." :
            dk == 4 ? "Off for now: a frame limiter holds the presenter (RTSS, NVIDIA's Max Frame Rate, or Low Latency Mode Ultra / Reflex with G-SYNC + VSync); see the log." : nullptr;
        ui::Toggle("Queue the dark refresh", s.queueDark, kDef.queueDark, kFull, "Draws the dark refresh right after the lit one, so stalls do less harm. No added delay.",
                   s.queueDark && !why && dk == 1 ? "in use" : nullptr);
        if (why) ui::Warn("%s", why);
        ui::Toggle("Wait for vblank", s.pacing, kDef.pacing, kFull, "One present per refresh, nothing waiting: the lowest delay. Just-in-time release needs it.");
#ifndef BFI_VK
        ui::Toggle("Present on own queue", s.ownQueue, kDef.ownQueue, kFull, "The presenter uses its own queue on the graphics card. Applies when the game next creates its window.");
#endif
        ui::Toggle("Multimedia scheduler", s.threadBoost, kDef.threadBoost, kFull, "Windows runs the presenter ahead of normal programs. A late flash flickers; a late game frame only stutters. Applies at the next start.");
#ifndef BFI_VK
        const bool wait = g_deferPresenter.load() && !g_ownPresentQueue && !g_dx11.load() && s.selfResize;
        ui::Toggle("Resize the game to start BFI", s.selfResize, kDef.selfResize, kFull, "For games where BFI waits until you change the resolution. The presenter then resizes the game itself.",
                   wait ? (g_wrapperVtbl.load() ? "BFI starts in a few seconds" : "not available here") : nullptr);
        ui::Toggle("Show overlays (RTSS, Steam)", s.showOverlays, kDef.showOverlays, kFull, "Shows the RTSS and Steam overlays over BFI. Some games crash with it: then turn it off. Applies at the next start.",
                   g_showOverlaysBoot >= 0 && s.showOverlays != g_showOverlaysBoot ? "restart the game to apply" : nullptr);
#ifndef _WIN64
        if (s.showOverlays) ui::Warn("Not supported in 32-bit games.");
#endif
        if (s.showOverlays && g_glActive.load()) ui::Warn("Not supported in OpenGL games.");
#else
        ui::Choice("Graphics card priority", s.queuePriority, kDef.queuePriority, kFull, { "Normal", "High", "Realtime" },
                   "Draws the flashes ahead of the game's work. Realtime needs the right from Manager > GPU priority, else High is used. Applies at the next start.");
        if (st.queueInfo[0]) ui::Note("Now: %s.", st.queueInfo);
        ui::Toggle("Exclusive fullscreen", s.vkExclusive, kDef.vkExclusive, kFull, "Keeps overlays and menus from disturbing the flashes. Needs a window that covers the screen. Applies at the next start.",
                   st.fseState < 0 ? nullptr : st.fseState ? "in use" : "not now: another window, or not full screen");
        ui::Toggle("Rebuild the swap chain by itself", s.vkAutoRecover, kDef.vkAutoRecover, kFull, "When a window over the game has upset the flashes for 5 seconds, the swap chain is built anew and the presenter starts again. A short pause.");
        if (ui::Buttons(kFull, { "Rebuild the swap chain now" }) == 0) g_rebuildAsk.store(true);
        if (ui::g.vis) ui::Note("%s", ui::Expand("The same as {vk}: for flashes that don't settle after an overlay, a menu or Alt+Tab. A short pause.").c_str());
#endif
    }
    ui::EndSection();
}

// ---- the HUD (1.1.0 t74)
static const char *const kHudHelp[3] = {
    "The HUD moves with the scene on filled flashes.",
    "The HUD is never moved. Found by itself: what the game hands over, else the game's own drawing, else what stands still in the picture. Known games are set as they were found to work.",
    "The HUD is never moved. You choose below where it is found." };
#ifndef BFI_VK
#ifdef _WIN64
static double stillhud_lookT() { return gmo::stillhud::lookT.load(); }
#else
static double stillhud_lookT() { return -100.0; }
#endif
#else
#ifdef _WIN64
static double stillhud_lookT() { return gvk::hudLookT.load(); }
#else
static double stillhud_lookT() { return -100.0; }
#endif
#endif
static void HudOffRow()
{
    if (!hauto::off.load() && !hauto::wrong.load()) return;
    ui::Warn("Not captured from the game's drawing: the game crashed or froze soon after that began. It is looked for in the picture only.");
    if (ui::Shown(kMain, false) && ImGui::Button("Try it again")) hauto::forget = true;
}
static void HudShowRow(Settings &s)
{
    const int was = s.warpLayerDebug;
#ifndef BFI_VK
    ui::Toggle("Show what is held still", s.warpLayerDebug, 0, kMain, "Green: captured, laid back on top. Magenta: found by the HUD mask or in the picture. The rest moves with the scene. Off again at the next start.");
#else
    ui::Toggle("Show what is held still", s.warpLayerDebug, 0, kMain, "Tints green what is held. The rest moves with the scene. Off again at the next start.");
#endif
    if (was && !s.warpLayerDebug) IniWriteInt("FrameWarpHudLayerDebug", 0);      // 1.0.68: off is saved at once
}
// The defaults of this tab tried without losing one's own settings (TryDefaults)
static void TryRow(const Settings &s)
{
    int on = g_tryDef ? 1 : 0; const int was = on;
    ui::Toggle("Try the default settings", on, 0, kMain, "Uses this tab's settings as a new user has them, also at the next starts. Yours stay in BFIPresenter.ini and come back when you turn this off. Changes made here meanwhile aren't saved.");
    if (on) ui::Note("Your own settings on this tab are kept in BFIPresenter.ini and not used now.");
    if (on != was) { IniWriteInt("TryDefaults", on); ReloadIni(s); }
}
static void TabWarp(const Status &st, Settings &s)
{
    const bool on = s.frameWarp != 0, game = on && s.warpGame;
    const bool moving = on && (s.fillAuto || !(s.warpInterp && st.ipNow >= 0));          // the last frame is moved (interpolation off, or can't run)
    ui::Section("Flashes without a new frame");
    if (!on) ui::Line(kMain, "Choose Frame warp, Halfway or Interpolation to see its settings.");
    else if (st.warpOn < 0) { ui::Shown(kMain, false); ui::Wrapped(ui::kRed, "Frame warp isn't available here (see its log)."); }
    else
    {
        const bool fgOff = st.fgActive && !s.warpGameFg;                  // the game's motion isn't used with frame generation
#ifndef BFI_VK
        const int src = st.warpCycles ? st.warpSrc : (s.warpGame && !fgOff && st.warpGameState > 0 ? st.warpGameState : 0);
        char m[260], w[160];
        snprintf(m, sizeof(m), "Motion %s%s%s", src == 1 ? "from the game" : src == 2 ? "from the game, without depth" : "measured from the picture",
                 src <= 0 ? "" : st.warpGameVia == 1 ? " (DLSS)" : " (Streamline)",
                 s.warpGame && fgOff && st.warpGameState > 0 ? ": the game's is off with frame generation" : "");
#else
        const int src = st.warpCycles ? st.warpSrc : (s.warpGame && !fgOff && st.warpGameState > 0 ? st.warpGameState : 0);
        char m[260], w[160];
        snprintf(m, sizeof(m), "Motion %s%s", src == 1 ? "from the game (DLSS)" : src == 2 ? "from the game (DLSS), without depth" : "measured from the picture",
                 s.warpGame && fgOff && st.warpGameState > 0 ? ": the game's is off with frame generation" : "");
#endif
        if (st.warpOn == 2)      snprintf(w, sizeof(w), "%d flashes a second moved, %.2f frames ahead on average.", st.warpCycles, st.warpAvg);
        else if (st.ipNow > 0)   snprintf(w, sizeof(w), "%d flashes a second drawn between frames.", st.ipBetween);
        else if (st.warpRate > 0.0) snprintf(w, sizeof(w), "%s: the game makes %.0f %% of the strobe rate.", st.ipCan ? "Ready" : "Waiting", st.warpRate * 100.0);
        else                     snprintf(w, sizeof(w), "Waiting for the game's frame rate.");
        ui::Line(kMain, "%s. %s", m, w);
#ifndef BFI_VK
        if (s.warpGame && src <= 0 && !fgOff && st.warpGameWhy[0]) ui::Note("The game's motion isn't used: %s.", st.warpGameWhy);
        else if (s.warpGame && st.warpGameState == 0) ui::Note("The game hands over no motion vectors (it needs DLSS or Streamline, DirectX 12, 64-bit).");
#else
        if (s.warpGame && st.warpGameState == 0) ui::Note("The game hands over no motion vectors (it needs DLSS, 64-bit).");
#endif
    }
    FillRows(st, s);
    TryRow(s);
    ui::Only repeat(on, "not with Repeat");
    {
        int v = !s.warpGame ? 0 : s.warpGameFg ? 2 : 1;
        const int was = v;
        static const char *const kH[] = {
            "Motion is measured from the picture. Even pacing, Interpolation and the HUD options need the game's vectors.",
            "Used while frame generation is off. With it on, motion is measured from the picture.",
            "Used with frame generation too. Edges can double there." };
        ui::Choice("Game's motion vectors", v, 1, kMain, { "Off", "Without FG", "Always" }, kH[v]);
        if (v != was) { s.warpGame = v ? 1 : 0; s.warpGameFg = v == 2 ? 1 : 0; }
        {
            ui::Only a(moving, "not with Interpolation");
            ui::Slider("Furthest ahead", s.warpMax, 0.25f, 1.5f, kDef.warpMax, "%.2f frames", kFull, "A frame is never moved further than this. Lower: fewer errors, but gaps are only partly filled.");
            char h[220];
            const double sh = StrobeHz(st, s);
            if (sh > 1.0) snprintf(h, sizeof(h), "Frame warp works from this share of the strobe rate: %.0f fps here. A lower frame rate cap goes before it.", s.warpMinRate * sh / 100.0);
            else snprintf(h, sizeof(h), "Frame warp works from this share of the strobe rate. A lower frame rate cap goes before it.");
            ui::SliderI("Only from", s.warpMinRate, 30, 95, kDef.warpMinRate, "%d %%", kFull, h);
            {
                ui::Only b(game, "needs the game's motion vectors");
                ui::Toggle("Ease off with the motion", s.warpEaseNoFg, kDef.warpEaseNoFg, kFull,
                           "A moved flash follows how the motion changes: moved less as the camera stops, so it doesn't overshoot, and more as it gets going.",
                           st.fgActive ? "always on with frame generation" : nullptr);
                { ui::Only o(s.warpEaseNoFg || st.fgActive, "needs Ease off with the motion");
                  ui::Slider("Ease off strength", s.warpEaseStr, 0.0f, 3.0f, kDef.warpEaseStr, "%.2f", kFull, "How closely a moved flash follows a change in the motion. 1 is recommended. Lower it if a steady turn shakes."); }
            }
            ui::Toggle("Ease off on input release", s.warpInputEase, kDef.warpInputEase, kFull, "Also eases off the moment you let go of the controller or mouse.");
            { ui::Only o(s.warpInputEase != 0, "needs Ease off on input release");
              ui::Slider("How quickly", s.warpInputEaseMs, 20.0f, 300.0f, kDef.warpInputEaseMs, "%.0f ms", kFull, "How long the move takes to fade after you let go. Shorter: less overshoot."); }
            { ui::Only o(game && s.warpGameFg, "only with Game's motion vectors on Always");
              ui::Slider("Furthest ahead with FG", s.warpMaxGameFg, 0.1f, 1.5f, kDef.warpMaxGameFg, "%.2f frames", kFull, "The same limit while frame generation is on. Further out it overshoots and snaps back."); }
        }
        ui::Toggle("Pause in letterboxed scenes", s.warpPauseLb, kDef.warpPauseLb, kFull, "No frame warp in letterboxed cutscenes, where quick cuts have no motion to follow.");
    }
    ui::EndSection();
    if (!on && !ui::g.full)
    {
        ui::Only live(true, nullptr); ui::g.off = nullptr;      // still on: it can be turned off here
        ui::Section("CRT-Standalone");
        if (s.crtHandoff) ui::Toggle("Apply it after frame warp", s.crtHandoff, kDef.crtHandoff, kFull, "Only used with frame warp on.");
        ui::EndSection();
        return;
    }

    ui::Section("HUD");
    if (on && !game) ui::Line(kFull, "The HUD options need the game's motion vectors.");
    {
        ui::Only a(game, "needs the game's motion vectors");
#ifndef BFI_VK
        const int lk = gmo::LayerNow();
        int hv = !s.warpGameHud ? 0 : s.hudAuto ? 1 : 2;
        const int hw = hv;
        ui::Choice("Keep the HUD still", hv, 1, kMain, { "Off", "Automatic", "By hand" }, kHudHelp[hv]);
        if (hv != hw) { s.warpGameHud = hv != 0; if (hv) s.hudAuto = hv == 1; }
        if (game && hv == 1)
        {
            const bool none = afill::Fills(s) == false;
            ui::Note("%s", s.hudLayer && lk >= 0 ? (lk <= 2 ? "Now: the game hands its HUD over." : lk == 3 ? "Now: captured, from the frame before and after its HUD." : "Now: captured, the game's own HUD texture.") :
                           st.warpHud > 0 ? "Now: held by the HUD mask." : none ? "Now: nothing is moved, so there is nothing to hold." :
                           Now() - stillhud_lookT() < 2.0 ? "Now: looked for in the picture." : "Now: not found yet.");
            HudOffRow();
            HudShowRow(s);
        }
        else if (game && hv == 2)
        {
            const bool fgNo = st.fgActive && !s.warpGameFg;
            const char *how = s.hudLayer && lk >= 0 ? (lk <= 2 ? "Now: the game hands its HUD over." : lk == 3 ? "Now: captured, from the frame before and after its HUD." : "Now: captured, the game's own HUD texture.") :
                              st.warpHud > 0 ? "Now: held by the HUD mask." :
                              fgNo ? "Now: not found. Frame generation is on: set Game's motion vectors to Always." :
                              s.hudCapture ? "Now: no HUD found in the game's drawing yet." : "Now: the game hands no HUD over. Try Capture the HUD.";
            ui::Note("%s", how);
#ifdef _WIN64
            if (s.hudLayer)
                ui::Toggle("Capture the HUD", s.hudCapture, kDef.hudCapture, kMain, "Finds the HUD in the game's own drawing. Turn it on if the HUD shakes with frame warp.",
                           s.hudCapture && gmo::CapPaused() ? "paused for this session: see the log" : nullptr);
#endif
            ui::Toggle("Look for it in the picture", s.hudFind, kDef.hudFind, kMain, "Where no HUD is given or captured: what stands still while the scene moves is held. Takes a moment to notice a new part. Not with frame generation.");
            if (s.hudLayer)
            {
                HudShowRow(s);
            }
#ifdef _WIN64
            if (s.hudLayer && s.hudCapture)
            {
                const bool uiTex = hc::UiTexture();
                const bool ch = s.hudCurve != 0.0f || s.hudScaleX != 1.0f || s.hudScaleY != 1.0f || s.hudOffX != 0.0f || s.hudOffY != 0.0f, show = hudAdjust || ch;
                if (ui::Shown(kMain, false) && ImGui::Button(show ? "- Adjust the HUD" : "+ Adjust the HUD")) hudAdjust = !hudAdjust;
                if (show)
                {
                    if (!uiTex) ui::Note("Not in use: the sliders only act on the game's own HUD texture, and the HUD doesn't come from it now.");
                    bool drag = false;
                    auto sl = [&](const char *n, float &v, float lo, float hi, float d, const char *f, const char *h)
                    { const float w = v; ui::Slider(n, v, lo, hi, d, f, kMain, h); if (v != w) drag = true; };
                    sl("HUD curve", s.hudCurve, -0.5f, 0.5f, 0.0f, "%.3f", "For a HUD that is bent on the screen, like in a visor. Set it so the green sits on the HUD, also near the corners.");
                    sl("HUD scale across", s.hudScaleX, 0.7f, 1.3f, 1.0f, "%.3f", "For a HUD shown narrower or wider than it is drawn. Set it so the green sits on the HUD.");
                    sl("HUD scale down", s.hudScaleY, 0.7f, 1.3f, 1.0f, "%.3f", "For a HUD shown lower or taller than it is drawn. Set it so the green sits on the HUD.");
                    sl("HUD move right", s.hudOffX, -5.0f, 5.0f, 0.0f, "%.2f %%", "Moves the held HUD to the right, in % of the screen. Below 0: to the left.");
                    sl("HUD move down", s.hudOffY, -5.0f, 5.0f, 0.0f, "%.2f %%", "Moves the held HUD down, in % of the screen. Below 0: up.");
                    ui::Note("Green and magenta show while you drag a slider.");
                    static bool held = false;                // from the first change until the mouse button is let go
                    if (drag) held = true;
                    if (!ImGui::IsAnyItemActive()) held = false;
                    if (held || drag) g_hudAdjT.store(Now());
                }
            }
#endif
            ui::Toggle("Lay the HUD back on top", s.hudLayer, kDef.hudLayer, kFull, "The scene moves under the HUD and the HUD is laid back on top, see-through parts included.");
#ifdef _WIN64
            if (s.hudLayer && s.hudCapture)
            {
                ui::Toggle("Also 16-bit float HUD", s.hudCaptureFloat, kDef.hudCaptureFloat, kFull, "For games that draw their HUD into a 16-bit float texture, e.g. Control Resonant. Can crash other games.");
                if (s.hudCaptureFloat) ui::Warn("If the game freezes or crashes with this on: HudCaptureFloat=0 in BFIPresenter.ini.");
                ui::Toggle("Full-screen passes, indexed", s.hudCaptureIdx, kDef.hudCaptureIdx, kFull, "For games where the capture finds nothing, e.g. Hellraiser. Leave it off elsewhere. Restart the game after changing it.");
                const bool uiTex = hc::UiTexture();
                ui::Toggle("Also what's drawn after it", s.hudCaptureAfter, kDef.hudCaptureAfter, kFull, "For HUD parts the game draws last, straight onto the picture.",
                           uiTex ? nullptr : "not in use: no HUD texture now", !uiTex);
            }
#endif
        }
        // What the choice above leaves out
        if (!game || hv != 2 || !s.hudLayer || !s.hudCapture)
        {
            int none = 0;
            if (!game || hv == 0) { ui::Only o(false, "not with Keep the HUD still: Off"); ui::Toggle("Show what is held still", none, 0, kMain, "Tints what is held still."); }
            const bool hand = game && hv == 2;
            ui::Only o(hand, "only with Keep the HUD still: By hand");
#ifdef _WIN64
            { ui::Only p(hand && s.hudLayer, "needs Lay the HUD back on top"); if (ui::g.off) ui::Toggle("Capture the HUD", none, 0, kMain, "Finds the HUD in the game's own drawing."); }
#endif
            if (!hand)
            {
                ui::Toggle("Look for it in the picture", none, 0, kMain, "Where no HUD is given or captured: what stands still while the scene moves is held.");
                ui::Toggle("Lay the HUD back on top", none, 0, kFull, "The scene moves under the HUD and the HUD is laid back on top, see-through parts included.");
            }
#ifdef _WIN64
            ui::Only q(false, "needs Capture the HUD");
            ui::Toggle("Also 16-bit float HUD", none, 0, kFull, "For games that draw their HUD into a 16-bit float texture, e.g. Control Resonant. Can crash other games.");
            ui::Toggle("Full-screen passes, indexed", none, 0, kFull, "For games where the capture finds nothing, e.g. Hellraiser.");
            ui::Toggle("Also what's drawn after it", none, 0, kFull, "For HUD parts the game draws last, straight onto the picture.");
            ui::Toggle("Adjust the HUD", none, 0, kFull, "Curve, scale and move, for a HUD that is shown in another place than it is drawn, like in a visor.");
#endif
        }
#else
        int hv = s.hudAuto ? 1 : s.hudCapture ? 2 : 0;
        const int hw = hv;
        ui::Choice("Keep the HUD still", hv, 1, kMain, { "Off", "Automatic", "By hand" }, kHudHelp[hv]);
        if (hv != hw) { s.hudAuto = hv == 1; if (hv != 1) s.hudCapture = hv == 2; }
        if (game && hv == 1)
        {
            const int how = hcv::HowNow();
            ui::Note("%s", how == 1 ? "Now: captured, from the frame before and after its HUD." : how == 2 ? "Now: captured, the game's own HUD layer." :
                           !afill::Fills(s) ? "Now: nothing is moved, so there is nothing to hold." : Now() - stillhud_lookT() < 2.0 ? "Now: looked for in the picture." : "Now: not found yet.");
            HudOffRow();
            HudShowRow(s);
        }
        else if (game && hv == 2)
        {
            ui::Toggle("Look for it in the picture", s.hudFind, kDef.hudFind, kMain, "Where no HUD is given or captured: what stands still while the scene moves is held. Takes a moment to notice a new part. Not with frame generation.");
            HudShowRow(s);
            if (st.fgActive && !s.warpGameFg) ui::Note("Frame generation is on: set Game's motion vectors to Always.");
        }
        // What the choice above leaves out
        if (!game || hv != 2)
        {
            int none = 0;
            if (!game || hv == 0) { ui::Only o(false, "not with Keep the HUD still: Off"); ui::Toggle("Show what is held still", none, 0, kMain, "Tints what is held still."); }
            ui::Only o(false, "only with Keep the HUD still: By hand");
            ui::Toggle("Look for it in the picture", none, 0, kMain, "Where no HUD is given or captured: what stands still while the scene moves is held.");
        }
#endif
    }
    ui::Toggle("Find it before effects", s.warpStillPre, kDef.warpStillPre, kFull, "Looks for the HUD before ReShade's effects, so a CRT shader's glow doesn't break it up.");
#ifdef _WIN64
#ifndef BFI_VK
    namespace probe = hp;
#else
    namespace probe = vhp;
#endif
    if (!on) {}
    else if (probe::Running()) ui::Line(kFull, "Logging how the game draws its HUD ...");
    else if (ui::Buttons(kFull, { probe::Done() > 0 ? "Log how the game draws its HUD (logged)" : "Log how the game draws its HUD" }) == 0) probe::Start();
#endif
    ui::EndSection();

    ui::Section("Edges of characters and objects");
    {
        // "at most": with Less on slow edges the value is the most an edge gets
        const char *dl = game && s.warpDilAuto ? "Edge dilation, at most##dil" : "Edge dilation##dil";
        ui::Slider(dl, s.warpDilate, 0.0f, kDilMax, kDef.warpDilate, "%.1f", kMain, "Too low: a thin outline stays behind. Too high: a halo. 1-3 fits most games. Halfway and Interpolation use at most 2.", 0.5f);
        {
            ui::Only a(game, "needs the game's motion vectors");
            char b[64] = "";
            if (s.warpDilAuto) snprintf(b, sizeof(b), "frames moved up to %.2f lately", (double)g_dilAhead.load());
            ui::Toggle("Less on slow edges", s.warpDilAuto, kDef.warpDilAuto, kFull,
                       "The Edge dilation above becomes the maximum. Fast edges get up to all of it, slow ones as little as 1. Makes no difference when it is set to 1 or less.", b);
            static const char *const kH[] = { "Uses the Edge dilation you set.", "Measures three values and shows which fits best. Changes nothing on screen.",
                                              "Finds the best Edge dilation for this game by itself. The value you set is only where it starts." };
            ui::Choice("Self-tune dilation", s.warpTune, kDef.warpTune, kFull, { "Off", "Measure", "Adjust" }, kH[std::max(0, std::min(2, s.warpTune))]);
            if (s.warpTune)
            {
                char tt[200];
                gm::TuneTextNow(tt, sizeof(tt));
                ui::Note("%s", tt[0] ? tt : "No moving edges measured yet.");
            }
            { ui::Only o(s.warpTune == 2, "only with Self-tune dilation: Adjust");
              ui::Slider("Prefer less dilation", s.warpTuneLean, 0.0f, 2.0f, kDef.warpTuneLean, "%.1f texels", kFull, "Uses this much less than the best value found, because too much shows more than too little.", 0.5f); }
            ui::Toggle("Keep shadows with the object", s.warpShade, kDef.warpShade, kMain, "Only where a shadow flickers behind a car or a character. Costs graphics card time.");
            ui::Toggle("Keep contact edges", s.warpContact, kDef.warpContact, kFull, "Where a car or a foot meets the ground, the ground no longer drags the lower outline along.");
            { ui::Only o(s.warpContact != 0, "needs Keep contact edges");
              ui::Toggle("Show contact edges", s.warpVecDebug, 0, kFull, "Tints ground that is kept in place in magenta. Only for looking."); }
#ifndef BFI_VK
            ui::Toggle("Smooth moved edges", s.warpSmooth, kDef.warpSmooth, kFull, "Softens the hard, stepped outline around things on moved flashes.");
#endif
        }
    }
    ui::EndSection();

    ui::Section("Motion");
    {
        ui::Only a(game, "needs the game's motion vectors");
        ui::Slider("Motion vector scale", s.warpGameScale, 0.25f, 2.0f, kDef.warpGameScale, "%.3f", kFull, "Leave at 1. Change it only if moved flashes overshoot or fall short in every scene.");
        ui::Toggle("Check the vector scale", s.warpScaleChk, kDef.warpScaleChk, kFull, "Measures which scale fits this game and shows the result. Changes nothing on screen.");
        if (s.warpScaleChk)
        {
            char tt[220];
            gm::ScaleTextNow(tt, sizeof(tt));
            ui::Note("%s", tt[0] ? tt : "Measuring: move or turn the camera.");
        }
        ui::Toggle("Measured where it's wrong", s.warpMeasFix, kDef.warpMeasFix, kFull, "Only for games where the character stutters while the scene moves smoothly. Uses the measured motion there.");
        { ui::Only o(s.warpMeasFix != 0, "needs Measured where it's wrong");
          ui::Toggle("Show where it is used", s.warpVecDebug, 0, kFull, "Orange: the measured motion is used. Yellow: the two disagree, and the game's is kept. Only for looking."); }
    }
    {
        ui::Only a(moving, "not with Interpolation");
        ui::Toggle("Whole pixels", s.warpWholePx, kDef.warpWholePx, kFull, "Moved flashes stay as sharp as the original, but fine detail steps by whole pixels.");
        ui::Slider("Snap moves across", s.warpSnapX, 0.0f, 16.0f, kDef.warpSnapX, s.warpSnapX > 0.0f ? "%.2f px" : "off", kFull, "With a CRT shader: set it to the width of the mask, so the mask stays in place. 0: off.");
        ui::Slider("Snap moves up and down", s.warpSnapY, 0.0f, 16.0f, kDef.warpSnapY, s.warpSnapY > 0.0f ? "%.2f px" : "off", kFull, "With a CRT shader: set it to the scanline width, so the scanlines don't break up. 0: off.");
        if ((s.warpSnapX > 0.0f || s.warpSnapY > 0.0f) && s.crtHandoff && CrtState() == 2) ui::Note("Not used while CRT-Standalone is applied after frame warp: its scanlines no longer move.");
    }
    ui::EndSection();

    ui::Section("Screen edges");
    {
        static const char *const kH[] = { "The move eases off toward the edge, so nothing has to be made up.", "The picture next to the edge is mirrored into the gap.", "The last pixels are stretched over the gap." };
        ui::Choice("Uncovered edge", s.warpEdge, kDef.warpEdge, kFull, { "Fade", "Mirror", "Repeat" }, kH[std::max(0, std::min(2, s.warpEdge))]);
        ui::Slider("Zoom in", s.warpZoom, 0.0f, 8.0f, kDef.warpZoom, s.warpZoom > 0.0f ? "%.1f %%" : "off", kFull, "Hides a margin around the screen, so a pan brings in real picture. 2-3 % to start. Also cuts HUD corners a little.");
    }
    ui::EndSection();

    ui::Section("CRT-Standalone");
    if (s.crtHandoff) ui::g.off = nullptr;      // on: it can always be turned off
    {
#ifndef BFI_VK
        const int cs = s.crtHandoff ? crt::StateNow() : 0;
        ui::Toggle("Apply it after frame warp", s.crtHandoff, kDef.crtHandoff, kFull,
                   "Draws the mask and scanlines after the move, so they don't shimmer. Needs BFI_PRESENTER_HANDOFF=1 in CRT-Standalone's preprocessor definitions.",
                   !s.crtHandoff ? nullptr : cs == 2 ? "in use" : cs == 1 ? "CRT-Standalone doesn't hand off" : cs == -3 ? "its PIPELINE doesn't match this game: see the log" :
                   cs < 0 ? "not with this CRT-Standalone setup" : "waiting");
#else
        const int cs = s.crtHandoff ? CrtState() : 0, rdy = g_crtReady.load();
        ui::Toggle("Apply it after frame warp", s.crtHandoff, kDef.crtHandoff, kFull,
                   "Draws the mask and scanlines after the move, so they don't shimmer. Needs BFI_PRESENTER_HANDOFF=1 in CRT-Standalone's preprocessor definitions.",
                   !s.crtHandoff ? nullptr : cs == 2 && rdy == 2 ? "not here: no compute queue (see the log)" : cs == 2 && !rdy ? "starts again for it" : cs == 2 ? "in use" :
                   cs == 1 ? "CRT-Standalone doesn't hand off" : cs == -3 ? "its PIPELINE doesn't match this game: see the log" : cs == -1 ? "not with this CRT-Standalone setup" :
                   cs == -2 ? "off: see the log" : "waiting");
#endif
    }
    ui::EndSection();
}

// ---------------------------------------------------------------- shortcut keys
// ReShade can hold the keyboard back from Windows' key state while its menu is open, so both are asked: ImGui and Windows.
static bool KeyDownNow(int vk)
{
    if (keys::Down(vk)) return true;
    ImGuiKey k = ImGuiKey_None;
    if (vk >= 'A' && vk <= 'Z') k = (ImGuiKey)(ImGuiKey_A + (vk - 'A'));
    else if (vk >= '0' && vk <= '9') k = (ImGuiKey)(ImGuiKey_0 + (vk - '0'));
    else if (vk >= VK_F1 && vk <= VK_F24) k = (ImGuiKey)(ImGuiKey_F1 + (vk - VK_F1));
    else if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9) k = (ImGuiKey)(ImGuiKey_Keypad0 + (vk - VK_NUMPAD0));
    else switch (vk)
    {
    case VK_INSERT: k = ImGuiKey_Insert; break; case VK_END: k = ImGuiKey_End; break; case VK_PRIOR: k = ImGuiKey_PageUp; break;
    case VK_NEXT: k = ImGuiKey_PageDown; break; case VK_PAUSE: k = ImGuiKey_Pause; break; case VK_UP: k = ImGuiKey_UpArrow; break;
    case VK_DOWN: k = ImGuiKey_DownArrow; break; case VK_LEFT: k = ImGuiKey_LeftArrow; break; case VK_RIGHT: k = ImGuiKey_RightArrow; break;
    case VK_SPACE: k = ImGuiKey_Space; break; case VK_ESCAPE: k = ImGuiKey_Escape; break; case VK_DELETE: k = ImGuiKey_Delete; break;
    }
    return k != ImGuiKey_None && ImGui::IsKeyDown(k);
}
static int ModsNow()
{
    const ImGuiIO &io = ImGui::GetIO();
    const int m = keys::Mods();
    return m | (io.KeyCtrl ? keys::kCtrl : 0) | (io.KeyAlt ? keys::kAlt : 0) | (io.KeyShift ? keys::kShift : 0);
}
static std::vector<int> held;                                // keys down when the wait began: they have to come up first
static const std::vector<int> &Candidates()
{
    static const std::vector<int> all = []
    {
        std::vector<int> v;
        for (int k = 'A'; k <= 'Z'; k++) v.push_back(k);
        for (int k = '0'; k <= '9'; k++) v.push_back(k);
        for (int k = VK_F1; k <= VK_F24; k++) v.push_back(k);
        for (const keys::Named &n : keys::kNamed) v.push_back(n.vk);
        v.push_back(VK_ESCAPE); v.push_back(VK_DELETE);
        return v;
    }();
    return all;
}
static void Listen(int i)
{
    keyMsg.clear();
    held.clear();
    if (i >= 0) for (int k : Candidates()) if (KeyDownNow(k)) held.push_back(k);
    keys::listening.store(i);
}
static void ListenTick()
{
    const int i = keys::listening.load();
    if (i < 0) return;
    held.erase(std::remove_if(held.begin(), held.end(), [](int k) { return !KeyDownNow(k); }), held.end());
    for (int k : Candidates())
    {
        if (!KeyDownNow(k) || std::find(held.begin(), held.end(), k) != held.end()) continue;
        held.push_back(k);
        if (k == VK_ESCAPE) { Listen(-1); return; }
        const int m = ModsNow();
        if (k == VK_DELETE) { if (!keys::Set(i, 0)) keyMsg = "Couldn't be saved: changed until the game closes."; keys::listening.store(-1); return; }
        if (!m && !(k >= VK_F1 && k <= VK_F24)) { keyMsg = "Use Ctrl, Alt or Shift with it, or a function key."; return; }
        const int c = m | k;
        for (int j = 0; j < keys::Count; j++)
            if (j != i && keys::combo[j].load() == c) { keyMsg = keys::Name(c) + " is already used for: " + keys::kDef[j].label + ". Press another."; return; }
        keyMsg.clear();
        if (!keys::Set(i, c)) keyMsg = "Couldn't be saved: changed until the game closes.";
        keys::listening.store(-1);
        return;
    }
}
static void KeyRow(int i, bool full)
{
    const char *label = keys::kDef[i].label;
#ifndef BFI_VK
    if (i == keys::Rebuild) return;                          // the other version's own
#endif
    const int c = keys::combo[i].load(), src = keys::from[i].load();
    const bool ch = c != keys::Default(i) && src != 2, wait = keys::listening.load() == i;
    if (!ui::RowBegin(label, full, c != keys::Default(i))) return;
    ui::PushOn(wait);
    ImGui::PushID("key");
    if (ImGui::Button(wait ? "Press the keys" : c ? keys::Name(c).c_str() : "No key", ImVec2(ui::Em() * 12.0f, 0.0f)) && src != 2) Listen(wait ? -1 : i);
    ImGui::PopID();
    ui::PopOn();
    if (src == 2) ui::Beside("this game only", ui::Soft());
    char h[200] = "";
    if (ui::g.full) snprintf(h, sizeof(h), src == 2 ? "Set in this game's BFIPresenter.ini (%s). Remove that line to use the key for all games."
                                                    : "Click the key, then press the new one. It changes in all games. For one game only, add %s=... to its BFIPresenter.ini.", keys::kDef[i].ini);
    if (ui::RowEnd(label, h, ch)) { keys::Set(i, keys::Default(i)); keyMsg.clear(); }
    if (wait && !keyMsg.empty()) ui::Warn("%s", keyMsg.c_str());
}

static void TabHelp(const Status &st, Settings &s)
{
    ui::Section("Learn");
    switch (ui::Buttons(kMain, { "Settings guide", "Video: BFI explained", "Tested games", "Support on Ko-fi" }))
    {
    case 0: Open("https://github.com/artzox/BFI-Presenter/blob/main/docs/settings-guide.md"); break;
    case 1: Open("https://youtu.be/BK8gqKJGqdE"); break;
    case 2: Open("https://github.com/artzox/BFI-Presenter/blob/main/docs/tested-games.md"); break;
    case 3: Open("https://ko-fi.com/artzox"); break;
    }
    ui::Line(kFull, "With CRT-Standalone: ENABLE_DECAY=0. For the strobe: a fixed 120 Hz, VRR off.");
    ui::EndSection();

    ui::Section("On-screen display");
    ui::Toggle("Show it", s.osd, kDef.osd, kMain, "Frame rate, lost frames, frame-time graph and load, over the game. ({osd})");
    {
        ui::Only a(s.osd != 0, "needs the on-screen display");
        ui::Choice("Position", s.osdCorner, kDef.osdCorner, kMain, { "Top left", "Top right", "Bottom left", "Bottom right", "Random" }, "Where the display sits. Random: one of the four corners, chosen again at each start, to protect an OLED screen.");
        ui::Toggle("Frame-time graph", s.osdGraph, kDef.osdGraph, kFull, "Shows the time of each frame as a line.");
        ui::Toggle("CPU / GPU load", s.osdLoads, kDef.osdLoads, kFull, "Shows how busy the processor and the graphics card are.");
        ui::Slider("Size", s.osdScale, 0.75f, 2.5f, kDef.osdScale, "%.2f", kFull, "The size of the display.");
        if (s.osd && ui::Buttons(kFull, { "Reset totals" }) == 0) Osd::ResetTotals(Now());
    }
    ui::EndSection();

    ui::Section("Report a problem");
    switch (ui::Buttons(kMain, { "Mark this moment", s.log ? "Stop timing log" : "Start timing log", cost::Running() ? "Stop cost test" : "Cost test", "Open log folder" }))
    {
    case 0: g_markAsk.store(true); break;
    case 1: s.log = s.log ? 0 : 1; break;
#ifndef BFI_VK
    case 2: cost::Ask(); break;
#else
    case 2: cost::asked = true; break;
#endif
    case 3: folderFail = !Open(Folder().c_str()); break;
    }
    if (folderFail) ui::Warn("The folder couldn't be opened: %s", Folder().c_str());
    if (cost::Running()) ui::Note("Cost test running: stand still in the game until the second sound.");
    else if (s.log) ui::Note("A timing log is being written.");
    else if (!ui::g.full) ui::Note("The cost test takes a few minutes: stand still in the game until the second sound.");
    {
        const int was = s.logAll;
        ui::Toggle("Log on every start", s.logAll, kDef.logAll, kMain, "Starts a new timing log each time the game starts, until you turn this off. Save it with Save.");
        if (s.logAll != was) s.log = s.logAll;
    }
    ui::Toggle("Flash hints", s.flashHints, kDef.flashHints, kFull, "Suggests one step at a time when flashes keep being missed.");
    ui::EndSection();

    ui::Section("Shortcut keys");
    ui::Line(kMain, "For all games. Click a key, then press the new one. Esc keeps the old one, Delete switches it off.");
    for (int i = 0; i < keys::Count; i++) KeyRow(i, i > keys::Mark);
    if (keys::listening.load() < 0 && !keyMsg.empty()) ui::Warn("%s", keyMsg.c_str());
    ui::EndSection();

    ui::Section("Details");
    {
#ifndef BFI_VK
        static const char *outs[] = { "SDR", "scRGB", "HDR10", "-", "SDR shown as HDR10" };
        const char *out = st.outType >= 0 && st.outType <= 4 ? outs[st.outType] : "-";
        if (st.managed)
        {
            ui::Line(kMain, "Display %.1f Hz, %s, %ux%u, %u buffers.", st.displayHz, out, st.width, st.height, st.buffers);
            ui::Line(kFull, "Game %.1f fps, frame age %.1f ms. Refreshes %.1f a second, late %d, shown twice %d.", st.gameFps, st.frameAgeMs, st.refreshHz, st.late, st.repeats);
            ui::Line(kFull, "Uneven strobe cycles %d a second (a frame repeated %d, skipped %d).", st.unevenRep + st.unevenSkip, st.unevenRep, st.unevenSkip);
            ui::Line(kFull, "Presenter %s, format %u, queue: %s.", st.running ? "running" : "stopped", st.format,
                     g_queuePriority == D3D12_COMMAND_QUEUE_PRIORITY_GLOBAL_REALTIME ? "global realtime" :
                     g_queuePriority == D3D12_COMMAND_QUEUE_PRIORITY_HIGH ? "high (realtime: Manager > GPU priority)" : "normal");
            if (st.gpuLoad >= 0.0)
                ui::Line(kFull, st.gpuGame >= 0.0 ? "Graphics card %.0f %%, the game %.0f %%." : "Graphics card %.0f %%.", st.gpuLoad, st.gpuGame);
            if (st.vramBudget > 0.0) ui::Line(kFull, "Video memory %.1f of %.1f GB, BFI Presenter %.0f MB.", st.vramUse / 1024.0, st.vramBudget / 1024.0, st.ownMB);
            ui::Line(kFull, "Game frames that waited for the presenter %d a second (should be 0), refreshes drawn once and reused %d.", st.slotWaits, st.reused);
            if (st.queued >= 0) ui::Line(kFull, "Presents queued %d, last present %.0f ms ago.", st.queued, g_lastPresentT.load() > 0.0 ? (Now() - g_lastPresentT.load()) * 1000.0 : -1.0);
        }
#else
        if (st.managed)
        {
            ui::Line(kMain, "Display %.1f Hz, %s, %ux%u, %u game images, %u buffers.", st.refreshHz, OutName(st.outType), st.width, st.height, st.images, st.realImages);
            ui::Line(kFull, "Game %.1f fps, frame age %.1f ms. Refreshes %.1f a second, late %d.", st.gameFps, st.frameAgeMs, st.refreshHz, st.late);
            ui::Line(kFull, "Uneven strobe cycles %d a second (a frame repeated %d, skipped %d).", st.unevenRep + st.unevenSkip, st.unevenRep, st.unevenSkip);
            ui::Line(kFull, "Presenter %s, format %d, queue: %s.", st.running ? "running" : "stopped", st.format, st.queueInfo[0] ? st.queueInfo : st.sharedQueue ? "shared with the game" : "its own");
            if (st.gpuLoad >= 0.0)
                ui::Line(kFull, st.gpuGame >= 0.0 ? "Graphics card %.0f %%, the game %.0f %%." : "Graphics card %.0f %%.", st.gpuLoad, st.gpuGame);
            if (st.vramBudget > 0.0) ui::Line(kFull, "Video memory %.1f of %.1f GB.", st.vramUse / 1024.0, st.vramBudget / 1024.0);
            ui::Line(kFull, "Game frames that waited for the presenter %d a second (should be 0), refreshes drawn once and reused %d.", st.slotWaits, st.reused);
        }
#endif
        else ui::Line(kMain, "%s", st.reason);
#ifndef BFI_VK
        if (g_fgSeen[0]) ui::Line(kFull, "Frame generation %s (loaded: %s).", st.fgActive ? "on" : "off", g_fgSeen);
        if (g_hooksSeen[0]) ui::Line(kFull, "Other programs hooked into the game: %s.", g_hooksSeen);
        if (g_scOwner[0]) ui::Line(kFull, "Swap chain by %s.", g_scOwner);
#endif
    }
    ui::EndSection();

    ui::Section("Settings file");
    ui::Toggle("Pick up changes to the ini", s.autoReload, kDef.autoReload, kFull, "Picks up changes saved in an editor while the game runs. Only what you changed in the file is taken.");
    switch (ui::Buttons(kFull, { "Reload ini", "Forget this game" }))
    {
    case 0: ReloadIni(s); break;
    case 1: g_learnForgetFile.store(true); g_learnForgetNow.store(true); break;
    }
    ui::Line(kFull, "Reload drops unsaved changes (Undo brings them back). Forget deletes what was found for this game: its cap, frame start and Edge dilation.");
    ui::EndSection();
}

// ================================================================ the window
static bool HasFile(const char *name) { return GetFileAttributesA((Folder() + "\\" + name).c_str()) != INVALID_FILE_ATTRIBUTES; }
static void Draw()
{
    Status st;
    Settings s;
#ifndef BFI_VK
    EnterCriticalSection(&g_cfgLock);
    st = g_status;
    s = g_shared;
    const UINT cfgGen = g_cfgGen.load();
    LeaveCriticalSection(&g_cfgLock);
#else
    uint32_t cfgGen;
    { std::lock_guard<std::mutex> l(g_cfgLock); st = g_status; s = g_shared; cfgGen = g_cfgGen.load(); }
#endif
    const Settings before = s;
    if (!ready)
    {
        // First time: Full where BFI Presenter was used before (its learned file is there), Simple for a new one
        ready = true;
        const int f = keys::UserInt("Window", "Full", -1);
        ui::g.full = f >= 0 ? f != 0 : HasFile("BFIPresenter_learned.ini");
        tab = std::max(0, std::min((int)Tabs - 1, keys::UserInt("Window", "Page", Picture)));
        ui::g.expand = keys::Expand;
    }
    if (ImGui::IsWindowAppearing()) { if (keys::listening.load() >= 0) Listen(-1); }
    if (!ImGui::IsAnyItemActive()) { snap = s; pushed = false; }
    ListenTick();
    const float em = ui::Em();

    // ---------------------------------------------------------------- title
    {
        const float pad = ImGui::GetStyle().FramePadding.x * 2.0f, right = ImGui::GetCursorPosX() + ui::Avail().x;
        const char *bfi = s.enabled ? "BFI on" : "BFI off";
        const float w = ui::TextW("Simple") + ui::TextW("Full") + ui::TextW("BFI off") + pad * 3.0f + em;
        ImGui::AlignTextToFramePadding();
        #ifndef BFI_VK
        ImGui::TextUnformatted("BFI Presenter " BFI_ADDON_VERSION);
#else
        ImGui::TextUnformatted("BFI Presenter " BFI_VERSION " Vulkan");
#endif
        ImGui::SameLine();
        if (right - w > ImGui::GetCursorPosX()) ImGui::SetCursorPosX(right - w); else ImGui::NewLine();
        for (int f = 0; f < 2; f++)
        {
            ui::PushOn((ui::g.full ? 1 : 0) == f);
            if (ImGui::Button(f ? "Full" : "Simple") && ui::g.full != (f != 0)) { ui::g.full = f != 0; keys::UserWriteInt("Window", "Full", f); }
            ui::PopOn();
            ImGui::SameLine(0.0f, f ? em * 0.9f : 2.0f);
        }
        ui::PushOn(s.enabled != 0);
        if (ImGui::Button(bfi, ImVec2(ui::TextW("BFI off") + pad, 0.0f))) s.enabled = s.enabled ? 0 : 1;
        ui::PopOn();
    }
    // ---------------------------------------------------------------- status: a fixed height, so the settings don't move
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImGui::GetStyle().Colors[ImGuiCol_FrameBg]);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(em * 0.7f, em * 0.5f));
    ImGui::BeginChild("##status", ImVec2(0.0f, ImGui::GetTextLineHeightWithSpacing() * 8.7f + em), ImGuiChildFlags_AlwaysUseWindowPadding, 0);
    StatusBox(st, s);
    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
    // ---------------------------------------------------------------- tabs
    {
        // 1.0.80 t11: larger, the whole width, in a colour of their own on a line in the colour of the one open (they looked like the
        // settings' own buttons and were missed)
        ImGui::Dummy(ImVec2(0.0f, em * 0.15f));
        ImGui::SetWindowFontScale(1.2f);
        const float w = ui::Avail().x, pad = ImGui::GetStyle().FramePadding.x * 2.0f + em * 0.5f, gap = 3.0f;
        float all = gap * (Tabs - 1);
        const char *name[Tabs];
        for (int i = 0; i < Tabs; i++) { name[i] = kTabs[i]; all += ui::TextW(kTabs[i]) + pad; }
        if (all > w) { all += ui::TextW("Missing frames") - ui::TextW(kTabs[Warp]); name[Warp] = "Missing frames"; }   // a narrow window: one row still
        const float more = all < w ? (w - all) / Tabs : 0.0f;    // (too narrow: they wrap as they are)
        float x = 0.0f;
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(ImGui::GetStyle().FramePadding.x, em * 0.4f));
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(ImGui::GetStyle().ItemSpacing.x, 0.0f));
        for (int i = 0; i < Tabs; i++)
        {
            float t = std::floor(ui::TextW(name[i]) + pad + more);
            if (i == Tabs - 1 && more > 0.0f) t = std::floor(w - x - gap);   // to the edge
            if (i && x + gap + t <= w + 1.0f) { ImGui::SameLine(0.0f, gap); x += gap + t; } else { if (i) ImGui::Dummy(ImVec2(0.0f, gap)); x = t; }
            const bool on = tab == i;
            ImGui::PushStyleColor(ImGuiCol_Button, on ? ui::kTabOn : ui::kTabOff);
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, on ? ui::kTabOn : ui::kOnHover);
            ImGui::PushStyleColor(ImGuiCol_ButtonActive, ui::kTabOn);
            ImGui::PushStyleColor(ImGuiCol_Text, on ? ui::kTabText : ui::kWhite);
            if (ImGui::Button(name[i], ImVec2(t, 0.0f))) Open(i);
            ui::PopOn();
        }
        ImGui::PushStyleColor(ImGuiCol_ChildBg, ui::kTabOn);
        ImGui::BeginChild("##tabline", ImVec2(0.0f, std::max(3.0f, em * 0.22f)), 0, 0);
        ImGui::EndChild();
        ImGui::PopStyleColor();
        ImGui::PopStyleVar(2);
        ImGui::SetWindowFontScale(1.0f);
        ImGui::Dummy(ImVec2(0.0f, 1.0f));
    }
    // ---------------------------------------------------------------- the tab's settings, the help area, the footer
    const float line = ImGui::GetTextLineHeightWithSpacing(), sp = ImGui::GetStyle().ItemSpacing.y;
    const float helpH = ui::g.full ? line * 4.0f + em * 0.8f : 0.0f, footH = ImGui::GetFrameHeight() + sp * 2.0f + 2.0f;
    const float room = ui::Avail().y - footH - (helpH > 0.0f ? helpH + sp : 0.0f);
    ImGui::PushID(tab);
    ImGui::BeginChild("##tab", ImVec2(0.0f, std::max(room, em * 10.0f)), 0, 0);
    switch (tab)
    {
    case Picture: TabPicture(st, s); break;
    case Pacing:  TabPacing(st, s); break;
    case Warp:    TabWarp(st, s); break;
    default:      TabHelp(st, s); break;
    }
    ImGui::Dummy(ImVec2(0.0f, em * 0.4f));
    ImGui::EndChild();
    ImGui::PopID();
    if (ui::g.full)
    {
        ImGui::PushStyleColor(ImGuiCol_ChildBg, ImGui::GetStyle().Colors[ImGuiCol_FrameBg]);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(em * 0.7f, em * 0.4f));
        ImGui::BeginChild("##help", ImVec2(0.0f, helpH), ImGuiChildFlags_AlwaysUseWindowPadding, 0);
        if (ui::g.helpHead.empty()) ui::Wrapped(ui::Soft(), "Point at a setting to see what it does.");
        else
        {
            ui::Wrapped(ui::kAccent, ui::g.helpHead.c_str());
            ui::Wrapped(ImGui::GetStyle().Colors[ImGuiCol_Text], ui::g.helpText.c_str());
        }
        ImGui::EndChild();
        ImGui::PopStyleVar();
        ImGui::PopStyleColor();
    }
    // ---------------------------------------------------------------- footer
    bool save = false, undoNow = false, reload = false;
    {
        const int n = Unsaved(s);
        const float pad = ImGui::GetStyle().FramePadding.x * 2.0f + em * 0.8f, right = ImGui::GetCursorPosX() + ui::Avail().x;
        const float wu = ui::TextW("Undo") + pad, ws = ui::TextW("Save") + pad;
        float wr = ui::TextW("Reload ini") + pad;
        const char *rl = "Reload ini";
        char b[64];
        if (n) snprintf(b, sizeof(b), "%d change%s not saved", n, n == 1 ? "" : "s"); else snprintf(b, sizeof(b), "All saved for this game");
        if (ui::TextW(b) + wr + wu + ws + 3.0f * sp > ui::Avail().x)           // a narrow window: shorter words
        {
            rl = "Reload"; wr = ui::TextW(rl) + pad;
            if (n) snprintf(b, sizeof(b), "%d not saved", n); else snprintf(b, sizeof(b), "Saved");
        }
        ImGui::AlignTextToFramePadding();
        ImGui::PushStyleColor(ImGuiCol_Text, n ? ui::kAmber : ui::Soft());
        ImGui::TextUnformatted(b);
        ImGui::PopStyleColor();
        ImGui::SameLine();
        ImGui::SetCursorPosX(std::max(ImGui::GetCursorPosX(), right - wr - wu - ws - 2.0f * sp));
        reload = ImGui::Button(rl, ImVec2(wr, 0.0f));
        if (ImGui::IsItemHovered()) { ui::g.at.clear(); ui::g.helpHead = "Reload ini"; ui::g.helpText = "Takes everything as BFIPresenter.ini has it and drops unsaved changes. Undo brings them back."; }
        ImGui::SameLine(0.0f, sp);
        ImGui::BeginDisabled(undo.empty());
        undoNow = ImGui::Button("Undo", ImVec2(wu, 0.0f));
        ImGui::EndDisabled();
        ImGui::SameLine(0.0f, sp);
        ui::PushOn(n > 0);
        save = ImGui::Button("Save", ImVec2(ws, 0.0f));
        ui::PopOn();
    }
    if (reload) ReloadIni(s);
    if (undoNow) UndoLast(s);
    if (memcmp(&s, &before, sizeof(Settings)) != 0)
    {
        if (!undoNow) Changed(s);
#ifndef BFI_VK
        EnterCriticalSection(&g_cfgLock);
        // the file was read meanwhile: its values stand, this frame's change in the window is dropped
        if (cfgGen == g_cfgGen.load()) g_shared = s; else s = g_shared;
        LeaveCriticalSection(&g_cfgLock);
        g_gameCap.store(s.gameCap);
        g_capPer.store(CapPeriod(s.gameCap, s.frames, s.capDivisor));
        if (!s.autoAhead) g_maxAhead.store(s.maxAhead);
        g_virtualStats.store(s.virtualStats);
#else
        std::lock_guard<std::mutex> l(g_cfgLock);
        // the file was read meanwhile: its values stand, this frame's change in the window is dropped
        if (cfgGen == g_cfgGen.load()) g_shared = s; else s = g_shared;
#endif
    }
    if (save) SaveSettings(s);
}
}   // namespace window

static void draw_overlay(reshade::api::effect_runtime *) { window::Draw(); }
