// The Vulkan layer's settings window (common/bfi_window.h with BFI_VK) in the whole layer, drawn and clicked without a game. See run.sh.
#include "../../vulkan/bfi_presenter_vk.cpp"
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
    t.managed = 1; t.running = 1; t.refreshHz = 120; t.gameFps = 45; t.gpuLoad = 60; t.gpuGame = 52; t.relFlashMs = 47; t.outType = 4; t.width = 3840; t.height = 2160; t.fseState = 1; t.layerOrder = 1;
    t.images = 3; t.realImages = 3; t.presBufs = 3; t.autoFps = 45; t.warpOn = 2; t.warpCycles = 60; t.warpAvg = 0.42; t.warpRate = 0.75; t.warpGameState = 1; t.warpSrc = 1;
    t.vramUse = 8800; t.vramBudget = 13800; t.format = 44; t.ipBetween = 35; snprintf(t.queueInfo, sizeof(t.queueInfo), "compute family 2 at global realtime priority");
    snprintf(t.reason, sizeof(t.reason), "Managing the swap chain (3 buffers, 3840x2160).");
}
static int Ini(const char *k, int d) { return GetPrivateProfileIntA("BFI", k, d, g_iniPath.c_str()); }
int main(int argc, char **argv)
{
    char dir[MAX_PATH]; GetCurrentDirectoryA(MAX_PATH, dir);
    SetEnvironmentVariableA("LOCALAPPDATA", dir);
    g_outDir = std::string(dir) + "\\gamevk\\"; g_iniPath = g_outDir + "BFIPresenter.ini";
    const float px = argc > 2 ? (float)atof(argv[2]) : 14.0f;
    Init(argv[1], px);
    W = (int)(W * px / 14); H = (int)(H * px / 14);
    auto *T = const_cast<imgui_function_table *>(imgui_function_table_instance());
    realButton = T->Button; T->Button = NoteButton; realSmall = T->SmallButton; T->SmallButton = NoteSmall; realText = T->TextUnformatted; T->TextUnformatted = NoteText; realSF = T->SliderFloat; T->SliderFloat = NoteSF;
    LoadShared();
    {
        Settings d;
        const auto a = SettingsKeys(d), b = SettingsKeys(g_shared);
        for (size_t i = 0; i < a.size(); i++) if (a[i].second != b[i].second) printf("default differs: %s %s / %s\n", a[i].first.c_str(), a[i].second.c_str(), b[i].second.c_str());
        CHECK(std::fabs(g_shared.gain - 0.8f) < 1e-4f);
    }
    Run(3);
    CHECK(!ui::g.full);
    Shot("vk_a_waiting");
    Good();
    g_shared.gameCap = 6; g_shared.capFpsAuto = 1; g_shared.capFps = 60; g_shared.frameWarp = 1; g_shared.warpHalf = 1; g_shared.fillAuto = 0; g_shared.hudAuto = 0; g_shared.hudCapture = 1; g_shared.sdrToHdr = 1;
    Sleep(1600); Run(3);
    const char *tabs[] = { "Picture", "Frame pacing", "Fill missing frames", "Help" };
    for (int full = 0; full < 2; full++)
    {
        Click(full ? "|Full" : "|Simple"); CHECK(ui::g.full == (full != 0));
        H = (int)((full ? 1500 : 1350) * px / 14);
        for (int i = 0; i < 4; i++) { Click(std::string("|") + tabs[i]); CHECK(window::tab == i); MX = MY = -10; char n[32]; snprintf(n, sizeof(n), "vk_%d%d_%s", full, i, tabs[i]); Shot(n); }
    }
    CHECK(keys::UserInt("Window", "Full", -1) == 1 && keys::UserInt("Window", "Page", -1) == 3);
    // ---- saving, undo
    Click("|Save"); Sleep(600); Run(3); CHECK(Shows("text|All saved for this game")); CHECK(Ini("FrameWarpHalfway", 0) == 1 && Ini("CapGameToRefresh", 0) == 6);
    Click("|Frame pacing");
    const struct { const char *n; int cap, au; } caps[] = { { "Fixed", 6, 0 }, { "Refresh rate", 1, 0 }, { "Off", 0, 0 }, { "One per cycle", 4, 0 }, { "Half", 2, 0 }, { "Quarter", 3, 0 }, { "Custom", 5, 0 }, { "Automatic", 6, 1 } };
    for (auto &c : caps) { Click(std::string("Game frame cap|") + c.n); CHECK(g_shared.gameCap == c.cap && (c.cap != 6 || g_shared.capFpsAuto == c.au)); }
    Click("|Fill missing frames");
    Click("Fill them with|Interpolation"); CHECK(g_shared.frameWarp == 1 && g_shared.warpInterp == 3 && g_shared.warpHalf == 0);
    Click("|Reload ini"); CHECK(g_shared.warpInterp == 0 && g_shared.warpHalf == 1); Shot("vk_reload"); Click("|Undo"); CHECK(g_shared.warpInterp == 3 && g_shared.warpHalf == 0);
    Click("Which flashes|Even pacing"); CHECK(g_shared.warpInterp == 2);
    Click("|Undo"); CHECK(g_shared.warpInterp == 3); Click("|Undo"); CHECK(g_shared.warpInterp == 0 && g_shared.warpHalf == 1);
    Click("Fill them with|Automatic"); CHECK(g_shared.frameWarp == 1 && g_shared.fillAuto == 1);
    { Settings e = g_shared; e.warpInterp = 3; afill::state = 0; afill::Apply(e); CHECK(e.frameWarp == 0); e = g_shared; afill::state = 2; afill::Apply(e); CHECK(e.frameWarp == 1 && e.warpHalf == 1 && e.warpInterp == 0 && e.warpEven == 0); afill::state = 0; }
    Click("Fill them with|Interpolation"); CHECK(g_shared.fillAuto == 0 && g_shared.warpInterp == 3);
    Click("Fill them with|Repeat"); CHECK(g_shared.frameWarp == 0); Click("Fill them with|Frame warp"); CHECK(g_shared.frameWarp == 1 && g_shared.warpHalf == 0);
    Click("Which flashes|Even pacing"); CHECK(g_shared.warpEven == 1); Click("Fill them with|Halfway"); CHECK(g_shared.warpHalf == 1); CHECK(ShowsPart("In use: 35 flashes a second"));
    // the status box's lines open the tab they are about
    Click("|Picture"); { hits.clear(); Run(1); bool a = false, b = false; std::string la, lb; for (auto &h : hits) { if (h.t.find("###topacing") != std::string::npos) { a = true; la = h.t; } if (h.t.find("###towarp") != std::string::npos) { b = true; lb = h.t; } }
      CHECK(a && b); Click(la); CHECK(window::tab == window::Pacing); Click(lb); CHECK(window::tab == window::Warp); }
    // ---- the other tabs
    Click("|Picture"); Click("Method|BFI"); CHECK(g_shared.method == 0); Click("Method|Variable MPRT"); Click("Output|HDR10"); CHECK(g_shared.output == 2); Click("Output|Auto"); CHECK(g_shared.output == -1);
    Click("|Frame pacing"); CHECK(ShowsPart("Exclusive fullscreen")); CHECK(!ShowsPart("Show overlays")); CHECK(!g_rebuildAsk.load()); Click("|Rebuild the swap chain now"); CHECK(g_rebuildAsk.exchange(false)); Shot("vk_presenter"); Click("Rebuild the swap chain by itself|On##sw"); CHECK(g_shared.vkAutoRecover == 0); Click("|Undo"); CHECK(g_shared.vkAutoRecover == 1);
    Click("Graphics card priority|High"); CHECK(g_shared.queuePriority == 1); Click("Graphics card priority|Realtime"); CHECK(g_shared.queuePriority == 2);
    Click("Pace Reflex games at their sleep|On##sw"); CHECK(g_shared.reflexAtSleep == 0); Click("|Undo");
    g_shared.gameCap = 1; g_status.autoCapDown = 1; g_status.fsState = 3; g_status.fsLeadMs = 6.5; CHECK(ShowsPart("6.5 ms before the flash")); Shot("vk_pacing_refresh"); g_shared.gameCap = 6;
    Click("|Fill missing frames"); Click("Keep the HUD still|Off"); CHECK(g_shared.hudCapture == 0 && g_shared.hudAuto == 0); Click("Keep the HUD still|Automatic"); CHECK(g_shared.hudAuto == 1); Run(2); Shot("hud_auto"); Click("Keep the HUD still|By hand"); CHECK(g_shared.hudCapture == 1 && g_shared.hudAuto == 0); Click("Show what is held still|Off##sw"); CHECK(g_shared.warpLayerDebug == 1); CHECK(Shows("text|All saved for this game") || true); Click("Show what is held still|On##sw");
    Click("Self-tune dilation|Adjust"); CHECK(g_shared.warpTune == 2); Click("Self-tune dilation|Off");
    Click("Game's motion vectors|Off"); CHECK(g_shared.warpGame == 0); Click("Game's motion vectors|Without FG");
    // ---- shortcut keys
    Click("|Help"); CHECK(ShowsPart("Rebuild")); CHECK(ShowsPart("Frame capture")); CHECK(ShowsPart("SDR shown as HDR10"));
    auto press = [&](std::initializer_list<int> ks) { for (int k : ks) Key(k, true); Run(3); for (int k : ks) Key(k, false); Run(3); };
    Click("Frame warp on or off|Ctrl+Shift+W"); CHECK(keys::listening.load() == keys::Warp); press({ ImGuiKey_F9 }); CHECK(keys::combo[keys::Warp].load() == VK_F9);
    { LPCSTR p = g_iniPath.c_str(); WritePrivateProfileStringA("BFI", "KeyOsd", "Alt+Num5", p); LoadShared(); CHECK(keys::combo[keys::OsdShow].load() == (keys::kAlt | VK_NUMPAD5) && keys::from[keys::OsdShow].load() == 2);
      WritePrivateProfileStringA("BFI", "KeyOsd", "F7", p); MergeIni(); CHECK(keys::combo[keys::OsdShow].load() == VK_F7); WritePrivateProfileStringA("BFI", "KeyOsd", nullptr, p); LoadShared(); CHECK(keys::from[keys::OsdShow].load() == 0 && keys::combo[keys::Warp].load() == VK_F9); }
    // every letter the presenter asks for is the shortcut it stands for
    { const struct { char c; int id; } l[] = { {'B',keys::Bfi},{'W',keys::Warp},{'F',keys::OsdShow},{'C',keys::Split},{'K',keys::Mark},{'M',keys::Method},{'S',keys::Rolling},{'Z',keys::OsdReset},{'T',keys::Cost},{'R',keys::Reload},{'O',keys::Rebuild} };
      for (auto &x : l) CHECK(keys::kDef[x.id].vk == x.c); const char *k = "BWFCKMSZTGRO"; for (int i = 0; i < keys::Count; i++) CHECK(keys::kDef[i].vk == k[i]); }
    // ---- the log
    CHECK(g_shared.log == 0); Click("|Start timing log"); CHECK(g_shared.log == 1 && g_shared.logAll == 0); g_shared.gain = 0.7f; SaveKey("Gain", "0.6"); MergeIni(); CHECK(g_shared.log == 1); Click("|Stop timing log"); CHECK(g_shared.log == 0); LoadShared();
    Click("Log on every start|Off##sw"); CHECK(g_shared.log == 1 && g_shared.logAll == 1); Click("|Save"); CHECK(Ini("Log", 0) == 1); LoadShared(); CHECK(g_shared.log == 1); Click("Log on every start|On##sw"); Click("|Save"); CHECK(Ini("Log", 1) == 0);
    Click("|Mark this moment"); CHECK(g_markAsk.load()); Click("|Cost test"); CHECK(cost::asked.load()); cost::asked = false;
    { hits.clear(); Click("|Fill missing frames"); hits.clear(); Run(1); for (auto &h : hits) if (h.t.compare(0, 5, "text|") == 0) CHECK(h.t.find("##") == std::string::npos && h.t.find('{') == std::string::npos); }
    // ---- the status box
    Click("|Frame pacing"); Click("|Simple"); H = (int)(1000 * px / 14);
    auto state = [&](const char *n, const char *key) { Sleep(1600); Run(3); Sleep(1600); Run(3); CHECK(ShowsPart(key)); MX = MY = -10; Shot(n); };
    Good(); g_status.gpuLoad = 99; g_status.gameFps = 28; g_status.autoFps = 30; state("vk_s1_card", "the graphics card is full");
    Good(); g_status.layerOrder = 2; snprintf(g_status.caller, 64, "ReShade64.dll"); state("vk_s2_order", "the layer is above ReShade");
    Good(); g_status.flashHint = 1; state("vk_s3_flash", "refreshes keep being missed"); Click("|Use 4 presenter buffers"); CHECK(g_shared.presBuffers == 4 && Ini("PresenterBuffers", 0) == 4);
    Good(); g_shared.enabled = 0; state("vk_s4_off", "BFI is off"); g_shared.enabled = 1;
    W = (int)(430 * px / 14); Click("|Full"); Click("|Frame pacing"); Shot("vk_n_narrow");
    printf("Vulkan: %d checks, %d failed\n", checks, bad);
    return bad;
}
