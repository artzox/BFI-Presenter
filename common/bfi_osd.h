// In-game OSD (shared by the DX add-on and the Vulkan layer): a small always-on panel drawn through ReShade's overlay
// event, so the game's frame rate, the presenter's lost frames and a frame-time graph can be watched while changing the
// game's settings, without RTSS and without opening ReShade's menu. Drawn into the game's frame (it is strobed with
// it). Include after <imgui.h> and <windows.h>.
#pragma once
#include "bfi_keys.h"
#include <atomic>
#include <cmath>
#include <cstdio>

struct OsdData
{
    double gameFps = 0.0;      // game frames a second
    double refreshHz = 0.0;    // presenter refreshes a second
    int    frames = 2;         // refreshes per strobe cycle
    int    lost = 0;           // per second: finished game frames never shown
    int    repeated = 0;       // per second: strobe cycles that showed the previous frame again
    int    missed = 0;         // per second: refreshes the presenter missed
    bool   paused = false;     // hitch guard has BFI paused
    bool   bfiOn = true;
    double relFlashMs = -1.0;  // game released -> lit flash (average), -1 = not measured
    int    warpOn = 0;         // frame warp: 0 off, 1 waiting (frame rate outside its range), 2 at work, -1 unavailable
    int    warpWait = 0;       // frame warp waits (common/bfi_loadpause.h): 1 a level loads, 2 no room for it
    bool   evenPaused = false; // Even pacing paused: the graphics card is full (common/bfi_evenpause.h)
    int    fillAuto = -1;      // Fill them with: Automatic is chosen: 0 the last frame again now, 1 frame warp, 2 Halfway; -1 not chosen (1.0.80 t56)
    int    half = 0;           // Halfway: 1 chosen, but aside (the game has a frame for nearly every flash), 2 at work; 0 not
    int    ipNow = 0;          // frame interpolation: 1 only the missing frames, 2 even pacing (one frame behind); 0 not now
    int    ipCan = 0;          // 1: frame interpolation can run (ready for the first missing frame)
    int    ipBetween = 0;      // per second: strobe cycles it drew between two frames
    int    warped = 0;         // per second: strobe cycles shown moved ahead
    double warpAhead = 0.0;    // and how far on average, in game frames
    int    warpSrc = -1;       // the motion it moves the picture with: 0 measured from the picture, 1 the game's motion
                               // vectors and depth, 2 its motion vectors only; -1 = not reported (the picture's own)
    int    warpVia = 0;        // the game's motion came through 0 Streamline, 1 DLSS directly (NGX)
    double vramUse = 0.0, vramBudget = 0.0;   // MB: the game's video memory use and the budget Windows gives it (0: unknown)
    double ownMB = -1.0;       // MB of it that BFI Presenter holds (-1: not counted, e.g. the Vulkan layer)
    double crtMB = 0.0;        // of that, the CRT hand-off's
    double gpuLoad = -1.0;     // percent, from Windows' GPU counters (1.0.57; -1: unknown, NVML is asked instead)
    int    queueAhead = 0;     // Queue one refresh ahead in use: 1 set on, 2 automatic and on now (1.0.57; the extra latency)
    double now = 0.0;          // Now() seconds, for the totals' time
};

