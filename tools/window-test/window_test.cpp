// The settings window (dx/bfi_window.h) in the whole add-on, drawn and clicked without a game. See run.sh.
#include "../../dx/bfi_presenter.cpp"
void Init(const char *font, float px);
void Frame(int w, int h, float mx, float my, bool down, float wheel, void (*draw)());
void Key(int k, bool d);
void Save(const char *path, int w, int h);
static int W = 700, H = 1000, bad = 0, checks = 0;
static float MX = -10, MY = -10;
static void Draw() { draw_overlay(nullptr); }
static void Run(int n = 3, bool down = false, float wheel = 0) { for (int i = 0; i < n; i++) Frame(W, H, MX, MY, down, i ? 0 : wheel, Draw); }
#define CHECK(c) do { checks++; if (!(c)) { bad++; printf("FAILED line %d: %s\n", __LINE__, #c); } } while (0)
// Text places: the test wraps the table's Button and TextUnformatted to note where each one is drawn
struct Hit { std::string t; float x, y; };
static std::vector<Hit> hits;
static bool (*realButton)(const char *, const ImVec2 &);
static bool (*realSmall)(const char *);
static void (*realText)(const char *, const char *);
static bool (*realSF)(const char *, float *, float, float, const char *, ImGuiSliderFlags);
static std::string rowName;
static bool NoteButton(const char *l, const ImVec2 &s) { const ImVec2 p = ui::ScreenPos(); hits.push_back({ rowName + "|" + l, p.x + 8, p.y + 8 }); return realButton(l, s); }
static bool NoteSmall(const char *l) { const ImVec2 p = ui::ScreenPos(); hits.push_back({ rowName + "|" + l, p.x + 8, p.y + 5 }); return realSmall(l); }
static void NoteText(const char *a, const char *b) { rowName = b ? std::string(a, b) : std::string(a); const ImVec2 p = ui::ScreenPos(); hits.push_back({ std::string("text|") + rowName, p.x + 5, p.y + 6 }); realText(a, b); }
static bool NoteSF(const char *l, float *v, float a, float b, const char *f, ImGuiSliderFlags g) { const ImVec2 p = ui::ScreenPos(); hits.push_back({ rowName + "|slider", p.x + 20, p.y + 8 }); return realSF(l, v, a, b, f, g); }
static bool Find(const std::string &t, float &x, float &y) { hits.clear(); Run(1); for (auto &h : hits) if (h.t == t || (t[0] == '|' && h.t.size() > t.size() && h.t.compare(h.t.size() - t.size(), t.size(), t) == 0)) { x = h.x; y = h.y; return true; } return false; }
static bool Shows(const std::string &t) { float x, y; return Find(t, x, y); }
static bool ShowsPart(const std::string &t) { hits.clear(); Run(1); for (auto &h : hits) if (h.t.find(t) != std::string::npos) return true; return false; }
// A row with its control (Full shows the ones that don't apply as grey text with the reason)
static bool Live(const std::string &row) { hits.clear(); Run(1); for (auto &h : hits) if (h.t.compare(0, row.size() + 1, row + "|") == 0) return true; return false; }
static bool Grey(const std::string &row, const std::string &why)
{
    hits.clear(); Run(1);
    for (size_t i = 0; i + 1 < hits.size(); i++) if (hits[i].t == "text|" + row && hits[i + 1].t.find("text|" + why) == 0) return true;
    return false;
}
static bool Click(const std::string &t)
{
    float x, y;
    if (!Find(t, x, y)) { printf("not there: %s\n", t.c_str()); bad++; return false; }
    MX = x; MY = y; Run(2); Run(2, true); Run(2); return true;
}
static void Shot(const char *n) { Run(3); std::string p = std::string("out/") + n + ".ppm"; Save(p.c_str(), W, H); }
static void Good()
{
    Status &t = g_status;
    t = Status();
    t.managed = 1; t.running = 1; t.refreshHz = 120; t.displayHz = 120; t.gameFps = 45; t.gpuLoad = 86; t.gpuGame = 78; t.relFlashMs = 47; t.outType = 2; t.width = 3840; t.height = 2160;
    t.buffers = 3; t.presBufs = 3; t.autoFps = 45; t.rfxGameUses = 1; t.warpOn = 2; t.warpCycles = 60; t.warpAvg = 0.42; t.warpRate = 0.75; t.warpGameState = 1; t.warpSrc = 1; t.warpGameVia = 1;
    t.vramUse = 11800; t.vramBudget = 12800; t.ownMB = 420; t.warpHud = 1; t.queued = 1; t.format = 24;
    snprintf(t.reason, sizeof(t.reason), "Managing the swap chain (3 buffers, 3840x2160).");
}
// ReShade's log
extern "C" __declspec(dllexport) void ReShadeLogMessage(HMODULE, int, const char *m) { (void)m; }
int main(int argc, char **argv)
{
    reshade::internal::get_reshade_module_handle(GetModuleHandleA(nullptr));
    InitializeCriticalSection(&g_cfgLock);
    { LARGE_INTEGER f; QueryPerformanceFrequency(&f); g_qpcFreq = (double)f.QuadPart; }
    char dir[MAX_PATH]; GetCurrentDirectoryA(MAX_PATH, dir);
    SetEnvironmentVariableA("LOCALAPPDATA", dir);
    snprintf(g_iniPath, sizeof(g_iniPath), "%s\\game\\BFIPresenter.ini", dir);
    snprintf(g_logPath, sizeof(g_logPath), "%s\\game\\BFIPresenter_log.csv", dir);
    const float px = argc > 2 ? (float)atof(argv[2]) : 14.0f;
    Init(argv[1], px);
    W = (int)(W * px / 14); H = (int)(H * px / 14);
    auto *T = const_cast<imgui_function_table *>(imgui_function_table_instance());
    realButton = T->Button; T->Button = NoteButton; realSmall = T->SmallButton; T->SmallButton = NoteSmall; realText = T->TextUnformatted; T->TextUnformatted = NoteText; realSF = T->SliderFloat; T->SliderFloat = NoteSF;
    LoadShared();
    // ---- the defaults: a new ini gives the same settings as the structure
    {
        Settings d;
        const auto a = SettingsKeys(d), b = SettingsKeys(g_shared);
        for (size_t i = 0; i < a.size(); i++) if (a[i].second != b[i].second) printf("default differs: %s %s / %s\n", a[i].first.c_str(), a[i].second.c_str(), b[i].second.c_str());
        CHECK(std::fabs(g_shared.gain - 0.8f) < 1e-4f);
    }
    Run(3);
    CHECK(!ui::g.full);                                     // a new install starts in Simple
    Shot("a_waiting");
    Good();
    g_shared.gameCap = 6; g_shared.capFpsAuto = 1; g_shared.capFps = 60; g_shared.frameWarp = 1; g_shared.warpEven = 1; g_shared.fillAuto = 0; g_shared.hudAuto = 0; g_shared.hudCapture = 1;
    Sleep(1600); Run(3);
    Shot("b_simple");
    const char *tabs[] = { "Picture", "Frame pacing", "Fill missing frames", "Help" };
    for (int full = 0; full < 2; full++)
    {
        Click(full ? "|Full" : "|Simple");
        CHECK(ui::g.full == (full != 0));
        H = (int)((full ? 1500 : 1350) * px / 14);
        for (int i = 0; i < 4; i++) { Click(std::string("|") + tabs[i]); CHECK(window::tab == i); MX = MY = -10; char n[32]; snprintf(n, sizeof(n), "%d%d_%s", full, i, tabs[i]); Shot(n); }
    }
    CHECK(keys::UserInt("Window", "Full", -1) == 1 && keys::UserInt("Window", "Page", -1) == 3);
    H = (int)(1500 * px / 14);
    // ---- saving, undo, reset
    Click("|Save"); Sleep(600); Run(3);
    CHECK(Shows("text|All saved for this game"));
    CHECK((int)GetPrivateProfileIntA("BFI", "FrameWarpEvenPacing", 0, g_iniPath) == 1);
    Click("|Fill missing frames");
    Click("Which flashes|Only missing"); CHECK(g_shared.warpEven == 0); Sleep(600); Run(2); CHECK(Shows("text|1 change not saved"));
    Click("Which flashes|Even pacing"); CHECK(g_shared.warpEven == 1);
    Click("|Undo"); CHECK(g_shared.warpEven == 0);
    Click("|Reload ini"); CHECK(g_shared.warpEven == 1); Shot("reload"); Click("|Undo"); CHECK(g_shared.warpEven == 0);   // the file as it is, and back
    g_shared.osd = 1;                                        // a shortcut used meanwhile stays
    Click("|Undo"); CHECK(g_shared.warpEven == 1 && g_shared.osd == 1); g_shared.osd = 0;
    // the caps and what they stand for
    const struct { const char *n; int cap, au; } caps[] = { { "Fixed", 6, 0 }, { "Refresh rate", 1, 0 }, { "Off", 0, 0 }, { "One per cycle", 4, 0 }, { "Half", 2, 0 }, { "Quarter", 3, 0 }, { "Custom", 5, 0 }, { "Automatic", 6, 1 } };
    Click("|Frame pacing");
    for (auto &c : caps) { Click(std::string("Game frame cap|") + c.n); CHECK(g_shared.gameCap == c.cap && (c.cap != 6 || g_shared.capFpsAuto == c.au)); CHECK(g_gameCap.load() == c.cap); }
    g_shared.gameCap = 1; g_shared.capFps = 45; g_shared.capFpsAuto = 0; Click("Game frame cap|Automatic"); CHECK(g_shared.capFps == 60.0f);
    // filling
    Click("|Fill missing frames");
    Click("Fill them with|Interpolation"); CHECK(g_shared.frameWarp == 1 && g_shared.warpInterp == 3);
    Click("Which flashes|Only missing"); CHECK(g_shared.warpInterp == 1);
    Click("Which flashes|Even pacing"); CHECK(g_shared.warpInterp == 2);
    Click("Which flashes|Automatic"); CHECK(g_shared.warpInterp == 3);
    Click("Fill them with|Automatic"); CHECK(g_shared.frameWarp == 1 && g_shared.fillAuto == 1);
    { Settings e = g_shared; e.warpInterp = 3; afill::state = 0; afill::Apply(e); CHECK(e.frameWarp == 0); e = g_shared; afill::state = 2; afill::Apply(e); CHECK(e.frameWarp == 1 && e.warpHalf == 1 && e.warpInterp == 0 && e.warpEven == 0); afill::state = 0; }
    Click("Fill them with|Interpolation"); CHECK(g_shared.fillAuto == 0 && g_shared.warpInterp == 3);
    Click("Fill them with|Repeat"); CHECK(g_shared.frameWarp == 0);
    Click("Fill them with|Halfway"); CHECK(g_shared.frameWarp == 1 && g_shared.warpInterp == 0 && g_shared.warpHalf == 1);
    Click("Fill them with|Frame warp"); CHECK(g_shared.frameWarp == 1 && g_shared.warpInterp == 0 && g_shared.warpHalf == 0);
    Click("|Frame pacing");
    Click("Frame pacing|Smooth"); CHECK(g_shared.pacingMode == 0);
    Click("Frame pacing|Lowest latency"); CHECK(g_shared.pacingMode == 1);
    // the status box's lines open the tab they are about
    Click("|Picture"); { hits.clear(); Run(1); bool a = false, b = false; std::string la, lb; for (auto &h : hits) { if (h.t.find("###topacing") != std::string::npos) { a = true; la = h.t; } if (h.t.find("###towarp") != std::string::npos) { b = true; lb = h.t; } }
      CHECK(a && b); Click(la); CHECK(window::tab == window::Pacing); Click(lb); CHECK(window::tab == window::Warp); }
    // picture
    Click("|Picture");
    CHECK(Grey("Roll-off knee", "only with the BFI method")); Click("Method|BFI"); CHECK(g_shared.method == 0); CHECK(Live("Roll-off knee")); Click("Method|Variable MPRT"); CHECK(g_shared.method == 1);
    Click("Output|HDR10"); CHECK(g_shared.output == 2); CHECK(Grey("SDR white", "only with Output: Auto")); Click("Output|Auto"); CHECK(g_shared.output == -1);
    // Full: what doesn't apply is there, greyed out with the reason; clicking it does nothing
    const Settings beforeGrey = g_shared;
    Click("|Frame pacing"); Click("Game frame cap|Refresh rate"); CHECK(Live("Later release")); CHECK(Grey("Just-in-time release", "only with Half")); CHECK(Grey("Max frames ahead", "set by Automatic"));
    Click("Game frame cap|Half"); CHECK(Live("Just-in-time release")); CHECK(Grey("Later release", "only at the Refresh rate cap"));
    Click("text|Later release"); CHECK(g_shared.laterRelease == 0);
    Click("|Fill missing frames"); { H = H * 13 / 10; Click("Fill them with|Repeat"); Shot("full_repeat"); CHECK(Grey("Edge dilation", "not with Repeat")); CHECK(Grey("Keep the HUD still", "not with Repeat")); CHECK(Grey("Which flashes", "not with Repeat"));
      Click("Fill them with|Automatic"); Shot("full_auto"); CHECK(Live("Edge dilation")); CHECK(Grey("Which flashes", "chosen by Automatic")); CHECK(Live("Draw from both frames")); H = H * 10 / 13; EnterCriticalSection(&g_cfgLock); g_shared = beforeGrey; LeaveCriticalSection(&g_cfgLock); Run(2); }
    // motion vectors, self-tune, the HUD
    Click("|Fill missing frames");
    Click("Game's motion vectors|Off"); CHECK(g_shared.warpGame == 0); CHECK(Grey("Keep the HUD still", "needs the game's motion vectors"));
    Click("Game's motion vectors|Always"); CHECK(g_shared.warpGame == 1 && g_shared.warpGameFg == 1);
    Click("Game's motion vectors|Without FG"); CHECK(g_shared.warpGame == 1 && g_shared.warpGameFg == 0);
    Click("Self-tune dilation|Adjust"); CHECK(g_shared.warpTune == 2); CHECK(Live("Prefer less dilation")); Click("Self-tune dilation|Off");
    Click("Less on slow edges|Off##sw"); CHECK(g_shared.warpDilAuto == 1); CHECK(ShowsPart("text|Edge dilation, at most")); Click("Less on slow edges|On##sw");
    // the HUD: Off, Automatic, By hand
    Click("Keep the HUD still|Off"); CHECK(g_shared.warpGameHud == 0 && g_shared.hudAuto == 0);
    Click("Keep the HUD still|Automatic"); CHECK(g_shared.warpGameHud == 1 && g_shared.hudAuto == 1); CHECK(ShowsPart("Show what is held still") && Grey("Look for it in the picture", "only with Keep the HUD still: By hand")); CHECK(!ShowsPart("Try it again"));
    hauto::off = true; Run(2); CHECK(ShowsPart("Try it again")); Shot("hud_auto_off"); Click("|Try it again"); CHECK(hauto::forget.load()); hauto::off = false; hauto::forget = false; Run(2);
    Click("Keep the HUD still|By hand"); CHECK(g_shared.warpGameHud == 1 && g_shared.hudAuto == 0);
    // the defaults tried: the own settings stay in the file and come back
    {
        g_shared.warpHalf = 0; g_shared.warpInterp = 1; g_shared.frameWarp = 1; g_shared.fillAuto = 0; g_shared.warpEven = 0; Run(2); if (Shows("|Save")) Click("|Save"); Sleep(600); Run(3);
        const int gain = (int)(g_shared.gain * 100);
        Click("Try the default settings|Off##sw"); Run(3); CHECK(g_tryDef); CHECK(g_shared.fillAuto == 1 && g_shared.hudAuto == 1 && g_shared.frameWarp == 1 && g_shared.warpInterp == 0); CHECK((int)(g_shared.gain * 100) == gain);
        Sleep(600); Run(3); CHECK(Shows("text|All saved for this game")); Shot("try_defaults");
        g_shared.warpEven = 1; g_shared.hudAuto = 0; Sleep(600); Run(3); CHECK(Shows("text|All saved for this game")); SaveSettings(g_shared);
        CHECK((int)GetPrivateProfileIntA("BFI", "FrameWarpInterpolate", -1, g_iniPath) == 1 && (int)GetPrivateProfileIntA("BFI", "FrameWarpFillAuto", -1, g_iniPath) == 0);
        Click("Try the default settings|On##sw"); Run(3); CHECK(!g_tryDef); CHECK(g_shared.fillAuto == 0 && g_shared.warpInterp == 1 && g_shared.warpEven == 0 && g_shared.hudAuto == 0);
        g_shared.warpInterp = 0; Run(2);
    }
    CHECK(!ShowsPart("HUD curve")); Click("|+ Adjust the HUD"); CHECK(ShowsPart("HUD curve"));
    CHECK(Now() - g_hudAdjT.load() > 1.0);
    { float x, y; CHECK(Find("HUD curve|slider", x, y)); MX = x + 60; MY = y; Run(2); Run(3, true); CHECK(Now() - g_hudAdjT.load() < 0.3); CHECK(g_shared.hudCurve != 0.0f); MX += 40; Run(2, true); const float v = g_shared.hudCurve;
      Shot("z_drag"); Run(3); CHECK(g_shared.hudCurve == v); Click("|Undo"); CHECK(g_shared.hudCurve == 0.0f); }
    // the help area
    { float x, y; CHECK(Find("text|Furthest ahead", x, y)); MX = x; MY = y; Run(3); CHECK(ui::g.helpHead == "Furthest ahead" && !ui::g.helpText.empty()); Shot("z_help"); }
    // ---- shortcut keys
    Click("|Help");
    auto press = [&](std::initializer_list<int> ks) { for (int k : ks) Key(k, true); Run(3); for (int k : ks) Key(k, false); Run(3); };
    Click("Frame warp on or off|Ctrl+Shift+W"); CHECK(keys::listening.load() == keys::Warp); CHECK(!keys::Pressed(keys::Bfi));
    press({ ImGuiMod_Ctrl, ImGuiMod_Shift, ImGuiKey_B }); CHECK(keys::listening.load() == keys::Warp && window::keyMsg.find("already used") != std::string::npos); Shot("z_clash");
    press({ ImGuiKey_X }); CHECK(keys::listening.load() == keys::Warp);
    press({ ImGuiKey_F9 }); CHECK(keys::listening.load() < 0 && keys::combo[keys::Warp].load() == VK_F9);
    { char b[64]; CHECK(keys::UserText("Keys", "KeyFrameWarp", b, 64) && !strcmp(b, "F9")); }
    Click("Split screen|Ctrl+Shift+C"); press({ ImGuiKey_Escape }); CHECK(keys::listening.load() < 0 && keys::combo[keys::Split].load() == keys::Default(keys::Split));
    Click("Split screen|Ctrl+Shift+C"); press({ ImGuiKey_Delete }); CHECK(keys::combo[keys::Split].load() == 0);
    WritePrivateProfileStringA("BFI", "KeyOsd", "Alt+Num5", g_iniPath); LoadShared();
    CHECK(keys::combo[keys::OsdShow].load() == (keys::kAlt | VK_NUMPAD5) && keys::from[keys::OsdShow].load() == 2);
    CHECK(keys::combo[keys::Warp].load() == VK_F9 && keys::combo[keys::Split].load() == 0); Shot("z_keys");
    CHECK(keys::Expand("a {warp} b {split}") == "a F9 b no key set");
    WritePrivateProfileStringA("BFI", "KeyOsd", nullptr, g_iniPath); LoadShared(); CHECK(keys::combo[keys::OsdShow].load() == keys::Default(keys::OsdShow));
    CHECK(keys::Parse("ctrl + shift + f12") == (keys::kCtrl | keys::kShift | VK_F12) && keys::Parse("bla") < 0 && keys::Parse("none") == 0 && keys::Parse("Ctrl") < 0);
    // ---- the log: this session, every start
    CHECK(g_shared.log == 0); Click("|Start timing log"); CHECK(g_shared.log == 1 && g_shared.logAll == 0); Click("|Stop timing log"); CHECK(g_shared.log == 0);
    Click("Log on every start|Off##sw"); CHECK(g_shared.log == 1 && g_shared.logAll == 1); Click("|Save"); CHECK(GetPrivateProfileIntA("BFI", "Log", 0, g_iniPath) == 1);
    LoadShared(); CHECK(g_shared.log == 1); Click("Log on every start|On##sw"); CHECK(g_shared.log == 0); Click("|Save");
    Click("|Mark this moment"); CHECK(g_markAsk.load());
    { hits.clear(); Click("|Fill missing frames"); hits.clear(); Run(1); for (auto &h : hits) if (h.t.compare(0, 5, "text|") == 0) CHECK(h.t.find("##") == std::string::npos); }
    // ---- the status box in trouble
    Click("|Frame pacing"); Click("|Simple"); H = (int)(1000 * px / 14);
    auto state = [&](const char *n, const char *key) { Sleep(1600); Run(3); Sleep(1600); Run(3); CHECK(ShowsPart(key)); MX = MY = -10; Shot(n); };
    Good(); g_status.gpuLoad = 99; g_status.gameFps = 28; g_status.autoFps = 30; state("s1_card", "the graphics card is full");
    Good(); g_shared.capFpsAuto = 0; g_shared.capFps = 48; g_status.autoFps = 0; g_status.gameFps = 41; g_status.gpuLoad = 71; state("s2_game", "Uneven: the game makes 41 of 48 fps");
    Click("|Let it choose: Automatic"); CHECK(g_shared.capFpsAuto == 1);
    Good(); g_status.limitSuspect = true; state("s3_limit", "something limits the presenter");
    Good(); g_status.flashHint = 1; g_status.gpuStalls = 4; g_status.gpuWaitMax = 14; state("s4_flash", "refreshes keep being missed"); Click("|Use 4 presenter buffers"); CHECK(g_shared.presBuffers == 4);
    Good(); g_shared.frameWarp = 0; state("s5_fill", "repeat the last frame"); Click("|Use Even pacing"); CHECK(g_shared.frameWarp == 1 && g_shared.warpEven == 1);
    Good(); g_status.vramOver = true; g_status.vramUse = 13400; state("s6_vram", "video memory is full");
    Good(); g_shared.gameCap = 1; g_shared.warpInterp = 0; g_shared.warpEven = 1; g_shared.warpEvenPause = 1; evp::paused = true; evp::state = 2; g_status.gpuLoad = 98; state("s8_evenpause", "Even pacing is paused");
    CHECK(ShowsPart("Lower the game's settings")); Click("|Keep it on anyway"); CHECK(g_shared.warpEvenPause == 0); g_shared.warpEvenPause = 1; Click("|Turn it off"); CHECK(g_shared.warpEven == 0); evp::Stop(); g_shared.gameCap = 6;
    Good(); lpause::hold = lpause::noRoom = true; lpause::missing = 460; lpause::spare = 320; g_status.vramOver = true; state("s9_noroom", "no room in the video memory"); CHECK(ShowsPart("needs 460 MB and 320 MB")); Click("|Use it anyway"); CHECK(lpause::force.load()); lpause::force = false; g_shared.frameWarp = 1; Click("|Turn frame warp off"); CHECK(g_shared.frameWarp == 0); g_shared.frameWarp = 1; lpause::Stop();
    Good(); g_shared.frameWarp = 1; g_shared.warpGame = 1; g_shared.warpLoadPause = 1; lpause::hold = lpause::noRoom = true; Click("|Fill missing frames"); Shot("s10_lowmem"); CHECK(ShowsPart("Ignore low video memory")); CHECK(ShowsPart("fraction of its frame rate")); lpause::Stop(); g_shared.warpLoadPause = 0; Shot("s10_lowmem_on"); CHECK(ShowsPart("Not waiting for video memory")); g_shared.warpLoadPause = 1;
    Good(); g_shared.enabled = 0; state("s7_off", "BFI is off"); g_shared.enabled = 1;
    // ---- the on-screen display: which way of filling is in use (1.0.80 t56)
    {
        struct Case { int fillAuto, on, half; double fps; };
        static const Case k[6] = { { 0, 0, 0, 60 }, { 1, 2, 0, 54 }, { 2, 2, 2, 45 }, { -1, 2, 2, 45 }, { -1, 2, 1, 59 }, { -1, 2, 0, 45 } };
        static OsdData d; static int n;
        const int w0 = W, h0 = H; W = 520; H = 200;
        for (n = 0; n < 6; n++)
        {
            d = OsdData(); d.gameFps = k[n].fps; d.refreshHz = 120; d.fillAuto = k[n].fillAuto; d.warpOn = k[n].on; d.half = k[n].half; d.warped = (int)(60 - k[n].fps); d.warpAhead = 0.4; d.warpSrc = d.warpOn ? 1 : -1; d.warpVia = 1; d.gpuLoad = 80;
            for (int i = 0; i < 4; i++) Frame(W, H, 0, 0, false, 0, [] { Osd::Draw(d, 0, false, false, 1.0f); });
            char f[64]; snprintf(f, sizeof(f), "out/osd_%d.ppm", n); Save(f, W, H);
        }
        // ReShade's own display, upper right: found where it is, only while its settings show it
        W = 1280; H = 720;
        static int show; static double clock = 100.0;
        for (show = 0; show < 3; show++)
        {
            clock += 5.0; Osd::rsT = 0.0;
            for (int i = 0; i < 4; i++) Frame(W, H, 0, 0, false, 0, []
            {
                ImGui::SetNextWindowPos(ImVec2(1280 - 5, 5), ImGuiCond_Always, ImVec2(1.0f, 0.0f));
                if (ImGui::Begin("OSD", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_AlwaysAutoResize)) { ImGui::Text("12:34"); ImGui::Text("a line that is wider: 60 fps"); }
                ImGui::End();
                Osd::NoteReShade(clock, [](const char *k) { return !strcmp(k, "ShowFPS") ? show : 0; });
            });
            CHECK((Osd::rsT.load() == clock) == (show == 1));
            if (show == 1) { printf("ReShade's display found at %.0f,%.0f to %.0f,%.0f\n", Osd::rsRect[0], Osd::rsRect[1], Osd::rsRect[2], Osd::rsRect[3]); CHECK(std::fabs(Osd::rsRect[2] - 1279) < 1.5f && std::fabs(Osd::rsRect[1] - 1) < 1.5f && Osd::rsRect[0] > 900 && Osd::rsRect[0] < 1100 && Osd::rsRect[3] > 40 && Osd::rsRect[3] < 80); }
        }
        // Random: every corner comes up, about as often
        int seen[4] = {}; for (unsigned long long i = 0; i < 4000; i++) seen[Osd::CornerOf(i * 7919)]++;
        CHECK(std::min({ seen[0], seen[1], seen[2], seen[3] }) > 850);
        W = 1280; H = 720; for (int i = 0; i < 4; i++) Frame(W, H, 0, 0, false, 0, [] { Osd::Draw(d, 4, false, false, 1.0f); });
        CHECK((Osd::drawnRect[0] < 20 || Osd::drawnRect[2] > 1260) && (Osd::drawnRect[1] < 20 || Osd::drawnRect[3] > 700));
        W = w0; H = h0; Run(2);
    }
    // ---- a narrow window
    W = (int)(430 * px / 14); Click("|Full"); Click("|Missing frames"); Shot("n_narrow");
    printf("%d checks, %d failed\n", checks, bad);
    return bad;
}