namespace Osd
{
// Frame-time history: one entry per game frame, filled where the presenter receives it.
static const int kHist = 240;
static float g_ms[kHist] = {};
static std::atomic<unsigned> g_head{0};
static std::atomic<double> g_lastT{0.0};

inline void FramePush(double tNowSec)
{
    const double last = g_lastT.exchange(tNowSec);
    if (last <= 0.0) return;
    const double d = (tNowSec - last) * 1000.0;
    if (d <= 0.0 || d > 1000.0) return;
    g_ms[g_head.fetch_add(1) % kHist] = (float)d;
}

// Totals since the last reset (Ctrl+Shift+Z or the overlay's button), next to the per-second counts: added once a
// second where those are counted, so a setting can be changed, the totals reset and the two runs compared.
static std::atomic<long long> g_totLost{0}, g_totRep{0}, g_totMiss{0};
static std::atomic<double> g_totSince{0.0};   // when the totals started (Now() seconds), 0 = not yet

inline void AddSecond(int lost, int repeated, int missed, double tNowSec)
{
    double z = 0.0;
    g_totSince.compare_exchange_strong(z, tNowSec);
    if (lost > 0) g_totLost.fetch_add(lost);
    if (repeated > 0) g_totRep.fetch_add(repeated);
    if (missed > 0) g_totMiss.fetch_add(missed);
}
inline void ResetTotals(double tNowSec)
{
    g_totLost.store(0); g_totRep.store(0); g_totMiss.store(0);
    g_totSince.store(tNowSec);
}

// CPU load (all cores), from GetSystemTimes between calls about a second apart.
inline int CpuLoad()
{
    static ULONGLONG lastIdle = 0, lastTotal = 0;
    static int pct = -1;
    static ULONGLONG lastTick = 0;
    const ULONGLONG now = GetTickCount64();
    if (now - lastTick < 1000 && pct >= 0) return pct;
    lastTick = now;
    FILETIME fi, fk, fu;
    if (!GetSystemTimes(&fi, &fk, &fu)) return -1;
    auto v = [](const FILETIME &f) { return ((ULONGLONG)f.dwHighDateTime << 32) | f.dwLowDateTime; };
    const ULONGLONG idle = v(fi), total = v(fk) + v(fu);   // kernel time includes idle
    if (lastTotal && total > lastTotal)
        pct = (int)(100.0 * (1.0 - (double)(idle - lastIdle) / (double)(total - lastTotal)) + 0.5);
    lastIdle = idle; lastTotal = total;
    return pct;
}

// GPU load through NVIDIA's NVML (nvml.dll comes with the driver); -1 on other GPUs or when it isn't there.
inline int GpuLoad()
{
    typedef int (*PFN_Init)();
    typedef int (*PFN_Handle)(unsigned, void **);
    struct Util { unsigned gpu, memory; };
    typedef int (*PFN_Util)(void *, Util *);
    static int state = 0;                    // 0 not tried, 1 ready, -1 not available
    static void *dev = nullptr;
    static PFN_Util util = nullptr;
    static int pct = -1;
    static ULONGLONG lastTick = 0;
    if (state == 0)
    {
        state = -1;
        HMODULE m = LoadLibraryA("nvml.dll");
        if (!m)
        {
            char p[MAX_PATH];
            if (ExpandEnvironmentStringsA("%ProgramW6432%\\NVIDIA Corporation\\NVSMI\\nvml.dll", p, MAX_PATH)) m = LoadLibraryA(p);
        }
        PFN_Init init = m ? (PFN_Init)(void *)GetProcAddress(m, "nvmlInit_v2") : nullptr;
        PFN_Handle handle = m ? (PFN_Handle)(void *)GetProcAddress(m, "nvmlDeviceGetHandleByIndex_v2") : nullptr;
        util = m ? (PFN_Util)(void *)GetProcAddress(m, "nvmlDeviceGetUtilizationRates") : nullptr;
        if (init && handle && util && init() == 0 && handle(0, &dev) == 0 && dev) state = 1;
    }
    if (state != 1) return -1;
    const ULONGLONG now = GetTickCount64();
    if (now - lastTick < 1000 && pct >= 0) return pct;
    lastTick = now;
    Util u = {};
    pct = util(dev, &u) == 0 ? (int)u.gpu : -1;
    return pct;
}

// Position "Random" (1.0.80 t57, against OLED burn-in): one of the four corners by chance, chosen once at each start of the game
inline int CornerOf(unsigned long long z) { z += 0x9E3779B97F4A7C15ull; z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull; z = (z ^ (z >> 27)) * 0x94D049BB133111EBull; return (int)((z ^ (z >> 31)) >> 62); }
inline int RandomCorner()
{
    static const int c = [] { LARGE_INTEGER q; QueryPerformanceCounter(&q); FILETIME f; GetSystemTimeAsFileTime(&f); return CornerOf((unsigned long long)q.QuadPart ^ ((unsigned long long)f.dwLowDateTime << 24) ^ GetCurrentProcessId()); }();
    return c;
}

// corner: 0 top left, 1 top right, 2 bottom left, 3 bottom right, 4 one of them by chance at each start.
#ifndef BFI_OSD_RECT_DECLARED                    // ReShade's own display (clock, frame rate ...), as drawnRect
inline float rsRect[4] = {};
inline std::atomic<double> rsT{0.0};
#endif
// Where it is (1.0.80 t60): from the overlay event, after ReShade has drawn it. Its lines are in a window called "OSD": opened once more, nothing
// written. Only where its settings say it is always shown (with ReShade's window open the frame from before both is known), and with its own
// flags, so nothing appears where ReShade left it out for a message of its own. get: ReShade's get_config_value for [OVERLAY], or -1.
template <class G> inline void NoteReShade(double now, G get)
{
    static double t0 = -10.0;
    static bool shown = false;
    if (now - t0 > 1.0) { t0 = now; shown = get("ShowClock") == 1 || get("ShowFPS") == 1 || get("ShowFrameTime") == 1 || get("ShowPresetName") == 1; }
    if (!shown) { rsT.store(0.0); return; }
    if (ImGui::Begin("OSD", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoSavedSettings |
                                     ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_AlwaysAutoResize))
    {
        const float w = ImGui::GetWindowWidth(), h = ImGui::GetWindowHeight();
        ImVec2 p(0.0f, 0.0f);                      // (returned through a hidden pointer, see below)
        typedef ImVec2 *(*PosMsvc)(ImVec2 *);
        reinterpret_cast<PosMsvc>(imgui_function_table_instance()->GetCursorScreenPos)(&p);
        const float x0 = p.x - ImGui::GetCursorPosX(), y0 = p.y - ImGui::GetCursorPosY();
        rsRect[0] = x0 - 4.0f; rsRect[1] = y0 - 4.0f; rsRect[2] = x0 + w + 4.0f; rsRect[3] = y0 + h + 4.0f;
        rsT.store(w > 32.0f && h > 12.0f ? now : 0.0);
    }
    ImGui::End();
}
#ifndef BFI_OSD_RECT_DECLARED                    // (the Vulkan layer declares these before it includes this file)
inline float drawnRect[4] = {};                 // the OSD's window on the frame, pixels (left, top, right, bottom)
inline std::atomic<double> drawnT{0.0};         // when it was last drawn (OsdData::now)
#endif
inline void Draw(const OsdData &d, int corner, bool graph, bool loads, float scale)
{
    const ImGuiIO &io = ImGui::GetIO();
    const float pad = 12.0f;
    if (corner >= 4) corner = RandomCorner();
    const ImVec2 pos(corner & 1 ? io.DisplaySize.x - pad : pad, corner & 2 ? io.DisplaySize.y - pad : pad);
    ImGui::SetNextWindowPos(pos, ImGuiCond_Always, ImVec2(corner & 1 ? 1.0f : 0.0f, corner & 2 ? 1.0f : 0.0f));
    ImGui::SetNextWindowBgAlpha(0.55f);
    const ImGuiWindowFlags fl = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings |
                                ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoInputs |
                                ImGuiWindowFlags_NoMove;
    if (!ImGui::Begin("##BFIPresenterOSD", nullptr, fl)) { ImGui::End(); return; }
    ImGui::SetWindowFontScale(scale);
    const ImVec4 kGood(0.55f, 0.9f, 0.55f, 1.0f), kWarn(1.0f, 0.75f, 0.2f, 1.0f), kBad(1.0f, 0.4f, 0.3f, 1.0f);
    const double cycles = d.frames > 0 && d.refreshHz > 1.0 ? d.refreshHz / d.frames : 0.0;
    // the game's rate against one frame per strobe cycle (what BFI shows), or against the refresh rate without BFI
    const double target = d.bfiOn ? cycles : d.refreshHz;
    const ImVec4 fpsCol = target <= 0.0 ? kGood : d.gameFps >= 0.97 * target ? kGood : d.gameFps >= 0.85 * target ? kWarn : kBad;
    ImGui::TextColored(fpsCol, "%5.1f fps", d.gameFps);
    ImGui::SameLine();
    ImGui::Text("%5.1f ms   %3.0f Hz", d.gameFps > 0.5 ? 1000.0 / d.gameFps : 0.0, d.refreshHz);
    if (d.bfiOn && cycles > 0.0)
    {
        ImGui::SameLine();
        ImGui::TextDisabled("(%.0f strobe cycles/s)", cycles);
    }
    const bool trouble = d.lost > 0 || d.missed > 0 || d.repeated > 0;
    // this second's counts, then the totals since the last reset in brackets
    ImGui::TextColored(trouble ? kWarn : kGood, "lost %d (%lld)   repeated %d (%lld)   missed %d (%lld)", d.lost, g_totLost.load(),
                       d.repeated, g_totRep.load(), d.missed, g_totMiss.load());
    if (d.paused) { ImGui::SameLine(); ImGui::TextColored(kBad, "  BFI paused"); }
    // frame warp: how many of the second's strobe cycles were shown moved ahead (the repeated ones among them are filled)
    // 1.0.80 t56: Halfway by its own name, and what Automatic uses now
    const char *const by = d.fillAuto >= 0 ? " (Automatic)" : "";
    if (d.fillAuto == 0 && d.warpOn <= 0) ImGui::TextColored(kGood, "repeat%s: a missing frame shows the last one again", by);
    else if (d.ipNow > 0)
    {
        ImGui::TextColored(kGood, "frame interpolation: %d of %.0f cycles drawn between frames", d.ipBetween, cycles);
        ImGui::TextDisabled("  %s, one frame behind", d.ipNow == 2 ? "even pacing" : "only the missing frames");
    }
    else if (d.warpOn == 2 && d.half == 2) ImGui::TextColored(kGood, "halfway%s: %d of %.0f cycles drawn between frames", by, d.warped, cycles);
    else if (d.warpOn == 2 && d.half == 1) ImGui::TextDisabled("halfway%s: ready (the game has a frame for nearly every cycle)", by);
    else if (d.warpOn == 2) ImGui::TextColored(kGood, "frame warp%s: %d of %.0f cycles moved (%.2f frames ahead)", by, d.warped, cycles, d.warpAhead);
    else if (d.warpOn == 1 && d.ipCan) ImGui::TextDisabled("frame interpolation: ready (for the first missing frame)");
    else if (d.warpOn == 1) ImGui::TextDisabled("%s%s: waiting (frame rate outside its range)", d.half ? "halfway" : "frame warp", by);
    else if (d.warpOn < 0) ImGui::TextColored(kBad, "frame warp: not available");
    if (d.warpWait) ImGui::TextColored(kWarn, d.warpWait == 2 ? "Frame warp off: no room in the video memory, lower the game's textures" : "Frame warp waits while a level loads");
    if (d.evenPaused) ImGui::TextColored(kWarn, "Even pacing paused: the graphics card is full, lower the game's settings");
    if (d.warpOn > 0 && d.warpSrc >= 0)
        ImGui::TextDisabled("  motion: %s%s", d.warpSrc == 1 ? "the game's motion vectors + depth" : d.warpSrc == 2 ? "the game's motion vectors"
                                                                                                : "measured from the picture",
                            d.warpSrc <= 0 ? "" : d.warpVia == 1 ? " (DLSS)" : " (Streamline)");
    {
        const double since = g_totSince.load();
        const int el = since > 0.0 && d.now > since ? (int)(d.now - since) : 0;
        const int z = keys::combo[keys::OsdReset].load();
        ImGui::TextDisabled(z ? "(totals for %d:%02d:%02d, %s resets)" : "(totals for %d:%02d:%02d)", el / 3600, el / 60 % 60, el % 60, keys::Name(z).c_str());
    }
    // 1.0.57: Queue one refresh ahead named after it -- why release to flash goes up a refresh (automatic: when it came on)
    const char *qa = d.queueAhead == 2 ? ", queue one ahead (automatic)" : d.queueAhead == 1 ? ", queue one ahead" : "";
    if (d.relFlashMs > 0.0) ImGui::TextDisabled("release to flash %.1f ms%s", d.relFlashMs, qa);
    else if (d.queueAhead) ImGui::TextDisabled("%s", qa + 2);
    if (d.vramBudget > 0.0)
    {
        // the game's video memory against what Windows gives it: over it, part of it goes to system memory (stalls)
        const ImVec4 vc = d.vramUse > d.vramBudget ? kBad : d.vramUse > d.vramBudget - 512.0 ? kWarn : kGood;
        char own[96] = "";
        if (d.ownMB >= 0.0)
        {
            if (d.crtMB >= 1.0) snprintf(own, sizeof(own), "  (BFI Presenter %.1f, CRT hand-off %.1f)", d.ownMB / 1024.0, d.crtMB / 1024.0);
            else snprintf(own, sizeof(own), "  (BFI Presenter %.1f)", d.ownMB / 1024.0);
        }
        ImGui::TextColored(vc, "video memory %.1f of %.1f GB%s", d.vramUse / 1024.0, d.vramBudget / 1024.0, own);
    }
    if (graph)
    {
        float v[kHist];
        const unsigned h = g_head.load();
        float mx = 0.0f;
        for (int i = 0; i < kHist; i++) { v[i] = g_ms[(h + i) % kHist]; mx = v[i] > mx ? v[i] : mx; }
        const float tgtMs = target > 0.0 ? (float)(1000.0 / target) : 16.7f;
        const float top = mx > 2.0f * tgtMs ? mx : 2.0f * tgtMs;
        ImGui::TextDisabled("frame time, last %d frames (max %.1f ms)", kHist, mx);
        // the panel's full width (it is sized by the text lines), so the graph and its label aren't cut off
        // (GetContentRegionAvail returns ImVec2: ReShade is built with MSVC, which returns it through a hidden
        // pointer, so it is called that way -- a plain call from MinGW writes through a null pointer)
        typedef ImVec2 *(*AvailMsvc)(ImVec2 *);
        ImVec2 av(0.0f, 0.0f);
        reinterpret_cast<AvailMsvc>(imgui_function_table_instance()->GetContentRegionAvail)(&av);
        float w = av.x;
        if (w < 200.0f * scale) w = 200.0f * scale;
        ImGui::PlotLines("##bfiosdft", v, kHist, 0, nullptr, 0.0f, top, ImVec2(w, 48.0f * scale));
    }
    if (loads)
    {
        const int c = CpuLoad(), g = d.gpuLoad >= 0.0 ? (int)(d.gpuLoad + 0.5) : GpuLoad();
        if (g >= 0) ImGui::Text("CPU %3d%%   GPU %3d%%", c, g);
        else ImGui::Text("CPU %3d%%", c);
    }
    // Where it is on the frame (its window, a few pixels around): frame warp never moves anything there (1.0.47). Its
    // background is see-through -- the scene changes under it every frame, so nothing finds it standing still.
    // Its corner is where it was placed (pos, pivot); its size from GetWindowWidth / Height. (GetWindowPos / GetWindowSize
    // return an ImVec2, which ReShade's ImGui -- built with MSVC -- returns through a hidden pointer and MinGW expects in
    // a register: ReShade wrote it to a stray address and Oblivion Remastered crashed, 1.0.47-ep4.)
    {
        const float w = ImGui::GetWindowWidth(), h = ImGui::GetWindowHeight();
        const float x0 = (corner & 1) ? pos.x - w : pos.x, y0 = (corner & 2) ? pos.y - h : pos.y;
        drawnRect[0] = x0 - 4.0f; drawnRect[1] = y0 - 4.0f; drawnRect[2] = x0 + w + 4.0f; drawnRect[3] = y0 + h + 4.0f;
        drawnT.store(d.now);
    }
    ImGui::End();
}
} // namespace Osd
